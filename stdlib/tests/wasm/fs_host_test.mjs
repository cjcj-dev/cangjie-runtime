// Run a reactor exporting the fs_test.c probes against a fresh preopened directory.
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { WASI } from 'node:wasi';

const module = await WebAssembly.compile(readFileSync(process.argv[2]));
for (const mode of ['invalid', 'directory', 'copy', 'unique', 'retry', 'exhaust']) {
    const directory = mkdtempSync(join(tmpdir(), 'stdlib-fs-'));
    try {
        const wasi = new WASI({ version: 'preview1', preopens: { '/test': directory } });
        const imports = wasi.getImportObject();
        let draws = 0;
        if (mode === 'retry' || mode === 'exhaust') {
            // Replay the entropy from the first creation to force a real EEXIST.
            imports.wasi_snapshot_preview1.random_get = (ptr, len) => {
                ++draws;
                new Uint8Array(instance.exports.memory.buffer, ptr, len)
                    .fill(mode === 'retry' && draws > 2 ? 1 : 0);
                return 0;
            };
        }
        const instance = await WebAssembly.instantiate(module, imports);
        wasi.initialize(instance);
        const { fs_invalid, fs_directory, fs_copy, fs_pair } = instance.exports;
        const tests = {
            invalid: fs_invalid,
            directory: fs_directory,
            copy: fs_copy,
            unique: () => fs_pair(0),
            retry: () => fs_pair(0),
            exhaust: () => fs_pair(1),
        };
        const line = tests[mode]();
        assert.equal(line, 0, `${mode} failed at fs_test.c:${line}`);
        if (mode === 'retry') assert.equal(draws, 3);
        if (mode === 'exhaust') assert.equal(draws, 257);
        console.log(`PASS ${mode}`);
    } finally {
        rmSync(directory, { recursive: true, force: true });
    }
}
