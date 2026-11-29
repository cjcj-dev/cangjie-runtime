# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.
import contextlib
from pathlib import Path
import socket
import subprocess
import sys
import tempfile


@contextlib.contextmanager
def writer(exe, arm, cwd, destination=None):
    parent, child = socket.socketpair()
    with parent, child:
        parent.settimeout(30)
        args = [exe, arm, str(child.fileno())]
        if destination is not None:
            args.append(str(destination))
        proc = subprocess.Popen(args, cwd=cwd, pass_fds=(child.fileno(),))
        child.close()
        try:
            with parent.makefile("rb") as events:
                line = events.readline()
            if not line.endswith(b"\n"):
                raise RuntimeError(f"{arm} did not reach its stream barrier")
            yield proc, parent, cwd / line.decode().strip()
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait()


def main(exe):
    checks = {}
    with tempfile.TemporaryDirectory() as root:
        cwd = Path(root)
        public = cwd / "item_data.dat"
        public.write_bytes(b"previous")
        with writer(exe, "A", cwd) as (a, release_a, path):
            expected = path.read_bytes()
            with writer(exe, "B", cwd) as (b, release_b, partial):
                assert expected.startswith(b"CANGJIE PROFILE 1.0.2\0") and partial.stat().st_size == 0
                checks["previous profile while both pending"] = public.read_bytes() == b"previous"
                release_a.sendall(b"x")
                assert a.wait(timeout=30) == 0
                published = public.read_bytes()
                checks["writer publishes its own complete profile"] = published == expected
                release_b.sendall(b"x")
                assert b.wait(timeout=30) == 0
                checks["failed writer preserves published bytes"] = public.read_bytes() == published
                checks["temporary entries retired"] = list(cwd.glob("item_data.dat.cache*")) == []
    # Repeat the successful publish and the failed write in fresh directories.
    # Inspect both by absolute path after the writer's main thread has chdir'd.
    for arm in ("A", "B"):
        with tempfile.TemporaryDirectory() as root:
            origin = Path(root)
            other = origin / "other"
            other.mkdir()
            public = origin / "item_data.dat"
            public.write_bytes(b"previous")
            (other / public.name).write_bytes(b"other profile")
            with writer(exe, arm, origin, other) as (proc, release, path):
                assert path.parent == origin
                pending = path.read_bytes()
                if arm == "A":
                    assert pending.startswith(b"CANGJIE PROFILE 1.0.2\0")
                else:
                    assert pending == b""
                assert public.read_bytes() == b"previous"
                release.sendall(b"x")
                assert proc.wait(timeout=30) == 0
            expected = pending if arm == "A" else b"previous"
            complete = public.read_bytes() == expected
            retired = not list(origin.glob("item_data.dat.cache*"))
            other_public = other / public.name
            untouched = list(other.iterdir()) == [other_public] and other_public.read_bytes() == b"other profile"
            print(f"chdir {arm}: expected_profile={complete} cache_retired={retired} other_unchanged={untouched}")
            action = "publish" if arm == "A" else "write failure"
            checks[f"chdir {action} in original directory"] = complete and retired and untouched
    for name, ok in checks.items():
        print(f"ASSERT {name} {'PASS' if ok else 'FAIL'}")
    return int(not all(checks.values()))


if __name__ == "__main__":
    sys.exit(main(str(Path(sys.argv[1]).resolve())))
