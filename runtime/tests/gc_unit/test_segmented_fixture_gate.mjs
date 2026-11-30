#!/usr/bin/env zx
// Real gate/segmented scripts with controlled native-target and language dependencies.
// The small ELF reads a payload created in the producer's OUT; it performs no GC.
import test from 'node:test';
import assert from 'node:assert/strict';
import * as fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {spawnSync} from 'node:child_process';
import {createHash} from 'node:crypto';

const here = path.dirname(fileURLToPath(import.meta.url));
const source = process.env.HARNESS_SOURCE || path.resolve(here, '../../..');
const evidence = process.env.HARNESS_EVIDENCE_ROOT;
if (!evidence) throw new Error('set HARNESS_EVIDENCE_ROOT to a retained kkk2 lane directory');
fs.mkdirSync(evidence, {recursive: true});
const hash = f => createHash('sha256').update(fs.readFileSync(f)).digest('hex');
const write = (f, s, mode) => { fs.mkdirSync(path.dirname(f), {recursive: true}); fs.writeFileSync(f, s, mode ? {mode} : undefined); };
const run = (cmd, args, env = process.env) => spawnSync(cmd, args, {env, encoding: 'utf8', timeout: 60000, maxBuffer: 4 * 1024 * 1024});
const quote = s => "'" + s.replaceAll("'", "'\\''") + "'";
const assets = path.join(evidence, 'assets');
fs.mkdirSync(assets, {recursive: true});
write(path.join(assets, 'source-identities.json'), JSON.stringify(Object.fromEntries([
  'gate_gc_unit.sh', 'run_standalone.sh', 'run_segmented_array_managed.sh',
  'test_segmented_fixture_gate.mjs',
].map(f => [f, hash(path.join(source, 'runtime/tests/gc_unit', f))])), null, 2));
write(path.join(assets, 'dependency.c'), String.raw`
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
#ifdef FIXTURE_DEFAULT
  const int configuration = 0;
#else
  const int configuration = 1;
#endif
  if (argc == 1) {
    puts("HARNESS_LANGUAGE_DEPENDENCY no_real_language=1");
    puts("SEGMENTED_ARRAY_MANAGED_FIXTURE_OK checksum=37");
    return 0;
  }
  if (argc != 2 || strncmp(argv[1], "--gtest_filter=", 15)) return 81;
  const char *filter = argv[1] + 15;
  int mode = !strcmp(filter, "SegmentedArrayInit.EpochFlipRestartsAndRewritesPublishedBlock") ? 8 :
             !strcmp(filter, "SegmentedArrayInit.YoungGcRepairsIncompleteArrayRoot") ? 4 : 0;
  if (!mode) return 82;
  const char *out = getenv("GC_UNIT_OUT"), *lib = getenv("GCV2_RUNTIME_LIB_DIR");
  if (!out || !lib) return 83;
  char filename[8192], observed[8192], expected[8192];
  snprintf(filename, sizeof(filename), "%s/native-payload.txt", out);
  FILE *payload = fopen(filename, "r");
  if (!payload || !fgets(observed, sizeof(observed), payload)) return 84;
  fclose(payload);
  snprintf(expected, sizeof(expected), "OUT=%s LIBRARY=%s TOKEN=producer-value-1447\n", out, lib);
  if (strcmp(observed, expected)) return 85;
  snprintf(filename, sizeof(filename), "%s/native-observations.txt", out);
  FILE *observations = fopen(filename, "a");
  if (!observations) return 86;
  fprintf(observations, "mode=%d configuration=%d %s", mode, configuration, observed);
  fclose(observations);
  const char *injected_rc = getenv("HARNESS_NATIVE_RC");
  if (injected_rc && atoi(injected_rc)) return atoi(injected_rc);
  printf("HARNESS_NATIVE_OBSERVED mode=%d configuration=%d %s", mode, configuration, observed);
  printf("[  RUN   ] %s\n", filter);
  printf("GC_UNIT_OTHER_VM_OKIDOKI %s\n", filter);
  printf("SEGMENTED_RESULT_TARGET mode=%d mismatches=0 before=1 after=2 window=2 gc=1 header=1\n", mode);
  puts("SEGMENTED_PASSES=2");
  const char *tally = getenv("GC_UNIT_TALLY_FILE");
  if (!tally) return 87;
  FILE *completion = fopen(tally, "w");
  if (!completion) return 88;
  fputs("[========] 1 tests: 1 passed, 0 failed\n", completion);
  return fclose(completion) ? 89 : 0;
}
`);
for (const variant of ['testable', 'default']) {
  const result = run('cc', ['-O0', ...(variant === 'default' ? ['-DFIXTURE_DEFAULT'] : []), path.join(assets, 'dependency.c'), '-o', path.join(assets, variant)]);
  write(path.join(assets, `${variant}.build.log`), (result.stdout || '') + (result.stderr || ''));
  write(path.join(assets, `${variant}.build.json`), JSON.stringify({rc: result.status, signal: result.signal, sha256: result.status === 0 ? hash(path.join(assets, variant)) : null}));
  if (result.status !== 0) throw new Error(`controlled ELF preparation failed rc=${result.status}`);
}
const standaloneSource = fs.readFileSync(path.join(source, 'runtime/tests/gc_unit/run_standalone.sh'), 'utf8');
// Execute the actual candidate recipe-emission command, not a model of it.
const recipeCommand = standaloneSource.match(/^python3 - "\$OUT" "\$CXX" "\$RUNTIME_LIB_DIR" "\$COPY_OBJECT" <<'PYRECIPE'\n[\s\S]*?^PYRECIPE$/m)?.[0];
if (!recipeCommand) throw new Error('candidate standalone recipe command missing');

