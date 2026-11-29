"""Run both interleavings with the same managed ELF and runtime."""
import subprocess
import sys

binary, arm = sys.argv[1:]
assert arm in ("normal", "shutdown")
p = subprocess.run([binary, arm], capture_output=True, text=True, timeout=15)
print(p.stdout, p.stderr, sep="", end="", flush=True)
assert p.returncode == 0, p.returncode
assert p.stderr.splitlines().count("OLD_BEFORE_PUBLICATION") == 1
assert p.stderr.splitlines().count("MAJOR_STOP_BEFORE_PUBLICATION") == int(arm == "shutdown")
assert p.stdout.splitlines().count("FINALIZED LATE") == 1, "late reference was not finalized exactly once"
