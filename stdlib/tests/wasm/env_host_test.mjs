import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { WASI } from 'node:wasi';

const [target, file, ...only] = process.argv.slice(2);
const wasm = await WebAssembly.compile(readFileSync(file));
const populated = { START: 'first', START_LONGER: 'prefix', EMPTY: '', EQUALS: 'a=b=c' };

async function instantiate(env, badHost) {
    if (target === 'wasi') {
        const wasi = new WASI({ version: 'preview1', env });
        const instance = await WebAssembly.instantiate(wasm, wasi.getImportObject());
        wasi.initialize(instance);
        return instance;
    }

    const encoder = new TextEncoder();
    const strings = Object.entries(env).map(([key, value]) => encoder.encode(key + '=' + value + '\0'));
    let failOnce = badHost;
    let memory;
    const preview1 = {
        environ_sizes_get(count, bytes) {
            const view = new DataView(memory.buffer);
            view.setUint32(count, strings.length, true);
            view.setUint32(bytes, strings.reduce((sum, entry) => sum + entry.length, 0), true);
            return 0;
        },
        environ_get(table, offset) {
            const view = new DataView(memory.buffer);
            for (const entry of strings) {
                // The first call can return an offset outside the supplied buffer.
                view.setUint32(table, failOnce ? 0xffffffff : offset, true);
                new Uint8Array(memory.buffer, offset, entry.length).set(entry);
                table += 4;
                offset += entry.length;
            }
            failOnce = false;
            return 0;
        },
    };
    const instance = await WebAssembly.instantiate(wasm, { wasi_snapshot_preview1: preview1 });
    memory = instance.exports.memory;
    return instance;
}

const cases = ['env_initial', 'env_empty', 'env_invalid', 'env_overwrite', 'env_remove', 'env_boundaries'];
if (target === 'js') {
    cases.push('env_host_error');
}
let failed = false;
for (const name of cases.filter(name => only.length === 0 || only.includes(name))) {
    const { exports } = await instantiate(name === 'env_empty' ? {} : populated, name === 'env_host_error');
    const line = exports[name]();
    if (line !== 0) {
        failed = true;
        console.error(`FAIL ${target} ${name} env_test.c:${line}`);
    } else {
        console.log(`PASS ${target} ${name}`);
    }
}
assert.equal(failed, false);