function fixture(name, {testable = true, fault = '', producerRc = 0} = {}) {
  const root = fs.mkdtempSync(path.join(evidence, name + '-'));
  const suite = path.join(root, 'runtime/tests/gc_unit'), lib = path.join(root, 'lib'), output = path.join(root, 'selected-output'), sdk = path.join(root, 'sdk');
  const copies = ['gate_gc_unit.sh', 'run_segmented_array_managed.sh', 'gate_evidence.py', 'language_toolchain.sh', 'product_test_configuration.py', 'product_test_configuration.mjs'];
  for (const f of copies) write(path.join(suite, f), fs.readFileSync(path.join(source, 'runtime/tests/gc_unit', f)));
  // The .py entries are compatibility shims that exec their .mjs siblings (cjcj#883).
  for (const f of ['resolve_runtime_headers.py', 'resolve_runtime_headers.mjs']) write(path.join(root, 'runtime/build', f), fs.readFileSync(path.join(source, 'runtime/build', f)));
  write(path.join(suite, 'source-identities.json'), JSON.stringify(Object.fromEntries(copies.map(f => [f, hash(path.join(suite, f))])), null, 2));
  for (const f of ['test_defect_regressions.cpp', 'so_reentry_probe.cpp', 'finalizer_trigger.cj', 'phase_entry_trigger.cj', 'phase_entry_major.cj', 'segmented_array_managed.cj']) write(path.join(suite, f), 'controlled dependency input\n');
  write(path.join(suite, 'CMakeLists.txt'), 'test_fixture.cpp\n');
  write(path.join(suite, 'known_failures.txt'), '# no failures waived\n');
  write(path.join(root, 'runtime/src/fixture.cpp'), '// no GC implementation\n');
  write(path.join(lib, 'libcangjie-runtime.so'), 'CONTROLLED PRODUCT DEPENDENCY, NOT A RUNTIME SO\n');
  write(path.join(lib, 'libboundscheck.so'), 'CONTROLLED BOUNDS DEPENDENCY, NOT A PRODUCT SO\n');
  const productFlags = testable ? ['-DMRT_TESTABLE_INTERNALS=1', '-DMRT_GC_UNIT_TESTS=1'] : [];
  const products = Object.fromEntries(['libcangjie-runtime.so', 'libboundscheck.so'].map(f => [f, hash(path.join(lib, f))]));
  const commands = [{directory: root, file: '/fixture/Heap/z/zGeneration.cpp', arguments: ['clang++', ...productFlags, '-c', '/fixture/Heap/z/zGeneration.cpp']}];
  write(path.join(output, 'runtime-build-inputs.txt'), JSON.stringify({products, commands}));
  // product_test_configuration.mjs reads the selected CMake build's compile_commands.json
  // from GCV2_RUNTIME_BUILD_DIR, defaulting to the parent of the output root.
  write(path.join(root, 'compile_commands.json'), JSON.stringify(commands, null, 2));
  write(path.join(suite, 'testable_product_hooks.py'), `import os,sys\nfrom pathlib import Path\nif os.environ.get('HARNESS_FAULT')=='unexpected':\n    (Path(os.environ['GC_UNIT_OUT'])/'cj_gc_unit').write_text('unexpected fixture input\\n')\nsys.exit(0 if os.environ['HARNESS_TESTABLE']=='1' else 2)\n`);
  write(path.join(root, 'bin/nm'), '#!/usr/bin/env bash\nexit 0\n', 0o755);
  write(path.join(sdk, 'lib/linux_x86_64_cjnative/libcangjie-std-core.a'), 'controlled std generation 1\n');
  write(path.join(suite, 'language_toolchain.py'), String.raw`import hashlib,json,os
from pathlib import Path
sdk=Path(os.environ['GC_UNIT_LANGUAGE_SDK'])
def digest(p): return hashlib.sha256(p.read_bytes()).hexdigest()
std=digest(sdk/'lib/linux_x86_64_cjnative/libcangjie-std-core.a')
print(json.dumps(dict(language=dict(cjc='controlled-cjc',llc='controlled-llc',opt='controlled-opt',std=std,std_core=std),compiler_host='controlled-host'),sort_keys=True))
`);
  write(path.join(sdk, 'bin/cjc'), '#!/usr/bin/env python3\nimport os,shutil,sys\nshutil.copy2(os.environ["HARNESS_ASSET"],sys.argv[sys.argv.index("-o")+1])\n', 0o755);
  for (const [f, stage] of [['run_finalizer_trigger.sh', 'finalizer'], ['run_phase_entry_trigger.sh', 'phase']]) {
    write(path.join(suite, f), `#!/usr/bin/env bash\nprintf '${stage} out=%s\\n' "$GC_UNIT_OUT" >>"$HARNESS_EVENTS"\nexit 0\n`, 0o755);
  }
  write(path.join(suite, 'run_so_reentry_bounded.sh'), '#!/usr/bin/env bash\nexit 0\n', 0o755);
  write(path.join(root, 'produce.py'), String.raw`import hashlib,json,os,shutil,sys,time
from pathlib import Path
out=Path(os.environ['GC_UNIT_OUT']); library=Path(os.environ['GCV2_RUNTIME_LIB_DIR']); out.mkdir(parents=True,exist_ok=True)
with open(os.environ['HARNESS_EVENTS'],'a') as events: events.write('producer build_only='+os.environ.get('GC_UNIT_BUILD_ONLY','unset')+' out='+str(out)+'\n')
time.sleep(float(os.environ.get('HARNESS_PRODUCER_SLEEP','0')))
rc=int(os.environ.get('HARNESS_PRODUCER_RC','0'))
if rc: sys.exit(rc)
asset=os.environ['HARNESS_DEFAULT_ASSET'] if os.environ.get('HARNESS_FAULT')=='config' else os.environ['HARNESS_ASSET']
shutil.copy2(asset,out/'cj_gc_unit'); shutil.copy2(asset,out/'cj_gc_forwarding_publication_unit')
(out/'compile-manifest.bin').write_bytes(b'main\0controlled-native-target.c\0controlled-native-target.o\0')
(out/'native-payload.txt').write_text('OUT='+str(out)+' LIBRARY='+str(library)+' TOKEN=producer-value-1447\n')
paths=[out/'cj_gc_unit',out/'cj_gc_forwarding_publication_unit',library/'libcangjie-runtime.so',library/'libboundscheck.so']
(out/'test-artifacts.sha256').write_text(''.join(hashlib.sha256(p.read_bytes()).hexdigest()+'  '+str(p)+'\n' for p in paths))
`);
  write(path.join(root, 'after-produce.py'), String.raw`import hashlib,json,os,shutil
from pathlib import Path
out=Path(os.environ['GC_UNIT_OUT']); fault=os.environ.get('HARNESS_FAULT','')
if fault=='missing': (out/'cj_gc_unit').unlink()
if fault=='facts': (out/'main-build-recipe.json').unlink()
if fault=='elf': shutil.copy2(os.environ['HARNESS_DEFAULT_ASSET'],out/'cj_gc_unit')
if fault=='so':
    selected=Path(os.environ['GCV2_RUNTIME_LIB_DIR'])/'libcangjie-runtime.so'
    selected.write_text('OTHER CONTROLLED PRODUCT PAIR\n')
    # The newly selected product B has its own valid recipe; only the native
    # fixture's just-linked facts still describe product A.
    recipe=Path(os.environ['GCV2_RUNTIME_OUTPUT_ROOT'])/'runtime-build-inputs.txt'
    inputs=json.loads(recipe.read_text())
    inputs['products'][selected.name]=hashlib.sha256(selected.read_bytes()).hexdigest()
    recipe.write_text(json.dumps(inputs))
if os.environ.get('GC_UNIT_BUILD_ONLY')=='0':
    Path(os.environ['GC_UNIT_TALLY_FILE']).write_text('[========] 3 tests: 3 passed, 0 failed\n')
`);
  const compileFlags = testable && fault !== 'config' ? [...productFlags, '-DMRT_PRODUCT_TESTABLE_INTERNALS=1'] : [];
  write(path.join(suite, 'run_standalone.sh'), `#!/usr/bin/env bash\n# test_fixture.cpp\nset -euo pipefail\nOUT="$GC_UNIT_OUT"\nRUNTIME_LIB_DIR="$GCV2_RUNTIME_LIB_DIR"\nCXX=controlled-native-target\nCOPY_OBJECT=''\nexport MAIN_COMPILE_FLAGS_SERIALIZED=${quote(compileFlags.join('\n'))}\npython3 ${quote(path.join(root, 'produce.py'))}\n${recipeCommand}\npython3 ${quote(path.join(root, 'after-produce.py'))}\necho CONTROLLED_NATIVE_TARGET_DONE build_only=\"$GC_UNIT_BUILD_ONLY\"\n`, 0o755);
  const env = {...process.env, PATH: path.join(root, 'bin') + ':' + process.env.PATH,
    GC_UNIT_GATE_CONTRACT_SELFTEST: '1', GC_UNIT_OUT: path.join(root, 'out'), GC_UNIT_GATE_STATUS: path.join(root, 'gate.status'),
    GC_UNIT_LANGUAGE_SDK: sdk, GC_UNIT_BUILD_SDK: sdk, GC_UNIT_CJC_RUNTIME_LIB_DIR: lib,
    GCV2_RUNTIME_LIB_DIR: lib, GCV2_RUNTIME_OUTPUT_ROOT: output, MRT_TESTABLE_INTERNALS: testable ? '1' : '0',
    HARNESS_TESTABLE: testable ? '1' : '0', HARNESS_EVENTS: path.join(root, 'events.txt'), HARNESS_ASSET: path.join(assets, 'testable'),
    HARNESS_DEFAULT_ASSET: path.join(assets, 'default'), HARNESS_FAULT: fault, HARNESS_PRODUCER_RC: String(producerRc),
    HARNESS_NATIVE_RC: fault === 'native-rc' ? '23' : '0',
    // Pin the selected CMake build to this fixture: an ambient GCV2_RUNTIME_BUILD_DIR
    // must never substitute another build's compile_commands.json.
    GCV2_RUNTIME_BUILD_DIR: root};
  for (const key of ['GCV2_RUNTIME_CONFIG', 'MRT_GC_UNIT_OHOS_HOST', 'GC_UNIT_GATE_SKIP', 'GC_UNIT_FILTER', 'GC_UNIT_TALLY_FILE', 'GC_UNIT_GATE_RESULT']) delete env[key];
  return {root, suite, env, lib, sdk};
}
function execute(f, mode = 'only', extra = {}) {
  const result = run('bash', [path.join(f.suite, 'gate_gc_unit.sh')], {...f.env, GC_UNIT_GATE_LANGUAGE_TESTS: mode, ...extra});
  const log = (result.stdout || '') + (result.stderr || '');
  const index = fs.readdirSync(f.root).filter(n => /^execution-\d+\.json$/.test(n)).length;
  write(path.join(f.root, `execution-${index}.log`), log);
  const statusPath = path.join(f.root, 'gate.status');
  const status = fs.existsSync(statusPath) ? Object.fromEntries(fs.readFileSync(statusPath, 'utf8').trim().split('\n').map(l => l.split(/=(.*)/s).slice(0,2))) : {};
  const events = fs.existsSync(f.env.HARNESS_EVENTS) ? fs.readFileSync(f.env.HARNESS_EVENTS, 'utf8').trim().split('\n').filter(Boolean) : [];
  const out = status.EVIDENCE_DIR;
  const observations = out && fs.existsSync(path.join(out, 'native-observations.txt')) ? fs.readFileSync(path.join(out, 'native-observations.txt'), 'utf8').trim().split('\n') : [];
  write(path.join(f.root, `execution-${index}.json`), JSON.stringify({rc: result.status, signal: result.signal, status, events, observations}, null, 2));
  return {rc: result.status, status, events, observations, out, log};
}
function target(id, condition, result) {
  console.log(`TARGET_ASSERT ${id} reached=1 pass=${Number(Boolean(condition))} rc=${result.rc} out=${result.out} observed=${JSON.stringify(result.observations ?? [])}`);
  assert.ok(condition, `TARGET_ASSERT ${id}; ${result.log}`);
}
const producers = r => r.events.filter(x => x.startsWith('producer '));
const observedBoth = r => r.observations.length === 2 && r.observations[0].startsWith('mode=8 ') && r.observations[1].startsWith('mode=4 ') && r.observations.every(x => x.includes(`OUT=${r.out} `) && x.includes('TOKEN=producer-value-1447'));

