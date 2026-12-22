#!/usr/bin/env zx
// Object-level regression, runnable on any host with LLVM's cross assemblers.
// No SDK/sysroot is needed. This does not substitute for native GC/EH tests.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {spawnSync} from 'node:child_process';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const args = process.argv.slice(2);
const option = name => args.includes(name) ? args[args.indexOf(name) + 1] : undefined;
const keep = option('--out');
const out = keep ? path.resolve(keep) : fs.mkdtempSync(path.join(os.tmpdir(), 'cj-stub-ranges-'));
fs.mkdirSync(out, {recursive: true});
const tools = {clang: process.env.CLANG || 'clang', nm: process.env.LLVM_NM || 'llvm-nm',
  objdump: process.env.LLVM_OBJDUMP || 'llvm-objdump', readobj: process.env.LLVM_READOBJ || 'llvm-readobj'};
const commands = [], results = [], negative = [];
function run(tool, argv) {
  const r = spawnSync(tools[tool] || tool, argv, {cwd: root, encoding: 'utf8', maxBuffer: 32 * 1024 * 1024});
  commands.push({command: [tools[tool] || tool, ...argv], status: r.status, stdout: r.stdout, stderr: r.stderr});
  assert.equal(r.status, 0, `${tool} ${argv.join(' ')}\n${r.error || r.stderr || r.stdout}`);
  assert.equal(r.stderr, '', `unexpected diagnostic: ${r.stderr}`);
  return r.stdout;
}
const targets = [
  ['x86_64_linux', 'x86_64-linux-gnu'], ['aarch64_linux', 'aarch64-linux-gnu'],
  ['arm_linux', 'arm-linux-gnueabihf', ['-march=armv7-a', '-mfpu=neon', '-mfloat-abi=hard']],
  ['aarch64_macos', 'aarch64-apple-macos11'], ['x86_64_macos', 'x86_64-apple-macos11'],
  ['aarch64_ios', 'aarch64-apple-ios14'], ['x86_64_ios', 'x86_64-apple-ios14-simulator'],
  ['x86_64_windows', 'x86_64-w64-mingw32'],
];
const names = ['C2NStub', 'CalleeSavedStub', 'StackGrowStub', 'HandleSafepointStub', 'HandleReturnSafepointStub'];
const anchors = {C2NStub: 'C2NStub', StackGrowStub: 'StackGrowStub',
  HandleSafepointStub: 'SafepointHandlerStub', HandleReturnSafepointStub: 'ReturnSafepointHandlerStub',
  ExclusiveScope: 'ExclusiveStub'};
const entries = ['MCC_ThrowException', 'MCC_ThrowStackOverflowError', 'MCC_LoadPackage',
  'MCC_GetSubPackages', 'MCC_StartCpuProfiling', 'MCC_StopCpuProfiling',
  'MCC_SetReferenceMethods', 'MRT_PreInitializePackage'];
