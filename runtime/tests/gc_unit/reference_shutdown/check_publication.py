"""Run the publication interleavings with the same managed ELF and runtime."""
import subprocess
import sys

binary, arm = sys.argv[1:]
assert arm in ("normal", "shutdown", "queued-shutdown")
try:
    p = subprocess.run([binary, arm], capture_output=True, text=True, timeout=10)
except subprocess.TimeoutExpired as e:
    # Keep the reached barriers in the order-cut evidence.
    sys.stdout.buffer.write((e.stdout or b"") + (e.stderr or b""))
    sys.stdout.flush()
    raise SystemExit(124)
print(p.stdout, p.stderr, sep="", end="", flush=True)
assert p.returncode == 0, p.returncode
assert p.stderr.splitlines().count("OLD_BEFORE_PUBLICATION") == 1
assert p.stderr.splitlines().count("MAJOR_STOP_BEFORE_PUBLICATION") == int(arm != "normal")
assert p.stdout.splitlines().count("FINALIZED LATE") == 1, "late reference was not finalized exactly once"

if arm == "queued-shutdown":
    assert p.stderr.splitlines().count("SYNC_MAJOR_QUEUED") == 1
    assert p.stderr.index("SYNC_MAJOR_QUEUED") < p.stderr.index("OLD_BEFORE_PUBLICATION")
    assert p.stdout.splitlines().count("SYNC MAJOR RETURNED") == 1
    assert p.stdout.splitlines().count("DRAIN GC ENTER") == 1