test('only produces fixture in the current OUT and consumes both windows', () => {
  const f = fixture('only'), r = execute(f);
  target('only-production-consumption', observedBoth(r) && r.rc === 0 && producers(r).length === 1 && producers(r)[0].includes('build_only=1 ') && r.out !== f.env.GC_UNIT_OUT && r.status.CPP_SUITE === 'NOT_RUN' && r.status.CPP_RUNNER_RC === 'NOT_RUN' && r.status.SEGMENTED_FIXTURE_RUNNER_RC === '0', r);
});
test('fresh all reuses its CPP-produced fixture and retains the suite tally', () => {
  const f = fixture('all'), r = execute(f, 'all', {GC_UNIT_BUILD_ONLY: '1'});
  target('all-single-production', r.rc === 0 && producers(r).length === 1 && producers(r)[0].includes('build_only=0 ') && observedBoth(r) && r.status.CPP_SUITE_SOURCE === 'FRESH' && r.status.SEGMENTED_FIXTURE_RUNNER_RC === 'NOT_RUN' && fs.readFileSync(path.join(r.out, 'gate_tally.txt'), 'utf8') === '[========] 3 tests: 3 passed, 0 failed\n', r);
});
test('CPP cache with fresh language builds in the new OUT', () => {
  const f = fixture('cpp-cache'), first = execute(f, 'all');
  write(path.join(f.sdk, 'lib/linux_x86_64_cjnative/libcangjie-std-core.a'), 'controlled std generation 2\n');
  fs.writeFileSync(f.env.HARNESS_EVENTS, '');
  const r = execute(f, 'all');
  target('cpp-cache-language-fresh', first.rc === 0 && r.rc === 0 && r.out !== first.out && r.status.CPP_SUITE_SOURCE === 'CACHE' && r.status.FINALIZER_TRIGGER_SOURCE === 'FRESH' && producers(r).length === 1 && producers(r)[0].includes('build_only=1 ') && observedBoth(r), r);
});
test('language cache does not produce or consume a fresh fixture', () => {
  const f = fixture('language-cache'), first = execute(f, 'all');
  fs.writeFileSync(f.env.HARNESS_EVENTS, '');
  const r = execute(f, 'all');
  target('language-cache-no-execution', first.rc === 0 && r.rc === 0 && r.events.length === 0 && r.observations.length === 0 && r.status.FINALIZER_TRIGGER_SOURCE === 'CACHE' && r.status.SEGMENTED_ARRAY_MANAGED_SOURCE === 'CACHE' && !fs.existsSync(path.join(r.out, 'cj_gc_unit')), r);
});
for (const cached of [false, true]) test(`defer ${cached ? 'cached' : 'fresh'} has no language/native-window execution`, () => {
  const f = fixture('defer-' + cached);
  const first = cached ? execute(f, 'all') : null;
  if (cached) fs.writeFileSync(f.env.HARNESS_EVENTS, '');
  const r = execute(f, 'defer');
  target('defer-' + cached, (!first || first.rc === 0) && r.rc === 0 && r.status.LANGUAGE_TESTS === 'LANGUAGE_DEFERRED' && r.observations.length === 0 && r.events.every(x => x.startsWith('producer ')) && producers(r).length === (cached ? 0 : 1), r);
});
test('default only does not acquire a testable native obligation', () => {
  const f = fixture('default', {testable: false}), r = execute(f);
  target('default-no-native', r.rc === 0 && producers(r).length === 0 && r.observations.length === 0 && r.status.SEGMENTED_ARRAY_MANAGED === 'NOT_RUN' && r.status.CPP_SUITE === 'NOT_RUN', r);
});
test('producer failure keeps its original rc and does not start consumers', () => {
  const f = fixture('producer-failure', {producerRc: 37}), r = execute(f);
  target('producer-original-rc', r.rc === 1 && r.status.SEGMENTED_FIXTURE_RUNNER_RC === '37' && r.status.SEGMENTED_RUNNER_RC === 'NOT_RUN' && r.events.length === 1 && r.status.LANGUAGE_TESTS !== 'LANGUAGE_DONE', r);
});
test('native consumer failure preserves the original process rc', () => {
  const f = fixture('native-rc', {fault: 'native-rc'}), r = execute(f);
  target('native-original-rc', r.rc === 1 && r.status.SEGMENTED_RUNNER_RC === '23' && r.status.SEGMENTED_ARRAY_MANAGED === 'FAIL' && r.observations.length === 1 && r.log.includes('SEGMENTED_EXTERNAL_WINDOW_FAILURE mode=full rc=23'), r);
});
test('missing producer is refused without inventing a runner rc', () => {
  const f = fixture('producer-missing');
  fs.unlinkSync(path.join(f.suite, 'run_standalone.sh'));
  const r = execute(f);
  target('producer-missing', r.rc === 1 && r.status.REASON === 'SEGMENTED_FIXTURE_PRODUCER_MISSING' && r.status.SEGMENTED_FIXTURE_RUNNER_RC === 'NOT_RUN' && r.events.length === 0, r);
});
test('unexpected fixture input is not overwritten by preparation', () => {
  const f = fixture('unexpected', {fault: 'unexpected'}), r = execute(f);
  target('unexpected-input-preserved', r.rc === 1 && r.status.REASON === 'SEGMENTED_FIXTURE_UNEXPECTED_INPUT' && producers(r).length === 0 && fs.readFileSync(path.join(r.out, 'cj_gc_unit'), 'utf8') === 'unexpected fixture input\n', r);
});
for (const [fault, diagnosis] of [['missing','MISSING'], ['facts','FACTS_MISSING'], ['elf','ELF_MISMATCH'], ['so','SO_MISMATCH'], ['config','CONFIGURATION_MISMATCH']]) test(`identity rejects ${fault} before native execution`, () => {
  const f = fixture('reject-' + fault, {fault}), r = execute(f);
  target('identity-' + fault, r.rc === 1 && r.status.SEGMENTED_RUNNER_RC === '2' && r.status.SEGMENTED_ARRAY_MANAGED === 'FAIL' && r.status.LANGUAGE_TESTS !== 'LANGUAGE_DONE' && r.observations.length === 0 && r.log.includes('SEGMENTED_EXTERNAL_FIXTURE_' + diagnosis), r);
});
for (const mode of ['construct', 'full', 'young']) test(`direct ${mode} preserves its own consumption responsibility`, () => {
  const f = fixture('direct-' + mode);
  f.env.GC_UNIT_OUT = path.join(f.root, 'direct-out');
  if (mode !== 'construct') {
    const producer = run('bash', [path.join(f.suite, 'run_standalone.sh')], {...f.env, GC_UNIT_BUILD_ONLY: '1'});
    write(path.join(f.root, 'direct-producer.log'), producer.stdout + producer.stderr);
    if (producer.status !== 0) throw new Error('direct controlled producer failed');
  }
  const raw = run('bash', [path.join(f.suite, 'run_segmented_array_managed.sh'), mode], f.env);
  const observation = path.join(f.env.GC_UNIT_OUT, 'native-observations.txt');
  const observations = fs.existsSync(observation) ? fs.readFileSync(observation, 'utf8').trim().split('\n') : [];
  const r = {rc: raw.status, out: f.env.GC_UNIT_OUT, log: raw.stdout + raw.stderr};
  write(path.join(f.root, 'direct.log'), r.log);
  target('direct-' + mode, r.rc === 0 && observations.length === (mode === 'construct' ? 0 : 1) && (mode === 'construct' || observations[0].startsWith('mode=' + (mode === 'full' ? '8' : '4') + ' ')), r);
});
test('only rejects a stale product SO before producing the native fixture', () => {
  const f = fixture('stale-so');
  const later = new Date(fs.statSync(path.join(f.lib, 'libcangjie-runtime.so')).mtimeMs + 60000);
  fs.utimesSync(path.join(f.root, 'runtime/src/fixture.cpp'), later, later);
  const r = execute(f);
  target('stale-so-before-fixture', r.rc === 4 && r.status.REASON === 'PRODUCT_SO_OLDER_THAN_SOURCES' && producers(r).length === 0 && r.events.length === 0 && r.observations.length === 0 && r.status.SEGMENTED_FIXTURE_RUNNER_RC === 'NOT_RUN' && r.status.LANGUAGE_TESTS !== 'LANGUAGE_DONE' && r.log.includes('is older than runtime sources'), r);
});
test('only rejects a product SO older than a .hpp header alone', () => {
  const f = fixture('stale-hpp');
  const so = fs.statSync(path.join(f.lib, 'libcangjie-runtime.so')).mtimeMs;
  const header = path.join(f.root, 'runtime/src/Heap/z/zIterator.inline.hpp');
  write(header, '// controlled header newer than the product SO\n');
  const later = new Date(so + 60000), earlier = new Date(so - 60000);
  fs.utimesSync(header, later, later);
  fs.utimesSync(path.join(f.root, 'runtime/src/fixture.cpp'), earlier, earlier);
  const r = execute(f);
  target('stale-hpp-before-fixture', r.rc === 4 && r.status.REASON === 'PRODUCT_SO_OLDER_THAN_SOURCES' && producers(r).length === 0 && r.events.length === 0 && r.observations.length === 0 && r.status.SEGMENTED_FIXTURE_RUNNER_RC === 'NOT_RUN' && r.status.LANGUAGE_TESTS !== 'LANGUAGE_DONE' && r.log.includes('zIterator.inline.hpp'), r);
});
for (const mode of ['only', 'cpp-cache']) test(`${mode} native fixture build inherits GC_UNIT_TIMEOUT`, () => {
  const f = fixture('timeout-' + mode);
  const first = mode === 'cpp-cache' ? execute(f, 'all') : null;
  if (first) {
    write(path.join(f.sdk, 'lib/linux_x86_64_cjnative/libcangjie-std-core.a'), 'controlled std generation 2\n');
    fs.writeFileSync(f.env.HARNESS_EVENTS, '');
  }
  const r = execute(f, first ? 'all' : 'only', {GC_UNIT_TIMEOUT: '2', HARNESS_PRODUCER_SLEEP: '20'});
  target('fixture-timeout-' + mode, (!first || first.rc === 0) && r.rc === 6 && r.status.REASON === 'SEGMENTED_FIXTURE_BUILD_TIMEOUT' && r.status.SEGMENTED_FIXTURE_RUNNER_RC === '124' && producers(r).length === 1 && producers(r)[0].includes('build_only=1 ') && r.events.length === 1 && r.observations.length === 0 && r.status.LANGUAGE_TESTS !== 'LANGUAGE_DONE' && (!first || r.status.CPP_SUITE_SOURCE === 'CACHE') && r.log.includes('did not finish within 2s'), r);
});
test('ambient GCV2_RUNTIME_BUILD_DIR cannot replace the fixture compile_commands.json', () => {
  const poison = fs.mkdtempSync(path.join(evidence, 'poison-build-'));
  write(path.join(poison, 'compile_commands.json'), JSON.stringify([{directory: poison, file: '/poison/Heap/z/zGeneration.cpp', arguments: ['clang++', '-c', '/poison/Heap/z/zGeneration.cpp']}]));
  const saved = process.env.GCV2_RUNTIME_BUILD_DIR;
  process.env.GCV2_RUNTIME_BUILD_DIR = poison;
  try {
    const f = fixture('ambient-build-dir'), r = execute(f);
    target('ambient-build-dir-isolated', r.rc === 0 && observedBoth(r) && producers(r).length === 1 && producers(r)[0].includes('build_only=1 ') && r.status.SEGMENTED_ARRAY_MANAGED === 'PASS', r);
  } finally {
    if (saved === undefined) delete process.env.GCV2_RUNTIME_BUILD_DIR; else process.env.GCV2_RUNTIME_BUILD_DIR = saved;
  }
});

