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
const waits = new Map();
const wait = new WebAssembly.Suspending(id => {
  if (id === 7) return;
  const gate = Promise.withResolvers();
  waits.set(id, gate);
  return gate.promise;
});
let nested;
const { exports: e } = await WebAssembly.instantiate(module, {
  ...wasi.getImportObject(), env: { memory }, wasi: { 'thread-spawn': spawn },
  test: { wait, reenter() { nested = WebAssembly.promising(e.start)(6); } },
  cangjie_threads: { spawn, is_main_thread: () => 1 }
});
wasi.initialize({ exports: workerData ? { memory } : e });
if (workerData) {
  e.wasi_thread_start(2, workerData.arg);
} else {
  const start = WebAssembly.promising(e.start);
  const sp = e.__stack_pointer.value;
  function check(live, dead = []) {
    assert.equal(e.__stack_pointer.value, sp, 'host stack must be restored');
    const mask = ids => ids.reduce((m, id) => m | (1 << id), 0);
    e.check_host(mask(live), mask(dead));
  }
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
  e.cjw_reactor_dispose();
  console.log('PASS JSPI repeat suspension, throw before/after wait, rejection identity and stack reuse');
}
