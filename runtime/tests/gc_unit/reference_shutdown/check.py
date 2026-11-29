"""Run a paired std.core/runtime test executable, including its process teardown."""
import collections
import os
import re
import subprocess
import sys
import time

binary, arm, observer = sys.argv[1:]
if arm not in ('empty', 'pending'):
    raise ValueError(arm)
p = subprocess.Popen([binary, arm], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                     env={**os.environ, "LD_PRELOAD": os.path.abspath(observer)})
try:
    stdout, stderr = p.communicate(timeout=10)
finally:
    end = time.clock_gettime_ns(time.CLOCK_MONOTONIC)
    if p.poll() is None:
        p.kill()
        p.wait()
print(stdout.decode(), stderr.decode(), end='', flush=True)
assert p.returncode == 0, p.returncode
seen = collections.Counter(map(int, re.findall(rb'^FINALIZED (-?\d+)$', stdout, re.M)))
want = range(-1, 64 if arm == 'pending' else 0)
assert seen == collections.Counter(want), (seen, want)
mark, = re.findall(rb'^MAIN_RETURN_NS (\d+)$', stderr, re.M)
worker, = re.findall(rb'^FINALIZER_RETURN_NS (\d+)$', stderr, re.M)
worker_ms = (int(worker) - int(mark)) / 1e6
elapsed = (end - int(mark)) / 1e6
assert 0 <= worker_ms <= elapsed, (worker_ms, elapsed)
print(f'{arm}: finalized={len(seen)} worker_ms={worker_ms:.3f} process_tail_ms={elapsed:.3f}', flush=True)
if arm == 'empty':
    assert worker_ms < 10, f'finalizer thread took {worker_ms:.3f} ms to exit'
    assert elapsed < 20, f'whole process took {elapsed:.3f} ms to exit'
