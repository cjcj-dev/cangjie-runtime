#!/usr/bin/env node
// Device wiring only: controlled admission producer and compiler dependency.
// The real shell helper, JSON parser, receipt writer and phase entry are intact.
const { $ } = await import(process.env.GC_UNIT_TEST_ZX_MODULE || 'zx');
import { mkdir, writeFile, readFile, stat, open, unlink } from 'node:fs/promises';
import { resolve, join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';

const unit = dirname(fileURLToPath(import.meta.url));
const root = resolve(unit, '../../..');
const out = resolve(process.argv[2]);
const only = process.argv[3];
await mkdir(out, { recursive: true });
const exists = async p => stat(p).then(s => s.isFile(), () => false);
const read = async p => stat(p).then(s => s.isFile() ? readFile(p, 'utf8').catch(() => null) : null, () => null);
const executable = async (path, body) => writeFile(path, '#!/usr/bin/env node\n' + body, { mode: 0o755 });
let failures = 0;
const records = [];
// Each added case follows a distinct exit/record branch of the real runner.
const exitScenarios = {
  'exit-admission-stderr-full': { reject: true, stderr: 'full', rc: 23 },
  'exit-admission-stderr-closed': { reject: true, stderr: 'closed', rc: 23 },
  'exit-admission-both-status-stderr-full': { reject: true, fault: 'both-status', stderr: 'full', rc: 23, noExit: true },
  'exit-missing-runtime-stderr-full': { missing: 'runtime', stderr: 'full', rc: 2 },
  'exit-missing-runtime-status-stderr-full': { missing: 'runtime', fault: 'exit-status', stderr: 'full', rc: 2, noExit: true },
  'exit-missing-request-stderr-full': { missing: 'request', complete: true, stderr: 'full', rc: 2 },
  'exit-missing-minor-stderr-full': { missing: 'minor', complete: true, stderr: 'full', rc: 2 },
  'exit-missing-major-stderr-full': { missing: 'major', complete: true, stderr: 'full', rc: 2 },
  'exit-success-stdout-full': { complete: true, stdout: 'full', rc: 0 },
  'exit-success-stderr-full': { complete: true, stderr: 'full', rc: 0 },
  'exit-success-status-stderr-full': { complete: true, fault: 'exit-status', stderr: 'full', rc: 1, noExit: true },
  'exit-identity-stream-stderr-full': { fault: 'identity-stream', stderr: 'full', rc: 1, noIdentity: true },
  'exit-admission-log-path': { fault: 'admission-log', rc: 1, noIdentity: true, admissionRc: 1 },
  'exit-analyzer-failure-stderr-full': { complete: true, fault: 'analyzer-failure', stderr: 'full', rc: 1, allChecks: true },
  'exit-major-failure-stderr-full': { complete: true, fault: 'major-failure', stderr: 'full', rc: 1, allChecks: true },
  'exit-guard-failure-stderr-full': { complete: true, fault: 'guard-failure', stderr: 'full', rc: 1, allChecks: true },
  'exit-analyzer-state-stream': { complete: true, fault: 'analyzer-state', rc: 1 },
  'exit-program-state-path': { complete: true, fault: 'program-state', rc: 1 },
  'exit-minor-guard-state-path': { complete: true, fault: 'minor-guard-state', rc: 1, allChecks: true },
  'exit-major-guard-state-stream': { complete: true, fault: 'major-guard-state', rc: 1, allChecks: true },
  'exit-guard-failure-and-state': { complete: true, fault: 'guard-failure-and-state', rc: 1, allChecks: true },
};
for (const name of ['saved-before-call', 'admission-failure', 'parse-failure', 'receipt-write-failure', 'status-write-failure', 'successful-exit', 'successful-status-write-failure', 'missing-field', 'admission-status-write-failure', 'missing-runtime-setting', 'receipt-stream-write-failure', 'admission-and-status-write-failure', 'admission-and-both-status-write-failure', 'admission-and-status-stream-write-failure', 'admission-and-error-read-failure', ...Object.keys(exitScenarios)]) {
  if (only === 'remaining' ? name === 'saved-before-call' : only && only !== name) continue;
  const scenario = exitScenarios[name];
  const dir = join(out, name);
  const bin = join(dir, 'dependencies');
  const run = join(dir, 'OUT');
  const runtime = join(dir, 'runtime');
  await Promise.all([mkdir(bin, { recursive: true }), mkdir(run, { recursive: true }), mkdir(runtime, { recursive: true }), mkdir(join(dir, 'test-sdk/bin'), { recursive: true })]);
  await Promise.all(['libcangjie-runtime.so', 'libboundscheck.so'].map(n => writeFile(join(runtime, n), 'CONTROLLED TEST INPUT; NO PRODUCT SO\n')));
  const identity = JSON.stringify({ language: { cjc: 'test-cjc', llc: 'test-llc', opt: 'test-opt', std: 'test-std', std_core: 'test-core' }, compiler_host: 'test-host', controlled_test_input: true, invocation: dir }, null, 2);
  await writeFile(join(dir, 'returned.json'), identity + '\n');
  // Plant a prior successful record: rejected current calls must discard it.
  await writeFile(join(run, 'toolchain.identity.json'), '{"stale":true}\n');
  await writeFile(join(run, 'phase_entry.rc'), '0\n');
  await executable(join(bin, 'python3'), `
import { readFileSync, appendFileSync, mkdirSync, symlinkSync, unlinkSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
const args=process.argv.slice(2), env=process.env;
if (args[0]?.endsWith('/language_toolchain.py')) {
  appendFileSync(env.TEST_CALLS, 'admission\\n');
  if (env.TEST_FAULT==='both-status') { mkdirSync(env.GC_UNIT_OUT+'/admission.rc'); mkdirSync(env.GC_UNIT_OUT+'/phase_entry.rc'); }
  if (env.TEST_FAULT==='exit-status') mkdirSync(env.GC_UNIT_OUT+'/phase_entry.rc');
  if (env.TEST_FAULT==='identity-stream') symlinkSync('/dev/full', env.GC_UNIT_OUT+'/toolchain.identity.json');
  if (env.TEST_FAULT==='analyzer-state') symlinkSync('/dev/full', env.GC_UNIT_OUT+'/schema_ledger.unit.rc');
  if (env.TEST_FAULT==='program-state') mkdirSync(env.GC_UNIT_OUT+'/program.rc');
  if (env.TEST_FAULT==='minor-guard-state') mkdirSync(env.GC_UNIT_OUT+'/minor.guard.rc');
  if (['major-guard-state','guard-failure-and-state'].includes(env.TEST_FAULT)) symlinkSync('/dev/full', env.GC_UNIT_OUT+'/major.guard.rc');
  if (env.TEST_REJECT==='1') { console.error('CONTROLLED_ADMISSION_REJECT'); process.exit(23); }
  if (env.TEST_CASE==='admission-failure') { console.error('CONTROLLED_ADMISSION_REJECT'); process.exit(23); }
  if (env.TEST_CASE.startsWith('admission-and-')) {
    if (env.TEST_CASE==='admission-and-status-stream-write-failure') symlinkSync('/dev/full', env.GC_UNIT_OUT+'/admission.rc');
    else mkdirSync(env.GC_UNIT_OUT+'/admission.rc');
    if (env.TEST_CASE==='admission-and-both-status-write-failure') mkdirSync(env.GC_UNIT_OUT+'/phase_entry.rc');
    console.error('CONTROLLED_ADMISSION_REJECT');
    if (env.TEST_CASE==='admission-and-error-read-failure') unlinkSync(env.GC_UNIT_OUT+'/admission.stderr');
    process.exit(23);
  }
  if (env.TEST_CASE==='admission-status-write-failure') mkdirSync(env.GC_UNIT_OUT+'/admission.rc');
  if (env.TEST_CASE==='receipt-stream-write-failure') symlinkSync('/dev/full', env.GC_UNIT_OUT+'/toolchain.identity.json');
  if (env.TEST_CASE==='receipt-write-failure') mkdirSync(env.GC_UNIT_OUT+'/toolchain.identity.json');
  if (env.TEST_CASE==='status-write-failure' || env.TEST_CASE==='successful-status-write-failure') mkdirSync(env.GC_UNIT_OUT+'/phase_entry.rc');
  process.stdout.write(env.TEST_CASE==='parse-failure' ? '{invalid json\\n' : env.TEST_CASE==='missing-field' ? '{}' : readFileSync(env.TEST_RETURNED));
} else if ((env.TEST_COMPLETE==='1' || env.TEST_CASE.startsWith('successful-')) && (args[0]==='-m' || args[0]?.endsWith('/wait_phase_entry_cycle.py') || args[0]?.endsWith('/phase_entry_guard.py'))) {
  appendFileSync(env.TEST_CALLS, 'controlled-external:'+args[0]+'\\n');
  if (args[0]?.endsWith('/wait_phase_entry_cycle.py')) {
    const { writeFileSync }=await import('node:fs'); writeFileSync(args[2], 'CONTROLLED MINOR RESULT\\n');
  }
  if (args[0]==='-m' && env.TEST_FAULT==='analyzer-failure') process.exit(19);
  if (args[0]?.endsWith('/phase_entry_guard.py') && args[1]==='major' && ['guard-failure','guard-failure-and-state'].includes(env.TEST_FAULT)) process.exit(17);
} else {
  const r=spawnSync('/usr/bin/python3', args, {stdio:'inherit', env});
  process.exit(r.status ?? 127);
}
`);
  await executable(join(bin, 'controlled-compiler.mjs'), `
import { readFileSync, writeFileSync, chmodSync } from 'node:fs';
writeFileSync(process.env.TEST_COMPILE, JSON.stringify({receipt: (()=>{try{return readFileSync(process.env.GC_UNIT_OUT+'/toolchain.identity.json','utf8')}catch{return null}})()}));
if (process.env.TEST_COMPLETE==='1' || process.env.TEST_CASE.startsWith('successful-')) {
  const args=process.argv.slice(2), output=args[args.indexOf('-o')+1];
  writeFileSync(output, '#!/usr/bin/env node\\nconsole.log("CONTROLLED EXTERNAL RESULT; NO GC");\\n' + (process.env.TEST_FAULT==='major-failure' && output.endsWith('phase_entry_major') ? 'process.exit(29);\\n' : '')); chmodSync(output, 0o755); process.exit(0);
}
console.error('CONTROLLED_DEPENDENT_CALL_STOP rc=37; no C++/CJ compilation');
process.exit(37);
`);
  await executable(join(bin, 'ldd'), `console.log('CONTROLLED EXTERNAL LDD; NO PRODUCT ELF');`);
  await writeFile(join(dir, 'test-sdk/bin/cjc'), '#!/usr/bin/env node\nimport {spawnSync} from "node:child_process"; const r=spawnSync(process.env.CXX,process.argv.slice(2),{stdio:"inherit",env:process.env}); process.exit(r.status ?? 127);\n', {mode:0o755});
  const env = { ...process.env, PATH: bin + ':' + process.env.PATH, GC_UNIT_SOURCE_ROOT: root, GC_UNIT_OUT: run, GCV2_RUNTIME_LIB_DIR: runtime, GC_UNIT_LANGUAGE_SDK: join(dir, 'test-sdk'), CXX: join(bin, 'controlled-compiler.mjs'), TEST_CASE: name, TEST_CALLS: join(dir, 'calls.txt'), TEST_RETURNED: join(dir, 'returned.json'), TEST_COMPILE: join(dir, 'compile-observation.json'), GC_UNIT_CJC_RUNTIME_LIB_DIR: runtime, PYTHONDONTWRITEBYTECODE: '1' };
  if (scenario) {
    env.TEST_COMPLETE = scenario.complete ? '1' : '0';
    env.TEST_REJECT = scenario.reject ? '1' : '0';
    env.TEST_FAULT = scenario.fault || '';
    if (scenario.missing === 'runtime') await unlink(join(runtime, 'libcangjie-runtime.so'));
    if (scenario.fault === 'admission-log') await mkdir(join(run, 'admission.stdout'));
    if (['request', 'minor', 'major'].includes(scenario.missing)) {
      env.PHASE_ENTRY_REUSE_ELFS = '1';
      if (scenario.missing !== 'request') await writeFile(join(run, 'libphase_entry_request.so'), 'CONTROLLED REQUEST INPUT; NO SO\n');
      for (const mode of ['minor', 'major']) {
        if (scenario.missing !== mode) await executable(join(run, 'phase_entry_' + mode), 'console.log("CONTROLLED REUSE INPUT; NO GC");');
      }
    }
  }
  if (name === 'missing-runtime-setting') delete env.GCV2_RUNTIME_LIB_DIR;
  let result;
  if (scenario) {
    const stdout = scenario.stdout === 'full' ? await open('/dev/full', 'w') : null;
    const stderr = scenario.stderr === 'full' ? await open('/dev/full', 'w') : null;
    // Closing the FD inside bash still enters the same script; no shell function
    // or product command is replaced. /dev/full tests actual write failure.
    const args = scenario.stderr === 'closed'
      ? ['-c', 'exec 2>&-; exec bash "$1"', 'entry', join(unit, 'run_phase_entry_trigger.sh')]
      : [join(unit, 'run_phase_entry_trigger.sh')];
    const child = spawnSync('bash', args, { env, encoding: 'utf8', stdio: ['ignore', stdout?.fd ?? 'pipe', stderr?.fd ?? 'pipe'] });
    await Promise.all([stdout?.close(), stderr?.close()]);
    if (child.error || child.signal) throw child.error || new Error('entry signal ' + child.signal);
    result = { exitCode: child.status, stdout: child.stdout || '', stderr: child.stderr || '' };
  } else {
    result = await $({ env, quiet: true, nothrow: true })`bash ${join(unit, 'run_phase_entry_trigger.sh')}`;
  }
  await writeFile(join(dir, 'entry.stdout'), result.stdout);
  await writeFile(join(dir, 'entry.stderr'), result.stderr);
  const saved = await read(join(run, 'toolchain.identity.json'));
  const invoked = await exists(env.TEST_COMPILE);
  const admission = await read(join(run, 'admission.rc'));
  const exit = await read(join(run, 'phase_entry.rc'));
  const calls = await read(env.TEST_CALLS);
  const checks = scenario ? {
    EXIT_CHAIN_PROCESS_RC: result.exitCode === scenario.rc,
    EXIT_CHAIN_STATUS_VALUE: exit === (scenario.noExit ? null : `${scenario.rc}\n`),
    EXIT_CHAIN_ADMISSION_VALUE: admission === (scenario.fault === 'both-status' ? null : scenario.admissionRc !== undefined ? `${scenario.admissionRc}\n` : scenario.reject ? '23\n' : '0\n'),
    EXIT_CHAIN_IDENTITY_VALUE: scenario.reject || scenario.noIdentity ? saved === null : saved === identity + '\n',
    EXIT_CHAIN_NO_FALSE_SUCCESS: scenario.rc === 0 || !result.stdout.includes('PHASE_ENTRY_TRIGGER_OK'),
    EXIT_CHAIN_DEPENDENT_BOUNDARY: invoked === Boolean(scenario.complete && !scenario.missing && scenario.fault !== 'analyzer-state'),
    ...(scenario.allChecks ? { EXIT_CHAIN_ALL_CHECKS_REACHED: calls?.split('controlled-external:').length === 5 } : {}),
    ...(scenario.fault === 'analyzer-failure' ? { EXIT_CHAIN_ANALYZER_RESULT: await read(join(run, 'schema_ledger.unit.rc')) === '19\n' } : {}),
    ...(scenario.fault === 'major-failure' ? { EXIT_CHAIN_PROGRAM_RESULT: await read(join(run, 'program.rc')) === 'minor_rc=0\nmajor_rc=29\n' } : {}),
    ...(['guard-failure','guard-failure-and-state'].includes(scenario.fault) ? { EXIT_CHAIN_GUARD_RESULT: scenario.fault === 'guard-failure-and-state' ? await exists(join(run, 'major.guard.log')) : await read(join(run, 'major.guard.rc')) === '17\n' } : {}),
  } : name.startsWith('successful-') ? {
    SAME_RETURNED_VALUE_BEFORE_CALL: saved === identity + '\n' && JSON.parse(await read(env.TEST_COMPILE) || '{}').receipt === identity + '\n',
    SUCCESS_EXIT_STATUS: result.exitCode === (name === 'successful-exit' ? 0 : 1) && exit === (name === 'successful-exit' ? '0\n' : null),
    SUCCESS_PRINT_AFTER_STATUS_WRITE: result.stdout.includes('PHASE_ENTRY_TRIGGER_OK') === (name === 'successful-exit'),
    ...(name === 'successful-status-write-failure' ? {SUCCESS_STATUS_WRITE_FAILURE_RC: result.stderr.includes('PHASE_ENTRY_STATUS_WRITE_FAIL rc=1 invocation_rc=0')} : {}),
    ALL_CONTROLLED_DEPENDENCIES_REACHED: invoked && calls?.split('controlled-external:').length === 5 && admission === '0\n',
  } : name === 'saved-before-call' ? {
    SAME_RETURNED_VALUE_BEFORE_CALL: saved === identity + '\n' && JSON.parse(await read(env.TEST_COMPILE) || '{}').receipt === identity + '\n',
    CALL_RC_RETAINED: !result.stdout.includes('PHASE_ENTRY_TRIGGER_OK') && result.exitCode === 37 && exit === '37\n' && admission === '0\n',
    SINGLE_ADMISSION: calls === 'admission\n',
  } : name === 'status-write-failure' ? {
    ORIGINAL_CALL_RC_ON_STATUS_WRITE_FAILURE: invoked && result.exitCode === 37 && result.stderr.includes('invocation_rc=37') && exit === null,
    SAME_RETURNED_VALUE_BEFORE_CALL: saved === identity + '\n' && JSON.parse(await read(env.TEST_COMPILE) || '{}').receipt === identity + '\n',
  } : name.startsWith('admission-and-') ? {
    ORIGINAL_ADMISSION_RC_ON_STATUS_WRITE_FAILURE: result.exitCode === 23,
    ADMISSION_STATUS_WRITE_FAILURE_REPORTED: result.stderr.includes('PHASE_ENTRY_ADMISSION_STATUS_WRITE_FAIL rc=1 admission_rc=23'),
    ...(name === 'admission-and-error-read-failure'
      ? { ADMISSION_ERROR_READ_FAILURE_REPORTED: result.stderr.includes('admission.stderr') }
      : { ORIGINAL_ADMISSION_ERROR_REPORTED: result.stderr.includes('CONTROLLED_ADMISSION_REJECT') }),
    FAILURE_STOPS_DEPENDENT_CALL: !invoked && !result.stdout.includes('PHASE_ENTRY_TRIGGER_OK') && calls === 'admission\n',
    NO_SUCCESSFUL_IDENTITY: saved === null,
    COMPOUND_EXIT_STATUS: name === 'admission-and-both-status-write-failure'
      ? exit === null && result.stderr.includes('PHASE_ENTRY_STATUS_WRITE_FAIL rc=1 invocation_rc=23')
      : exit === '23\n',
  } : {
    FAILURE_STOPS_DEPENDENT_CALL: !invoked && !result.stdout.includes('PHASE_ENTRY_TRIGGER_OK'),
    NO_SUCCESSFUL_IDENTITY: saved === null,
    FAILURE_RC_RETAINED: result.exitCode === (name === 'admission-failure' ? 23 : 1) && exit === `${result.exitCode}\n` && admission === (['admission-status-write-failure', 'missing-runtime-setting'].includes(name) ? null : ['receipt-write-failure', 'receipt-stream-write-failure'].includes(name) ? '0\n' : `${result.exitCode}\n`),
  };
  for (const [assertion, passed] of Object.entries(checks)) {
    console.log(`TARGET_ASSERT ${passed ? 'PASS' : 'FAIL'} case=${name} assertion=${assertion} entry_rc=${result.exitCode}`);
    failures += Number(!passed);
  }
  records.push({ name, checks, entry_rc: result.exitCode, saved, invoked, admission, exit, calls });
}
await writeFile(join(out, 'results.json'), JSON.stringify(records, null, 2) + '\n');
console.log(`RESULT cases=${records.length} assertions=${records.reduce((n,r)=>n+Object.keys(r.checks).length,0)} failures=${failures}`);
process.exitCode = failures ? 1 : 0;
