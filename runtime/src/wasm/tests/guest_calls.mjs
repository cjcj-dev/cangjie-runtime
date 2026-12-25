// node guest_calls.mjs <test.wasm> [oversized]
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Worker, workerData } from 'node:worker_threads';
import { WASI } from 'node:wasi';

const module = workerData?.module ?? await WebAssembly.compile(readFileSync(process.argv[2]));
const memory = workerData?.memory ?? new WebAssembly.Memory({ initial: 32, maximum: 512, shared: true });
const mode = process.argv[3] ?? 'gc_every';
const env = mode === 'paced' ? {} : { CJ_WASM_GC_EVERY: '1' };
const wasi = new WASI({ version: 'preview1', returnOnExit: false, env });
const workers = [];
function spawn(arg) {
    const tid = 2 + workers.length;
    const worker = new Worker(new URL(import.meta.url), { workerData: { module, memory, arg, tid } });
    workers.push(new Promise((resolve, reject) => {
        worker.once('error', reject);
        worker.once('exit', code => code ? reject(new Error(`worker exit ${code}`)) : resolve());
    }));
    return tid;
}
const { exports: e } = await WebAssembly.instantiate(module, {
    ...wasi.getImportObject(), env: { memory }, wasi: { 'thread-spawn': spawn },
    cangjie_threads: { spawn, is_main_thread: () => 0 }
});
wasi.initialize({ exports: { memory: e.memory } });
if (workerData) {
    e.wasi_thread_start(workerData.tid, workerData.arg);
} else if (mode === 'oversized') {
    e.oversized_payload();
    assert.fail('oversized payload returned');
} else {
    e.cjw_gc_enable();
    for (const name of ['pkg_init_and_ext_scale', 'type_identity', 'type_name', 'atomic_refs', 'export_handles', 'payload',
                        'string_dedup', 'exclusive_scope', 'recycled_block_zero_and_budget', 'sweep_large_and_free_coalesce',
                        'current_snapshot', 'all_snapshots']) {
        const pass = e[name]() === 1;
        console.log(`${pass ? 'PASS' : 'FAIL'} ${name}`);
        if (!pass) process.exitCode = 1;
    }
    await Promise.all(workers);
    assert.equal(e.worker_finished(), 1);
    console.log('PASS worker_finished');
    assert.equal(e.multi_condition(), 1);
    await Promise.all(workers);
    console.log('PASS multi_condition');
    const growPass = e.page_dir_concurrent_grow() === 1;
    await Promise.all(workers);
    console.log(`${growPass ? 'PASS' : 'FAIL'} page_dir_concurrent_grow`);
    if (!growPass) process.exitCode = 1;
}
