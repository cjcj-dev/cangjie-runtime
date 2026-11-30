// Dual-arm contract for gc_unit_language_compile (language_toolchain.sh):
// a compile.rc write failure must not overwrite a non-zero compiler rc, and
// must still surface as a failure when the compiler itself succeeded.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, mkdirSync, writeFileSync, chmodSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const toolchain = join(dirname(fileURLToPath(import.meta.url)), 'language_toolchain.sh');

function compile(compilerRc, writeFails) {
  const root = mkdtempSync(join(tmpdir(), 'gc-unit-toolchain-'));
  try {
    const out = join(root, 'out');
    mkdirSync(out);
    // A directory at compile.rc makes the append fail even for root.
    if (writeFails) mkdirSync(join(out, 'compile.rc'));
    const cjc = join(root, 'cjc');
    writeFileSync(cjc, `#!/usr/bin/env bash\nexit ${compilerRc}\n`);
    chmodSync(cjc, 0o755);
    // Same shell options as the production callers (gate_gc_unit.sh and the
    // run_*.sh scripts): a non-zero return must terminate the shell with that rc.
    const result = spawnSync('bash', ['-c',
      'set -euo pipefail; source "$1"; CJC_BIN="$2"; gc_unit_language_compile arg; echo GC_UNIT_COMPILE_CONTINUED',
      'probe', toolchain, cjc],
      { env: { ...process.env, GC_UNIT_OUT: out }, encoding: 'utf8' });
    assert.equal(result.signal, null, result.stderr);
    const continued = result.stdout.includes('GC_UNIT_COMPILE_CONTINUED');
    const recorded = writeFails ? null : readFileSync(join(out, 'compile.rc'), 'utf8');
    return { rc: result.status, continued, recorded, stderr: result.stderr };
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
}

test('compiler failure survives a compile.rc write failure', () => {
  const { rc, continued, stderr } = compile(37, true);
  assert.match(stderr, /compile\.rc/);
  assert.equal(rc, 37);
  assert.equal(continued, false);
});

test('compile.rc write failure is reported when the compiler succeeded', () => {
  const { rc, continued, stderr } = compile(0, true);
  assert.match(stderr, /compile\.rc/);
  // bash reports a failed >> redirection as status 1; that is write_rc.
  assert.equal(rc, 1);
  assert.equal(continued, false);
});

test('successful write records and returns the compiler rc', () => {
  const passed = compile(0, false);
  assert.equal(passed.rc, 0);
  assert.equal(passed.continued, true);
  assert.equal(passed.recorded, '0\n');
  const failed = compile(37, false);
  assert.equal(failed.rc, 37);
  assert.equal(failed.continued, false);
  assert.equal(failed.recorded, '37\n');
});
