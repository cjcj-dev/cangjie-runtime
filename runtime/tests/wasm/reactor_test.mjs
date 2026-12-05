import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { WASI } from 'node:wasi';

const module = await WebAssembly.compile(readFileSync(process.argv[2]));
async function reactor(recurse) {
  const wasi = new WASI({ version: 'preview1' });
  let resume;
  const suspend = new WebAssembly.Suspending(() => new Promise(resolve => { resume = resolve; }));
  const { exports: e } = await WebAssembly.instantiate(module, {
    ...wasi.getImportObject(), test: { init() { if (recurse) e._initialize(); }, suspend }
  });
  // Install the WASI memory first so readiness can be probed before startup.
  wasi.initialize({ exports: { memory: e.memory } });
  assert.equal(e.cjw_reactor_state(), 0);
  assert.throws(e.cjw_reactor_check_ready, WebAssembly.RuntimeError);
  if (recurse) {
    assert.throws(e._initialize, WebAssembly.RuntimeError);
    assert.equal(e.cjw_reactor_state(), 3);
    assert.throws(e._initialize, WebAssembly.RuntimeError);
    return;
  }
  e._initialize();
  e._initialize();
  assert.equal(e.cjw_reactor_state(), 2);
  e.metadata_test();
  e.handles_test();
  assert.throws(e.stale_test, WebAssembly.RuntimeError);
  assert.throws(e.kind_test, WebAssembly.RuntimeError);
  e.cooperative_test();
  const pending = WebAssembly.promising(e.suspend_test)();
  assert.equal(typeof resume, 'function');
  e.reenter_test();
  resume();
  await pending;
}
await reactor(true);
await reactor(false);
console.log('PASS metadata, reactor lifecycle, handle retention and traps, cooperative Future, JSPI re-entry');
