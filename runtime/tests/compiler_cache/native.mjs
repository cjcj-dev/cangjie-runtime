#!/usr/bin/env node
// Run inside an allocated kkk2 build slot. This configures the product graph,
// builds its real C/C++ objects and observes a launcher that runs the compiler.
import { $ } from 'zx';
import { mkdir, writeFile, readFile, rm, copyFile, chmod, symlink } from 'node:fs/promises';
import { resolve, join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';

const [sourceArg, workArg, selection = 'all'] = process.argv.slice(2);
if (!sourceArg || !workArg || !['representative', 'relative', 'path', 'path-competition', 'all'].includes(selection)) throw new Error('usage: native.mjs <runtime source> <private work> [representative|relative|path|path-competition|all]');
const source = resolve(sourceArg), work = resolve(workArg);
await mkdir(work, { recursive: true });
const bin = join(work, 'bin'), build = join(work, 'build');
await mkdir(bin, { recursive: true });
const proxy = join(bin, 'cache-proxy.mjs');
await copyFile(fileURLToPath(new URL('./cache-proxy.mjs', import.meta.url)), proxy);
await chmod(proxy, 0o755);
for (const name of ['ccache', 'sccache', 'named-cache', 'path with spaces', 'cache-NOTFOUND']) {
  await rm(join(bin, name), { force: true });
  await symlink(proxy, join(bin, name));
}
await rm(join(bin, 'OFF'), { force: true });
await rm(join(work, 'named-cache'), { force: true });
await rm(join(work, 'second', 'named-cache'), { force: true });
const nonexec = join(bin, 'nonexec');
await copyFile(proxy, nonexec);
await chmod(nonexec, 0o644);
const calls = join(work, 'calls.jsonl');
const env = { ...process.env, PATH: `${bin}:/usr/local/bin:/usr/bin:/bin`, CJ_CACHE_TEST_LOG: calls,
  TMPDIR: join(work, 'tmp'), CCACHE_DIR: join(work, 'cache'), SCCACHE_DIR: join(work, 'sccache') };
for (const dir of [env.TMPDIR, env.CCACHE_DIR, env.SCCACHE_DIR]) await mkdir(dir, { recursive: true });
const normalPath = env.PATH;
const summary = { source, work, selection, assertions: [], commands: [], cases: [] };
const persist = () => writeFile(join(work, 'result.json'), JSON.stringify(summary, null, 2));
async function command(name, argv) {
  const start = Date.now();
  const result = await $({ cwd: work, env, quiet: true, nothrow: true })`${argv}`;
  const log = join(work, `${name}.log`);
  await writeFile(log, `argv=${JSON.stringify(argv)}\nstdout:\n${result.stdout}\nstderr:\n${result.stderr}\nrc=${result.exitCode}\n`);
  summary.commands.push({ name, argv, rc: result.exitCode, wall_ms: Date.now() - start, log });
  await persist();
  console.log(`CHILD ${name} rc=${result.exitCode} log=${log}`);
  return result;
}
function check(name, condition, observed) {
  summary.assertions.push({ name, pass: Boolean(condition), observed });
  console.log(`ASSERT_RAN ${name} ${condition ? 'PASS' : 'FAIL'} observed=${JSON.stringify(observed)}`);
  // Controlled cuts keep running the unchanged set to observe unrelated controls.
  // An ordinary assertion failure must stop its dependent cases immediately.
  if (!condition && process.env.CJ_CACHE_TEST_FAULT !== '1') throw new Error(`unexpected assertion failure: ${name}; stop dependent cases`);
}
const common = ['cmake', '-S', source, '-B', build, '-G', 'Ninja',
  '-DCMAKE_BUILD_TYPE=Release', `-DCMAKE_INSTALL_PREFIX=${join(work, 'install')}`,
  '-DCOPYGC_FLAG=1', '-DDOPRA_FLAG=1', '-DOHOS_FLAG=0', '-DANDROID_FLAG=0',
  '-DIOS_FLAG=0', '-DIOS_SIMULATOR_FLAG=0', '-DMACOS_FLAG=0', '-DEULER_FLAG=0',
  '-DRUNTIME_TRACE_FLAG=1', '-DDISABLE_VERSION_CHECK=1', '-DCJ_SDK_VERSION=0.0.0', '-DCMAKE_C_COMPILER=/usr/bin/clang',
  '-DCMAKE_CXX_COMPILER=/usr/bin/clang++', '-DCMAKE_AR_PATH=ar'];
const cObject = 'third_party/third_party_bounds_checking_function/CMakeFiles/boundscheck.dir/src/memset_s.c.o';
const cppObject = 'src/CMakeFiles/cangjie-runtime.dir/os/Processor.cpp.o';
async function runCase(name, flags, expected, invalid = false, regenerate = false) {
  await writeFile(calls, '');
  const configured = await command(`${name}-configure`, [...common, ...flags]);
  if (invalid) {
    check(`${name}.configure-reject`, configured.exitCode !== 0 && /Invalid CANGJIE_COMPILER_CACHE/.test(configured.stderr),
      { rc: configured.exitCode, diagnostic: configured.stderr.match(/Invalid CANGJIE_COMPILER_CACHE[^\n]*/)?.[0] });
    summary.cases.push({ name, configure: configured.exitCode, build: 'NOT_RUN(expected rejection)' });
    await persist();
    return;
  }
  if (configured.exitCode !== 0) throw new Error(`unexpected product configure failure: ${name}; stop dependent cases`);
  if (regenerate) {
    // The native graph's own reconfigure target invokes CMake from the build
    // directory, consuming the cache without resupplying the original -D input.
    const regenerated = await command(`${name}-regenerate`, ['cmake', '--build', build, '--target', 'rebuild_cache', '-j', String((await import('node:os')).availableParallelism())]);
    if (regenerated.exitCode !== 0) throw new Error(`unexpected native regeneration failure: ${name}; stop dependent cases`);
  }
  const configureCalls = (await readFile(calls, 'utf8')).trim().split('\n').filter(Boolean).map(JSON.parse);
  await copyFile(calls, join(work, `${name}-configure-calls.jsonl`));
  // The native CJThread graph has CXX sources; C is exercised by boundscheck.
  for (const [language, suffix] of [['CXX', '.cpp']]) {
    const observed = configureCalls.filter(x => x.args.some(a => a.includes('/CJThread/') && a.endsWith(suffix)));
    check(`${name}.cjthread-${language}-launcher`, expected ? observed.length > 0 && observed.every(x => x.launcher === expected && x.rc === 0) : observed.length === 0,
      { count: observed.length, launchers: [...new Set(observed.map(x => x.launcher))], compiler_rcs: [...new Set(observed.map(x => x.rc))] });
  }
  await writeFile(calls, '');
  // Remove only these private outputs to require a real compilation on every case.
  for (const object of [cObject, cppObject]) await rm(join(build, object), { force: true });
  const built = await command(`${name}-compile`, ['cmake', '--build', build, '--target', cObject, cppObject, '-j', String((await import('node:os')).availableParallelism())]);
  if (built.exitCode !== 0) throw new Error(`unexpected product compile failure: ${name}; stop dependent cases`);
  const records = (await readFile(calls, 'utf8')).trim().split('\n').filter(Boolean).map(JSON.parse);
  for (const [language, suffix, object] of [['C', '/src/memset_s.c', cObject], ['CXX', '/os/Processor.cpp', cppObject]]) {
    const observed = records.filter(x => x.args.some(a => a.endsWith(suffix)));
    check(`${name}.${language}-launcher`, expected ? observed.length === 1 && observed[0].launcher === expected && observed[0].rc === 0 : observed.length === 0, observed);
    const bytes = await readFile(join(build, object));
    check(`${name}.${language}-object`, bytes.subarray(0, 4).equals(Buffer.from([0x7f, 0x45, 0x4c, 0x46])),
      { sha256: createHash('sha256').update(bytes).digest('hex'), bytes: bytes.length });
  }
  await copyFile(calls, join(work, `${name}-calls.jsonl`));
  summary.cases.push({ name, configure: configured.exitCode, build: built.exitCode });
  await persist();
}
try {
  // The correction's representative enters the formerly failing relative path.
  if (selection === 'path' || selection === 'path-competition') {
    env.PATH = 'bin:/usr/local/bin:/usr/bin:/bin';
    if (selection === 'path-competition') {
      await mkdir(join(source, 'bin'), { recursive: true });
      await symlink(proxy, join(source, 'bin', 'named-cache'));
    }
    await runCase(selection, ['-DCANGJIE_DISABLE_COMPILER_CACHE=OFF', '-DCANGJIE_COMPILER_CACHE:STRING=named-cache'], join(bin, 'named-cache'));
  } else if (selection === 'relative') {
    await runCase('relative', ['-DCANGJIE_DISABLE_COMPILER_CACHE=OFF', '-DCANGJIE_COMPILER_CACHE:STRING=bin/sccache'], join(bin, 'sccache'), false, true);
  } else {
    await runCase('auto', ['-U', 'CANGJIE_COMPILER_CACHE', '-U', 'CMAKE_C_COMPILER_LAUNCHER', '-U', 'CMAKE_CXX_COMPILER_LAUNCHER', '-DCANGJIE_DISABLE_COMPILER_CACHE=OFF'], join(bin, 'ccache'));
  }
  if (selection === 'all') {
    await runCase('auto-repeat', [], join(bin, 'ccache'));
    const cache = await readFile(join(build, 'CMakeCache.txt'), 'utf8');
    check('auto.input-not-output', /^CANGJIE_COMPILER_CACHE:STRING=$/m.test(cache) && !/^_cj_cache_program:/m.test(cache), cache.match(/^CANGJIE_COMPILER_CACHE:.*$/m)?.[0]);
    await runCase('bare', ['-DCANGJIE_COMPILER_CACHE=named-cache'], join(bin, 'named-cache'));
    await runCase('bare-repeat', [], join(bin, 'named-cache'));
    await runCase('absolute', [`-DCANGJIE_COMPILER_CACHE:FILEPATH=${join(bin, 'sccache')}`], join(bin, 'sccache'));
    await runCase('relative', [`-DCANGJIE_COMPILER_CACHE:STRING=${relative(work, join(bin, 'sccache'))}`], join(bin, 'sccache'));
    await runCase('relative-repeat', [], join(bin, 'sccache'));
    await runCase('relative-filepath', ['-DCANGJIE_COMPILER_CACHE:FILEPATH=bin/sccache'], join(bin, 'sccache'));
    await runCase('relative-regenerate', ['-DCANGJIE_COMPILER_CACHE:STRING=bin/sccache'], join(bin, 'sccache'), false, true);
    await runCase('spaces', [`-DCANGJIE_COMPILER_CACHE=${join(bin, 'path with spaces')}`], join(bin, 'path with spaces'));
    await runCase('notfound-suffix', [`-DCANGJIE_COMPILER_CACHE:STRING=${join(bin, 'cache-NOTFOUND')}`], join(bin, 'cache-NOTFOUND'));
    await runCase('legacy-valid', [`-DCANGJIE_COMPILER_CACHE:FILEPATH=${join(bin, 'sccache')}`], join(bin, 'sccache'));
    await runCase('legacy-notfound', ['-DCANGJIE_COMPILER_CACHE:FILEPATH=CANGJIE_COMPILER_CACHE-NOTFOUND'], join(bin, 'ccache'));
    for (const [name, input] of [['missing-name', 'no-such-cache-1484'], ['missing-path', join(bin, 'absent')], ['missing-relative', 'bin/absent'], ['nonexec', nonexec], ['directory', bin], ['false-name', 'OFF'], ['explicit-notfound', 'CANGJIE_COMPILER_CACHE-NOTFOUND'], ['list', `${proxy};arg`]]) {
      await runCase(name, [`-DCANGJIE_COMPILER_CACHE:STRING=${input}`], null, true);
    }
    await runCase('disabled', ['-DCANGJIE_DISABLE_COMPILER_CACHE=ON', '-DCANGJIE_COMPILER_CACHE:STRING=bin/absent'], null);
    await runCase('disabled-user-launcher', [`-DCMAKE_C_COMPILER_LAUNCHER=${join(bin, 'named-cache')}`, `-DCMAKE_CXX_COMPILER_LAUNCHER=${join(bin, 'named-cache')}`], join(bin, 'named-cache'));
    await runCase('replace-input', ['-DCANGJIE_DISABLE_COMPILER_CACHE=OFF', '-DCANGJIE_COMPILER_CACHE:STRING=sccache'], join(bin, 'sccache'));
    // A once-valid legacy cache result that subsequently disappears must reject.
    await runCase('stale-setup', [`-DCANGJIE_COMPILER_CACHE:FILEPATH=${join(bin, 'sccache')}`], join(bin, 'sccache'));
    await rm(join(bin, 'sccache'));
    await runCase('stale-repeat', [], null, true);
    await symlink(proxy, join(bin, 'sccache'));
    await rm(join(bin, 'ccache'));
    const autoFlags = ['-U', 'CANGJIE_COMPILER_CACHE', '-U', 'CMAKE_C_COMPILER_LAUNCHER', '-U', 'CMAKE_CXX_COMPILER_LAUNCHER'];
    const noSystemCache = '-DCMAKE_IGNORE_PATH=/usr/bin;/bin;/usr/local/bin;/usr/local/sbin;/usr/sbin;/sbin;/usr/lib/ccache';
    await runCase('auto-sccache-only', [...autoFlags, noSystemCache], join(bin, 'sccache'));
    await rm(join(bin, 'sccache'));
    await runCase('auto-none', [...autoFlags, noSystemCache], null);
    await symlink(proxy, join(bin, 'OFF'));
    await runCase('false-name-present', ['-DCANGJIE_COMPILER_CACHE:STRING=OFF', '-U', 'CMAKE_IGNORE_PATH'], join(bin, 'OFF'));
    await mkdir(join(work, 'second'), { recursive: true });
    await symlink(proxy, join(work, 'second', 'named-cache'));
    env.PATH = 'bin:second:/usr/local/bin:/usr/bin:/bin';
    await runCase('path-relative', ['-DCANGJIE_COMPILER_CACHE:STRING=named-cache'], join(bin, 'named-cache'));
    await mkdir(join(source, 'bin'), { recursive: true });
    await symlink(proxy, join(source, 'bin', 'named-cache'));
    await runCase('path-source-competition', [], join(bin, 'named-cache'));
    env.PATH = 'second:bin:/usr/local/bin:/usr/bin:/bin';
    await runCase('path-order', [], join(work, 'second', 'named-cache'));
    await symlink(proxy, join(work, 'named-cache'));
    for (const [name, pathValue] of [['path-empty-first', ':bin:/usr/local/bin:/usr/bin:/bin'], ['path-empty-middle', 'absent::bin:/usr/local/bin:/usr/bin:/bin'], ['path-empty-last', '/usr/local/bin:/usr/bin:/bin:']]) {
      env.PATH = pathValue;
      await runCase(name, [], join(work, 'named-cache'));
    }
    env.PATH = normalPath;
  }
} catch (error) {
  summary.error = String(error);
  console.error(summary.error);
}
await rm(join(source, 'bin', 'named-cache'), { force: true });
await persist();
const failed = summary.assertions.filter(x => !x.pass).length;
console.log(`RESULT assertions=${summary.assertions.length} failed=${failed} error=${summary.error ?? 'none'}`);
process.exit(summary.error ? 2 : failed ? 1 : 0);
