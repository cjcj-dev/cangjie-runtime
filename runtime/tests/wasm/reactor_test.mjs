import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { WASI } from 'node:wasi';

const module = await WebAssembly.compile(readFileSync(process.argv[2]));
async function instance(init = () => {}) {
  const wasi = new WASI({ version: 'preview1', env: { CJ_WASM_GC_EVERY: process.env.CJ_WASM_GC_EVERY ?? '0' } });
  let settle;
  const suspend = new WebAssembly.Suspending(() => new Promise((resolve, reject) => { settle = { resolve, reject }; }));
  const { exports: e } = await WebAssembly.instantiate(module, {
    ...wasi.getImportObject(), test: { init() { init(e); }, suspend }
  });
  wasi.initialize({ exports: { memory: e.memory } });
  return { e, settle: () => settle };
}

async function lifecycle() {
  for (const init of [e => e._initialize(), e => e.init_throw(), () => { throw new Error('init failed'); }]) {
    const { e } = await instance(init);
    assert.throws(e._initialize);
    assert.equal(e.cjw_reactor_state(), 3);
    assert.throws(e._initialize, WebAssembly.RuntimeError);
  }
  const { e, settle } = await instance(e => assert.throws(e.cjw_reactor_dispose, WebAssembly.RuntimeError));
  assert.equal(e.cjw_reactor_state(), 0);
  assert.throws(e.cjw_reactor_check_ready, WebAssembly.RuntimeError);
  e._initialize();
  e._initialize();
  assert.equal(e.cjw_reactor_state(), 2);
  assert.equal(e.cjw_gc_enabled(), 1);
  e.metadata_test();
  e.handles_test();
  assert.throws(e.stale_test, WebAssembly.RuntimeError);
  assert.throws(e.kind_test, WebAssembly.RuntimeError);
  e.cooperative_test();
  const pending = WebAssembly.promising(e.suspend_test)();
  e.reenter_test();
  assert.throws(e.cjw_reactor_dispose, WebAssembly.RuntimeError);
  settle().resolve();
  await pending;
  console.log('PASS metadata, reactor lifecycle, handle retention and traps, cooperative Future, JSPI re-entry');
}

async function library() {
  const { e } = await instance();
  e.__wasm_call_ctors();
  e.CJ_MRT_CjRuntimeInit();
  assert.equal(e.init_count(), 0);
  e.CJ_MRT_PreInitializePackage(0);
  e.CJ_MRT_PreInitializePackage(0);
  assert.equal(e.init_count(), 1, 'JS library must run global init once');
  assert.equal(e.cjw_gc_enabled(), 1);
  assert.equal(e.cjw_reactor_state(), 2);
  const handles = Array.from({ length: 300 }, () => e.live_handle());
  assert.equal(e.handle_roots(), handles.length);
  assert.equal(e.guest_depth(), 0);
  e.cjw_reactor_check_ready();
  assert.equal(e.guest_depth(), 1);
  e.cjw_reactor_check_ready();
  assert.equal(e.guest_depth(), 2);
  e.cjw_reactor_leave();
  assert.equal(e.guest_depth(), 1);
  assert.throws(e.cjw_reactor_dispose, WebAssembly.RuntimeError);
  e.cjw_reactor_leave();
  assert.equal(e.guest_depth(), 0);
  e.cjw_dispose();
  e.cjw_reactor_dispose();
  assert.equal(e.handle_roots(), 0);
  for (const h of handles) assert.throws(() => e.cjw_handle_deref(h, 7), WebAssembly.RuntimeError);
  assert.equal(e.cjw_reactor_state(), 4);
  for (const call of [e._initialize, e.cjw_reactor_check_ready, e.live_handle]) {
    assert.throws(call, WebAssembly.RuntimeError);
    assert.equal(e.cjw_reactor_state(), 4);
  }
  console.log('PASS B3 JS library startup, nested entry, disposal, 300 stale handles, terminal state');
}

async function rejection() {
  const { e, settle } = await instance();
  e._initialize();
  const pending = WebAssembly.promising(e.suspend_test)();
  assert.equal(e.suspended_count(), 1);
  assert.throws(e.reenter_throw, WebAssembly.Exception);
  const error = new Error('rejected host import');
  settle().reject(error);
  await assert.rejects(pending, ex => ex === error);
  assert.equal(e.suspended_count(), 0, 'rejected import must unlink its record');
  e.after_rejection();
  e.cjw_reactor_dispose();
  console.log('PASS B2 rejected Promise, replacement exception survives GC, suspension count 1 -> 0');
}

async function task() {
  const { e } = await instance();
  e._initialize();
  e.queue_throw();
  assert.throws(e.cjw_sched_drain_one, WebAssembly.Exception);
  assert.equal(e.parent_restored(), 1, 'task unwind must restore parent context and shadow stack');
  e.after_task();
  console.log('PASS B4 cooperative task exception, parent roots, subsequent GC and drain');
}

async function taskSuspend() {
  const { e, settle } = await instance();
  e._initialize();
  e.queue_suspend();
  const pending = WebAssembly.promising(e.cjw_sched_drain_one)();
  assert.equal(e.suspended_count(), 1);
  assert.equal(e.host_during_suspend(), 1, 'host calls must run in the host context with both root chains alive');
  e.reenter_test();
  settle().resolve();
  assert.equal(await pending, 1);
  assert.equal(e.suspended_count(), 0);
  assert.equal(e.parent_restored(), 1);
  console.log('PASS cooperative task suspension, host context while suspended, task context on resume');
}

async function overlap() {
  for (const start of [e => e.suspend_test, e => { e.queue_suspend(); return e.cjw_sched_drain_one; }]) {
    const { e, settle } = await instance();
    e._initialize();
    const first = WebAssembly.promising(start(e))();
    const { resolve } = settle();
    await assert.rejects(WebAssembly.promising(e.unwrapped_test)(), WebAssembly.RuntimeError);
    assert.equal(e.suspended_count(), 1, 'the refused call must not register a suspension');
    const second = WebAssembly.promising(e.overlap_test)();
    assert.notEqual(settle().resolve, resolve);
    resolve();
    await first;
    assert.equal(e.suspended_count(), 0, 'the original host stack is reusable');
    const { resolve: finishSecond } = settle();
    const again = WebAssembly.promising(e.unwrapped_test)();
    settle().resolve();
    await again;
    finishSecond();
    await second;
    e.cjw_reactor_dispose();
  }
  console.log('PASS JSPI fiber overlaps host/task, unwrapped host stack still protected and reusable');
}

const cases = { lifecycle, library, rejection, task, taskSuspend, overlap };
if (process.argv[3]) await cases[process.argv[3]]();
else for (const run of Object.values(cases)) await run();
