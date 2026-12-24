import assert from 'node:assert/strict';
import { readFileSync, writeSync } from 'node:fs';
import { Worker, workerData } from 'node:worker_threads';
import { WASI } from 'node:wasi';

const { module, memory, tid, arg } = workerData ?? {
  module: await WebAssembly.compile(readFileSync(process.argv[2])),
  memory: new WebAssembly.Memory({ initial: 32, maximum: 512, shared: true })
};
const tlab = workerData?.tlab ?? (process.argv[4] === 'tlab');
const finalizers = workerData?.finalizers ?? (process.argv[4] === 'finalizers');
const wasi = new WASI({ version: 'preview1', env: (tlab || finalizers) ? {} : { CJ_WASM_GC_EVERY: '1' } });
const workers = [];
const taskThrows = process.argv[4] === 'throw';
let next = 1;
function spawn(arg) {
  const tid = ++next;
  const worker = new Worker(new URL(import.meta.url), { workerData: { module, memory, tid, arg, taskThrows, tlab, finalizers } });
  workers.push(new Promise((resolve, reject) => {
    worker.on('error', reject);
    worker.on('exit', code => code ? reject(new Error('worker exit ' + code)) : resolve());
  }));
  return tid;
}
const { exports: e } = await WebAssembly.instantiate(module, {
  ...wasi.getImportObject(), env: { memory }, wasi: { 'thread-spawn': spawn },
  cangjie_threads: { spawn, is_main_thread: () => Number(process.argv[3] === 'browser') }
});
// Only the owning instance runs constructors. Workers reuse the initialized
// memory and enter wasi-libc through the stack/TLS bootstrap.
if (workerData) wasi.initialize({ exports: { memory } });
else wasi.initialize({ exports: e });
if (workerData) {
  try {
    if (workerData.taskThrows) assert.throws(() => e.wasi_thread_start(tid, arg), WebAssembly.Exception);
    else e.wasi_thread_start(tid, arg);
  } catch (error) {
    // The caller may be inside Future.wait and unable to dispatch JS errors.
    writeSync(2, `worker ${tid}: ${error.stack}\n`);
    throw error;
  }
} else if (tlab) {
  e.tlab_test();
  assert.equal(workers.length, 4);
  await Promise.all(workers);
  e.tlab_finish();
  console.log('PASS multi-class TLAB ownership, stats flush and detach');
} else if (finalizers) {
  e.finalizers_race_test();
  assert.equal(workers.length, 2);
  await Promise.all(workers);
  workers.length = 0;
  e.finalizers_race_finish();
  e.finalizers_stress_test();
  assert.equal(workers.length, 4);
  await Promise.all(workers);
  e.finalizers_stress_finish();
  console.log('PASS concurrent finalizer drain race and 4-worker stress');
} else if (taskThrows) {
  e.spawn_throw_test();
  assert.equal(workers.length, 1);
  await Promise.all(workers);
  console.log('worker propagated Wasm exception; requesting STW');
  e.after_throw_test();
  console.log('PASS B4 worker exception propagated and subsequent STW completed');
} else if (process.argv[3] === 'browser') {
  assert.throws(e.browser_wait_test, /unreachable|blocking|exit/i);
  console.log('PASS browser main-thread wait guard');
} else {
  const imports = WebAssembly.Module.imports(module);
  const jsPool = imports.some(i => i.module === 'cangjie_threads' && i.name === 'spawn');
  const wasiSpawn = imports.some(i => i.module === 'wasi' && i.name === 'thread-spawn');
  assert.equal(jsPool, process.argv[3] === 'js-threads');
  assert.equal(wasiSpawn, !jsPool);
  const parked = process.argv[4] === 'parked';
  e.threads_test(Number(parked));
  assert.equal(workers.length, 4);
  if (parked) console.log('parked host finished handle loop; joining four workers');
  await Promise.all(workers);
  if (parked) {
    e.threads_finish();
    console.log('PASS B1 parked host handle loop and idle join');
  }
  console.log('PASS four pthread workers, STW, Mutex, Monitor, Future, GC_EVERY and heap verification');
}
