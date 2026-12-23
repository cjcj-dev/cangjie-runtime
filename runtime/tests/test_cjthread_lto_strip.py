#!/usr/bin/env python3
"""Check which CJThread installations strip libcangjie-thread.a.

LTO objects are LLVM bitcode, which llvm-strip rejects, so an LTO installation
must keep the archive as built. Machine-code release archives must be stripped.

1. Build and install the real src/CJThread project from a copy of the runtime,
   with and without -flto in the toolchain flags, using a recording strip that
   runs the real llvm-strip.
2. Configure the OHOS toolchains against a stand-in SDK made of host LLVM tools
   and inspect the generated installation rules.

Requires a Linux host with clang, llvm-ar, llvm-ranlib and llvm-strip in PATH.
Each invocation needs a fresh --work outside --source (the runtime directory).
"""
import argparse
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess

ARCHIVE = 'libcangjie-thread.a'
BITCODE = b'BC\xc0\xde'
ELF = b'\x7fELF'


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--source', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--work', required=True, type=Path)
    args = parser.parse_args()
    source, work = args.source.resolve(), args.work.resolve()
    if work == source or source in work.parents:
        parser.error('--work must be outside the source directory')
    tools = {name: shutil.which(name)
             for name in ('clang', 'clang++', 'llvm-ar', 'llvm-ranlib', 'llvm-strip')}
    missing = [name for name, path in tools.items() if not path]
    if missing:
        parser.error('missing host tools: ' + ', '.join(missing))
    work.mkdir(parents=True, exist_ok=False)
    results = []

    def check(name, ok):
        results.append(bool(ok))
        print(f'CJTHREAD_ASSERT name={name} result={"PASS" if ok else "FAIL"}', flush=True)

    def run(command, log, **kwargs):
        with log.open('w') as output:
            return subprocess.run([str(word) for word in command], stdout=output,
                                  stderr=subprocess.STDOUT, **kwargs).returncode

    def configure(tree, case, target, build_type, *options, env=None):
        case.mkdir()
        return run(['cmake', '-S', tree / 'src/CJThread', '-B', case / 'build',
                    '-G', 'Unix Makefiles', '-DTARGET=' + target, '-DTARGET_ARCH=' + target,
                    '-DCMAKE_BUILD_TYPE=' + build_type, '-DLIBTYPE=STATIC',
                    '-DRUNTIME_OUTPUT_ROOT=' + str(case / 'output'),
                    '-DCMAKE_INSTALL_PREFIX=' + str(case / 'install'), *options],
                   case / 'configure.log', env=env)

    def strip_rule(case):
        rules = (case / 'build/src/cmake_install.cmake')
        return rules.is_file() and '--strip-unneeded' in rules.read_text()

    def copy_runtime(name):
        tree = work / name
        for part in ('src', 'include', 'build'):
            shutil.copytree(source / part, tree / part, symlinks=True,
                            ignore=shutil.ignore_patterns('cjthread_build', '__pycache__'))
        return tree

    # Toolchain files assign CMAKE_<LANG>_FLAGS, so -DCMAKE_C_FLAGS cannot add -flto.
    native = 'linux_' + platform.machine() + '_cangjie'
    plain, lto = copy_runtime('source'), copy_runtime('source-lto')
    with (lto / 'build/cmake/toolchain' / (native + '.cmake')).open('a') as toolchain:
        toolchain.write('\nset(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -flto")\n'
                        'set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -flto")\n')

    for name, tree, stripped in (('release', plain, True), ('release-lto', lto, False)):
        case, calls = work / name, work / (name + '-strip.log')
        strip = work / (name + '-llvm-strip')
        strip.write_text('#!/bin/sh\necho "$*" >> ' + shlex.quote(str(calls)) +
                         '\nexec ' + shlex.quote(tools['llvm-strip']) + ' "$@"\n')
        strip.chmod(0o755)
        rc = configure(tree, case, native, 'Release', '-DCMAKE_STRIP=' + str(strip),
                       '-DCMAKE_AR=' + tools['llvm-ar'], '-DCMAKE_RANLIB=' + tools['llvm-ranlib'])
        check(name + '.configure', rc == 0)
        rc = run(['cmake', '--build', case / 'build', '--parallel', os.cpu_count() or 1],
                 case / 'build.log')
        check(name + '.build', rc == 0)
        rc = run(['cmake', '--install', case / 'build'], case / 'install.log')
        check(name + '.install', rc == 0)
        built = next((p for p in case.rglob(ARCHIVE) if case / 'install' not in p.parents), None)
        installed = case / 'install/lib' / native / ARCHIVE
        before = built.read_bytes() if built else b''
        after = installed.read_bytes() if installed.is_file() else b''
        calls = calls.read_text().splitlines() if calls.is_file() else []
        if stripped:
            check(name + '.machine_code_archive', ELF in before and BITCODE not in before)
            check(name + '.strip_ran', calls == [f'--strip-unneeded {installed}'])
            check(name + '.archive_stripped', 0 < len(after) < len(before))
        else:
            check(name + '.bitcode_archive', BITCODE in before)
            check(name + '.strip_skipped', not calls)
            check(name + '.archive_unchanged', after and after == before)

    for build_type, stripped in (('MinSizeRel', True), ('Debug', False)):
        case = work / build_type.lower()
        check(build_type.lower() + '.configure', configure(plain, case, native, build_type) == 0)
        check(build_type.lower() + '.strip_rule', strip_rule(case) == stripped)

    sdk = work / 'ohos-sdk'
    (sdk / 'llvm/bin').mkdir(parents=True)
    (sdk / 'sysroot').mkdir()
    for name, path in tools.items():
        # Host packages may omit the CFI ignorelist; the OHOS flags enable CFI.
        extra = ' -fno-sanitize-ignorelist' if name.startswith('clang') else ''
        tool = sdk / 'llvm/bin' / name
        tool.write_text('#!/bin/sh\nexec ' + shlex.quote(path) + ' "$@"' + extra + '\n')
        tool.chmod(0o755)
    for arch in ('aarch64', 'x86_64'):
        case = work / ('ohos-' + arch)
        rc = configure(plain, case, f'ohos_{arch}_cangjie', 'Release',
                       env=dict(os.environ, OHOS_PUBLIC_SDK=str(sdk)))
        check(f'ohos_{arch}.configure', rc == 0)
        flags = list((case / 'build/src').rglob('flags.make'))
        check(f'ohos_{arch}.lto_flags', any('-flto' in p.read_text() for p in flags))
        check(f'ohos_{arch}.no_strip_rule', rc == 0 and not strip_rule(case))
    return 0 if all(results) else 1


if __name__ == '__main__':
    raise SystemExit(main())