function inspect(object) {
  const nm = run('nm', ['--defined-only', '-an', object]);
  const dis = run('objdump', ['-dr', ...(path.basename(object).startsWith('aarch64_') ? ['--mattr=+v8.3a'] : []), object]);
  fs.writeFileSync(object + '.nm', nm);
  fs.writeFileSync(object + '.dis', dis);
  const symbols = new Map();
  for (const line of nm.split('\n')) {
    const m = line.match(/^([0-9a-f]+)\s+[A-Za-z]\s+(\S+)$/);
    if (m) symbols.set(m[2].replace(/^_(?=(?:CJ_|unwindPC|windows|ExecuteExclusive))/, ''), parseInt(m[1], 16));
  }
  const instructions = [], relocations = [];
  for (const line of dis.split('\n')) {
    const m = line.match(/^\s*([0-9a-f]+):\s+((?:(?:[0-9a-f]{2}|[0-9a-f]{8})\s+)+)\s*([a-z][a-z0-9.]*)\s*(.*)$/);
    if (m) instructions.push({pc: parseInt(m[1], 16), size: m[2].replace(/\s/g, '').length / 2,
      bytes: m[2].replace(/\s/g, ''), op: m[3], operands: m[4]});
    const rel = line.match(/^\s*([0-9a-f]+):\s+((?:R_|ARM64_RELOC_|X86_64_RELOC_|IMAGE_REL_)\S+)\s+(.*)$/);
    if (rel) relocations.push({pc: parseInt(rel[1], 16), kind: rel[2], target: rel[3]});
  }
  assert.ok(instructions.length, 'no decoded instructions: ' + object);
  return {symbols, instructions, relocations};
}
function verify(data, arch, name) {
  const {symbols, instructions, relocations} = data;
  const symbol = s => { assert.ok(symbols.has(s), `missing symbol ${s}`); return symbols.get(s); };
  const call = i => /^(bl|blr|blx|call|callq)$/.test(i.op);
  const range = (begin, end) => {
    const lo = symbol(begin), hi = symbol(end);
    assert.ok(lo < hi, `${begin} must precede ${end}`);
    return [lo, hi];
  };
  const contains = (r, pc) => r[0] < pc && pc <= r[1];
  const result = {arch, name, calls: [], ranges: [], addresses: [], wrappers: []};
  if (name === 'CalleeSavedStub') {
    const bounds = range('unwindPCForC2RStubStart', 'unwindPCForC2RStubEnd');
    result.ranges.push(bounds);
    for (const entry of entries) {
      if (arch === 'x86_64_windows' && entry === 'MCC_ThrowStackOverflowError') {
        assert.ok(!symbols.has('CJ_' + entry), 'Windows overflow must retain its dedicated stub');
        continue;
      }
      const pc = symbol('CJ_' + entry);
      // Windows ThrowException was already the first wrapper, at Start itself.
      assert.ok((contains(bounds, pc) || (arch === 'x86_64_windows' && entry === 'MCC_ThrowException' && pc === bounds[0]))
        && pc < bounds[1], `wrapper outside C2R range: CJ_${entry}`);
      const next = Math.min(bounds[1], ...[...symbols].filter(([s, p]) => s.startsWith('CJ_') && p > pc).map(([, p]) => p));
      const targetCall = instructions.find(i => i.pc >= pc && i.pc < next && call(i) &&
        relocations.some(r => r.pc >= i.pc && r.pc < i.pc + i.size && r.target.replace(/^_/, '').split(/[-+@]/)[0] === entry));
      assert.ok(targetCall, `wrapper must call its real implementation: CJ_${entry}`);
      result.wrappers.push({entry: 'CJ_' + entry, pc, call: targetCall.pc});
    }
    for (const stem of ['FillInStackTrace', 'StringDedupCanonical']) {
      assert.equal(symbol(`CJ_MCC_${stem}Impl`), symbol(`CJ_MCC_${stem}`), 'Impl compatibility alias must use saving wrapper');
    }
    if (arch.startsWith('aarch64_')) {
      // Managed code calls the allocation slow path directly from its own frame,
      // so every allocation entry must leave the caller's stack untouched.
      const body = entry => {
        const pc = symbol(entry);
        const next = Math.min(bounds[1], ...[...symbols.values()].filter(p => p > pc));
        return instructions.filter(i => i.pc >= pc && i.pc < next)
          .map(i => call(i) ? i.op : `${i.op} ${i.operands}`.trim());
      };
      const array = body('CJ_MCC_NewArray');
      assert.ok(array.length > 1, 'no allocation wrapper instructions');
      assert.deepEqual(body('CJ_MCC_NewObject'), array, `${arch}: CJ_MCC_NewObject must use the common saving wrapper`);
    }
  } else {
    if (name === 'ExclusiveScope' && arch === 'x86_64_macos') {
      assert.equal(symbol('unwindPCForExclusiveStubStart'), symbol('unwindPCForExclusiveStubEnd'));
      assert.ok(!instructions.some(call), 'placeholder ExclusiveScope must not acquire a saving body');
      return {...result, placeholder: true};
    }
    const stem = anchors[name];
    const body = name === 'ThrowStackOverflowStub'
      ? range('windowsStackOverflowBodyStart', 'windowsStackOverflowBodyEnd')
      : range(`unwindPCFor${stem}Start`, `unwindPCFor${stem}End`);
    const ranges = [body];
    if (name === 'C2NStub') ranges.push(range('unwindPCForC2NFailureStart', 'unwindPCForC2NFailureEnd'));
    result.ranges = ranges;
    // A boundary must not classify a partially saved/restored GPR bank. C2N
    // argument/result FP reloads are deliberately not callee-save restores.
    if (name !== 'ExclusiveScope' && name !== 'ThrowStackOverflowStub') {
      const firstCall = instructions.find(call).pc;
      const savedRegister = arch.startsWith('aarch64') ? 'x19' : arch === 'arm_linux' ? 'r4' : '%r15';
      const save = instructions.find(i => i.pc < firstCall &&
        (arch.startsWith('x86_64') ? /^mov/.test(i.op) && i.operands.startsWith(savedRegister + ',') && /\(%(?:rbp|rsp)\)/.test(i.operands)
          : /^(stp|str)$/.test(i.op) && i.operands.startsWith(savedRegister + ',')));
      // ARM32 StackGrow only saves caller-clobbered registers: it leaves the
      // callee bank untouched, unlike the full-save 64-bit signal stubs.
      if (save) assert.ok(save.pc + save.size <= body[0], 'range starts before callee-save spill');
      const lastBodyCall = instructions.filter(i => call(i) && i.pc < body[1]).at(-1);
      const restore = instructions.find(i => i.pc >= lastBodyCall.pc + lastBodyCall.size &&
        (arch.startsWith('x86_64') ? /^mov/.test(i.op) && i.operands.split(/\s*#+/)[0].trim().endsWith(', ' + savedRegister)
          : /^(ldp|ldr)$/.test(i.op) && i.operands.startsWith(savedRegister + ',')));
      if (restore) assert.ok(body[1] <= restore.pc, 'range includes restored callee-saved register');
    }
    const extraEntry = name === 'ExclusiveScope' ? symbols.get('ExecuteExclusiveCangjieStub') : undefined;
    for (const i of instructions.filter(i => call(i) && (extraEntry === undefined || i.pc < extraEntry))) {
      const returnPC = i.pc + i.size;
      assert.ok(ranges.some(r => contains(r, returnPC)), `${arch}/${name}: call return 0x${returnPC.toString(16)} outside post-save ranges`);
      result.calls.push({pc: i.pc, returnPC, target: relocations.find(r => r.pc >= i.pc && r.pc < returnPC)?.target || i.operands});
    }
    assert.ok(result.calls.length, 'no calls checked');
    if (stem) {
      const anchor = symbol(`unwindPCFor${stem}`);
      assert.ok(contains(body, anchor), `legacy ${stem} anchor outside body`);
      // All ADRs in these AArch64 stubs publish the legacy anchor, including
      // hard-coded #4/#20/#32 forms: inspect the actual encoded target.
      for (const i of instructions.filter(i => i.op === 'adr' && (name !== 'ExclusiveScope' || i.pc === anchor))) {
        const m = i.operands.match(/,\s*0x([0-9a-f]+)/);
        assert.ok(m, 'undecoded ADR target: ' + i.operands);
        const relocation = relocations.find(r => r.pc === i.pc && r.kind === 'R_AARCH64_ADR_PREL_LO21');
        const dest = relocation ? symbol(relocation.target) : parseInt(m[1], 16);
        assert.equal(dest, anchor, `${arch}/${name}: ADR must land on the legacy anchor`);
        result.addresses.push({pc: i.pc, target: dest});
      }
      for (const i of instructions.filter(i => arch === 'arm_linux' && name !== 'ExclusiveScope' && /^(add|sub)$/.test(i.op) && /^r0, pc,/.test(i.operands))) {
        const immediate = Number(i.operands.match(/#(0x[0-9a-f]+|\d+)/)[1]);
        const relocation = relocations.find(r => r.pc === i.pc && r.kind === 'R_ARM_ALU_PC_G0');
        const dest = relocation ? symbol(relocation.target) : i.pc + 8 + (i.op === 'add' ? immediate : -immediate);
        assert.equal(dest, anchor, `${arch}/${name}: ARM ADR must land on the legacy anchor`);
        result.addresses.push({pc: i.pc, target: dest});
      }
      for (const i of instructions.filter(i => arch.startsWith('x86_64') && /^lea/.test(i.op) && i.operands.includes('(%rip)') && i.operands.includes('%rdi'))) {
        const relocation = relocations.find(r => r.pc >= i.pc && r.pc < i.pc + i.size);
        if (!relocation) {
          const m = i.operands.match(/#+\s*0x([0-9a-f]+)/);
          assert.ok(m, 'missing decoded RIP-relative destination');
          const dest = parseInt(m[1], 16);
          assert.equal(dest, anchor, `${arch}/${name}: LEA must land on the legacy anchor`);
          result.addresses.push({pc: i.pc, target: dest});
        }
      }
      if (arch.startsWith('x86_64') && name === 'C2NStub') {
        const localCall = instructions.find(i => call(i) && i.pc + i.size === anchor);
        assert.ok(localCall && localCall.operands.startsWith('0x' + anchor.toString(16)), 'C2N call/pop anchor must remain exact');
        result.addresses.push({pc: localCall.pc, target: anchor});
      }
      // x86 RIP-relative anchor references may remain relocations in ELF.
      for (const r of relocations.filter(r => arch.startsWith('x86_64') && r.target.includes(`unwindPCFor${stem}`))) {
        assert.ok(instructions.some(i => /^lea/.test(i.op) && r.pc >= i.pc && r.pc < i.pc + i.size), 'anchor relocation must belong to LEA');
        assert.ok(r.target.replace(/^_/, '').startsWith(`unwindPCFor${stem}`));
        result.addresses.push({pc: r.pc, target: r.target});
      }
    }
  }
  return result;
}

try {
  const versions = Object.fromEntries(Object.keys(tools).map(t => [t, run(t, ['--version'])]));
  fs.writeFileSync(path.join(out, 'versions.json'), JSON.stringify(versions, null, 2));
  for (const [arch, triple, flags = []] of targets) {
    const files = arch === 'x86_64_windows' ? ['CalleeSavedStub', 'ThrowStackOverflowStub']
      : [...names.filter(n => !(arch === 'arm_linux' && n === 'HandleReturnSafepointStub')), 'ExclusiveScope'];
    const variants = [['default', []]];
    if (arch.endsWith('_linux')) variants.push(['ohos', ['-D__OHOS__']]);
    if (arch === 'aarch64_linux') {
      variants.push(['backward', ['-DENABLE_BACKWARD_PTRAUTH_CFI']],
        ['forward', ['-DENABLE_FORWARD_PTRAUTH_CFI']],
        ['ptrauth-ohos', ['-DENABLE_BACKWARD_PTRAUTH_CFI', '-DENABLE_FORWARD_PTRAUTH_CFI', '-D__OHOS__']]);
    } else if (arch === 'arm_linux' || arch.startsWith('aarch64_')) {
      variants.push(['backward', ['-DENABLE_BACKWARD_PTRAUTH_CFI']]);
    }
    for (const [variant, defs] of variants) for (const name of files) {
      const source = path.join(root, 'src/arch', arch, name + '.S');
      const object = path.join(out, `${arch}-${variant}-${name}.o`);
      const compile = ['-target', triple, ...flags, ...defs, '-I' + path.join(root, 'src'), '-Werror', '-c'];
      run('clang', [...compile, source, '-o', object]);
      const data = inspect(object);
      const result = {...verify(data, arch, name), triple, variant};
      if (arch.startsWith('aarch64') && variant.includes('backward') &&
          ((arch === 'aarch64_linux' && ['CalleeSavedStub', 'C2NStub', 'HandleSafepointStub'].includes(name)) || name === 'HandleReturnSafepointStub')) {
        assert.ok(data.instructions.some(i => i.op === 'autiasp'), 'backward ptrauth must retain authentication');
      }
      if (option('--compare-base') && anchors[name] && name !== 'ExclusiveScope') {
        const baseline = run('git', ['show', `${option('--compare-base')}:runtime/src/arch/${arch}/${name}.S`]);
        const baseSource = object + '.baseline.S', baseObject = object + '.baseline.o';
        fs.writeFileSync(baseSource, baseline);
        run('clang', [...compile, baseSource, '-o', baseObject]);
        const baseData = inspect(baseObject);
        assert.deepEqual(data.instructions, baseData.instructions.map(i => {
          // Symbol labels alter objdump annotations, not encoded instructions.
          const actual = data.instructions.find(a => a.pc === i.pc);
          return {...i, operands: actual?.operands};
        }), `${arch}/${name}: labels must not change any instruction byte or offset`);
        for (const [s, pc] of baseData.symbols) {
          if (s.startsWith('unwindPC')) assert.equal(data.symbols.get(s), pc, 'legacy unwind symbol moved: ' + s);
        }
        result.baselineInstructions = data.instructions.length;
        fs.rmSync(baseSource); fs.rmSync(baseObject);
      }
      results.push(result);
      if (args.includes('--self-test') && variant === 'default') {
        // Mutate copies, never the production tree, then run exactly the same
        // object-level assertions. Failure must be the intended assertion.
        let mutation, expected;
        const original = fs.readFileSync(source, 'utf8');
        if (arch === 'arm_linux' && name === 'C2NStub') {
          mutation = original.replace('unwindPCForC2NStubEnd:\n', '')
            .replace('    blx  r9', 'unwindPCForC2NStubEnd:\n    blx  r9');
          expected = /call return .* outside post-save ranges/;
        } else if (arch === 'aarch64_macos' && name === 'StackGrowStub') {
          mutation = original.replace('adr  x0, #32', 'adr  x0, #28');
          expected = /ADR must land on the legacy anchor/;
        } else if (arch === 'aarch64_linux' && name === 'CalleeSavedStub') {
          mutation = original.replace('    CalleeSavedRegistersStub MCC_ThrowException CJ_MCC_ThrowException', '');
          expected = /missing symbol CJ_MCC_ThrowException/;
        }
        if (mutation) {
          const mutant = object + '.negative.S', mutantObject = object + '.negative.o';
          fs.writeFileSync(mutant, mutation);
          run('clang', [...compile, mutant, '-o', mutantObject]);
          const mutantData = inspect(mutantObject);
          assert.throws(() => verify(mutantData, arch, name), expected);
          negative.push({arch, name, assertion: String(expected)});
          fs.rmSync(mutant); fs.rmSync(mutantObject);
        }
      }
      console.log(`PASS ${arch}/${variant}/${name}: ${result.calls.length} calls, ${result.addresses.length} PC anchors, ${result.wrappers.length} wrappers`);
    }
  }
  fs.writeFileSync(path.join(out, 'results.json'), JSON.stringify({results, negative}, null, 2));
  console.log(`PASS ${results.length} objects across ${targets.length} targets; ${negative.length} deterministic negative controls`);
} finally {
  fs.writeFileSync(path.join(out, 'commands.json'), JSON.stringify(commands, null, 2));
  if (!keep) fs.rmSync(out, {recursive: true, force: true});
}
