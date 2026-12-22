#!/usr/bin/env bash
# Run the AArch64 N2C, exclusive-scope and I2N stubs under qemu-aarch64 (or natively)
# and check that they preserve the callee-saved registers. The Darwin stubs are
# assembled as ELF here: this covers their code, not Mach-O linking or unwinding.
#   run.sh [ARCH_ROOT]   ARCH_ROOT defaults to runtime/src/arch of this checkout.
# Needs clang, aarch64-linux-gnu-gcc and qemu-aarch64; override with CLANG, CROSS_CC, QEMU.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "${1:-$here/../../src/arch}" && pwd)"
clang="${CLANG:-clang}"
cc="${CROSS_CC:-aarch64-linux-gnu-gcc}"
qemu="${QEMU-qemu-aarch64}"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
pass=0
fail=0
check() {
  local platform=$1 rc=0 out
  shift
  out=$(timeout 20 $qemu "$work/$platform/harness" "$@" 2>&1) || rc=$?
  if [[ $rc == 0 ]]; then
    pass=$((pass + 1)); echo "PASS $platform $*"
  else
    fail=$((fail + 1)); echo "FAIL $platform $* rc=$rc"; [[ -z "$out" ]] || echo "$out"
  fi
}
for platform in linux macos ios; do
  dir="$work/$platform"
  mkdir "$dir"
  stubs=(N2CStub ExclusiveScope)
  flags=('-DPFX="_"')
  if [[ $platform == linux ]]; then stubs+=(I2NStub); flags=(-DHAVE_I2N); fi
  objects=()
  for stub in "${stubs[@]}"; do
    # Only the Mach-O section directive differs for the ELF assembler.
    sed -E 's/^[[:space:]]*\.section[[:space:]]+__TEXT,__text,regular.*/    .text/' \
      "$root/aarch64_$platform/$stub.S" > "$dir/$stub.S"
    "$clang" --target=aarch64-linux-gnu -c -I "$root/aarch64_$platform" -I "$root/.." "$dir/$stub.S" -o "$dir/$stub.o"
    objects+=("$dir/$stub.o")
  done
  # CJ_MCC_ExclusiveScope and InitCJLibrary callees are never reached.
  "$cc" -static -no-pie -O1 -Wall -Wextra -Werror "${flags[@]}" "$here/harness.c" "${objects[@]}" \
    -Wl,--unresolved-symbols=ignore-all -o "$dir/harness"
  for size in 0 0x10 0x20 0x40 0x60 0xc0 0x200; do check "$platform" apply "$size"; done
  for size in 0 0x10 0x20 0x40 0x60; do check "$platform" n2c "$size"; check "$platform" n2c-resumed "$size"; done
  check "$platform" exclusive 0
  if [[ $platform == linux ]]; then check linux i2n 0; check linux i2n 1; fi
done
echo "AARCH64_STUB_FRAMES pass=$pass fail=$fail root=$root"
[[ $fail == 0 ]]