test('OKIDOKI emitter starts its own line after a partial product log line', () => {
  // run_segmented_array_managed.sh:139 keeps the exact-line classifier; gc_unittest.hpp
  // CompleteTestRun must therefore emit the sentinel on a clean line.
  const runner = fs.readFileSync(path.join(source, 'runtime/tests/gc_unit/run_segmented_array_managed.sh'), 'utf8');
  assert.ok(runner.includes('/usr/bin/grep -Fqx "GC_UNIT_OTHER_VM_OKIDOKI $filter" "$log"'), 'runner exact-line classifier changed');
  const header = fs.readFileSync(path.join(source, 'runtime/tests/gc_unit/gc_unittest.hpp'), 'utf8');
  const format = header.match(/std::fprintf\(stderr, "((?:\\n)?GC_UNIT_OTHER_VM_OKIDOKI %s\\n)", otherVmChild\);/)?.[1];
  assert.ok(format, 'CompleteTestRun OKIDOKI emitter missing');
  const filter = 'SegmentedArrayInit.EpochFlipRestartsAndRewritesPublishedBlock';
  const partial = '2026-11-30 14:46:10';  // product logger timestamp without a newline (R6 kkk2 full window)
  const classify = text => {
    const log = path.join(fs.mkdtempSync(path.join(evidence, 'okidoki-line-')), 'window.log');
    write(log, text);
    return run('/usr/bin/grep', ['-Fqx', `GC_UNIT_OTHER_VM_OKIDOKI ${filter}`, log]).status;
  };
  assert.equal(classify(`${partial}GC_UNIT_OTHER_VM_OKIDOKI ${filter}\n`), 1, 'glued sentinel must stay rejected');
  assert.equal(classify(partial + format.replaceAll('\\n', '\n').replace('%s', filter)), 0, 'emitted sentinel must be an exact line');
});
