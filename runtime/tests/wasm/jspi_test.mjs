import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Worker, workerData } from 'node:worker_threads';
import { WASI } from 'node:wasi';

const module = workerData?.module ?? await WebAssembly.compile(readFileSync(process.argv[2]));
const memory = workerData?.memory ?? new WebAssembly.Memory({ initial: 32, maximum: 512, shared: true });
const wasi = new WASI({ version: 'preview1', env: { CJ_WASM_GC_EVERY: process.env.CJ_WASM_GC_EVERY ?? '0' } });
let worker;
function spawn(arg) {
  const w = new Worker(new URL(import.meta.url), { workerData: { module, memory, arg } });
  worker = new Promise((resolve, reject) => {
    w.once('error', reject);
    w.once('exit', code => code ? reject(new Error('worker exit ' + code)) : resolve());
  });
  return 2;
}
let nested, preserved, unwrapped;
const waits = new Map();
const wait = new WebAssembly.Suspending(id => {
  if (id === 7 && !unwrapped) return;
  const gate = Promise.withResolvers();
  waits.set(id, gate);
  return gate.promise;
});
const { exports: e } = await WebAssembly.instantiate(module, {
  ...wasi.getImportObject(), env: { memory }, wasi: { 'thread-spawn': spawn },
  test: { wait, reenter() {
    const before = e.__stack_pointer.value;
    nested = unwrapped ? WebAssembly.promising(unwrapped)() : WebAssembly.promising(e.start)(6);
    preserved = e.__stack_pointer.value === before;
  }, enterExclusive() {
    nested = WebAssembly.promising(e.exclusive_start)(11);
  } },
  cangjie_threads: { spawn, is_main_thread: () => 1 }
});
wasi.initialize({ exports: workerData ? { memory } : e });

const start = WebAssembly.promising(e.start);
const sp = e.__stack_pointer.value;
function check(live, dead = []) {
  assert.equal(e.__stack_pointer.value, sp, 'host stack must be restored');
  const mask = ids => ids.reduce((m, id) => m | (1 << id), 0);
  e.check_host(mask(live), mask(dead));
}

async function stacks() {
  const a = start(1);
  check([1]);
  const b = start(2);
  check([1, 2]);
  if (e.worker_gc) {
    e.worker_gc();
    assert.ok(worker);
    await worker;
  }
  waits.get(1).resolve();
  await a;
  check([2], [1]);
  await start(7); // synchronous import and another deep stack while B remains parked
  assert.ok(preserved, 'wrapped reentry must restore the outer fiber SP');
  check([2, 6], [7]); // the nested export outlived its caller
  waits.get(6).resolve();
  await nested;
  check([2], [6]);
  waits.get(2).resolve();
  await b;
  check([], [2]);
  console.log('PASS JSPI FIFO resume, deep frames, mutex ownership, full GC' + (worker ? ' on worker' : ''));

  const survivor = start(5);
  await assert.rejects(start(3), WebAssembly.Exception);
  check([5], [3]);
  const throwing = start(4);
  waits.get(4).resolve();
  await assert.rejects(throwing, WebAssembly.Exception);
  check([5], [4]);
  const first = waits.get(5);
  first.resolve();
  await Promise.resolve();
  assert.notEqual(waits.get(5), first, 'second suspension reached');
  // More slab bytes than the module memory limit. Leaking rejected stacks exhausts memory.
  for (let i = 0; i < 34; ++i) {
    waits.delete(6);
    const rejected = start(6);
    assert.ok(waits.has(6), 'a fresh stack must be available after rejection');
    const error = new Error('host rejection');
    waits.get(6).reject(error);
    await assert.rejects(rejected, ex => ex === error);
    check([5], [6]);
  }
  waits.get(5).resolve();
  await survivor;
  check([], [5]);
  console.log('PASS JSPI repeat suspension, throw before/after wait, rejection identity and stack reuse');
}

async function rejectReentry(entry) {
  unwrapped = entry;
  const outer = start(7);
  unwrapped = undefined;
  assert.equal(waits.has(8), false, 'legacy reentry must trap before the suspending import');
  assert.ok(preserved, 'legacy trap must preserve the outer fiber SP');
  await assert.rejects(nested, WebAssembly.RuntimeError);
  check([7]);
  waits.get(7).resolve();
  await outer;
  check([], [7]);
}

async function reentry() {
  await rejectReentry(e.unwrapped);
  console.log('PASS JSPI synchronous reentry rejects unwrapped B and A resumes intact');
}

async function framed() {
  await rejectReentry(e.framed);
  const host = WebAssembly.promising(e.framed)();
  assert.ok(waits.has(8), 'the same framed reactor must reach its import on the host stack');
  waits.get(8).resolve();
  await host;
  waits.delete(8);
  check([]);
  console.log('PASS JSPI framed reactor rejected before changing A, accepted on host');
}

async function exclusive() {
  const enter = WebAssembly.promising(e.exclusive_start);
  const first = enter(9);
  const second = enter(10);
  assert.ok(waits.has(9) && waits.has(10));
  e.queue_work();
  assert.equal(e.drain_work(), 0, 'suspended exclusive scopes must block tasks and finalizers');
  const error = new Error('exclusive rejection');
  waits.get(9).reject(error);
  await assert.rejects(first, ex => ex === error);
  assert.equal(e.drain_work(), 0, 'second exclusive fiber still parked after FIFO resume');
  waits.get(10).resolve();
  await second;
  assert.equal(e.drain_work(), e.worker_gc ? 1 : 3, 'both queues must run after exclusive cleanup');
  check([]);
  console.log('PASS JSPI nested exclusive scopes, FIFO resume, rejection and deferred drains');
}

async function finalizers() {
  const result = e.queue_pair();
  assert.ok(waits.has(11), 'F1 must suspend a wrapped export in an exclusive scope');
  assert.equal(result, 0, 'F2 must stay queued when F1 leaves an exclusive scope suspended');
  assert.equal(e.drain_work(), 0);
  waits.get(11).resolve();
  await nested;
  assert.equal(e.drain_work(), 1, 'F2 must run after the last exclusive scope exits');
  check([]);
  console.log('PASS JSPI finalizer reentry defers F2 until exclusive exit');
}

if (workerData) {
  e.wasi_thread_start(2, workerData.arg);
} else {
  const cases = { stacks, reentry, framed, exclusive, finalizers };
  if (process.argv[3]) await cases[process.argv[3]]();
  else for (const run of Object.values(cases)) await run();
  e.cjw_reactor_dispose();
}
