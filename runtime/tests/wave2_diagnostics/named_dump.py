# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.
import contextlib
import errno
import os
from pathlib import Path
import pwd
import shutil
import socket
import subprocess
import sys
import tempfile


class DumpOpenDenied(Exception):
    pass


@contextlib.contextmanager
def writer(exe, arm, cwd, destination=None, *, credentials=None, lib=None):
    parent, child = socket.socketpair()
    with parent, child:
        parent.settimeout(30)
        args = [exe, arm, str(child.fileno())]
        if destination is not None:
            args.append(str(destination))
        opts = {}
        if credentials is not None:
            # The runtime reports an open error before reaching the rename barrier.
            # Read that diagnostic on the event socket too; a timeout is never a denial.
            opts.update(credentials, stdout=child, stderr=child,
                        env={**os.environ, "LC_ALL": "C", "LD_LIBRARY_PATH": str(lib)})
        proc = subprocess.Popen(args, cwd=cwd, pass_fds=(child.fileno(),), **opts)
        child.close()
        try:
            with parent.makefile("rb") as events:
                line = events.readline()
                if credentials is not None:
                    while line and not line.rstrip().rsplit(b"/", 1)[-1].startswith(b"item_data.dat.cache."):
                        if b"Failed to open heap dump file, stop dumping heap info, Permission denied" in line:
                            print(line.decode().rstrip(), flush=True)
                            raise DumpOpenDenied
                        print(line.decode(errors="replace").rstrip())
                        line = events.readline()
            if not line.endswith(b"\n"):
                raise RuntimeError(f"{arm} did not reach its stream barrier")
            yield proc, parent, cwd / line.decode().strip()
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait()
            if credentials is not None:
                print(f"permission writer pid={proc.pid} rc={proc.returncode}")


def permission_checks(exe, lib):
    credentials = {}
    uid = os.geteuid()
    if uid == 0:
        account = pwd.getpwnam("nobody")
        uid = account.pw_uid
        credentials = dict(user=uid, group=account.pw_gid, extra_groups=[])
    assert uid != 0
    checks = {}
    # The original ELF and its two SOs may be below /root. Stage the same bytes
    # in a traversable directory; only the dump directory belongs to the writer.
    with tempfile.TemporaryDirectory(dir="/tmp") as root:
        stage = Path(root)
        for src in (Path(exe), lib / "libcangjie-runtime.so", lib / "libboundscheck.so"):
            shutil.copyfile(src, stage / src.name)
            (stage / src.name).chmod(0o555)
        stage.chmod(0o711)
        for mode in (0o300, 0o500):
            origin = stage / f"{mode:04o}"
            origin.mkdir()
            public = origin / "item_data.dat"
            public.write_bytes(b"previous")
            other = origin / "other"
            other.mkdir(mode=0o755)
            other.chmod(0o755)
            (other / public.name).write_bytes(b"other profile")
            if credentials:
                os.chown(origin, uid, credentials["group"])
            origin.chmod(mode)
            try:
                with writer(stage / Path(exe).name, "A", origin, other,
                            credentials=credentials, lib=stage) as (proc, release, cache):
                    assert cache.parent == origin and cache.stat().st_uid == uid
                    pending = cache.read_bytes()
                    assert pending.startswith(b"CANGJIE PROFILE 1.0.2\0")
                    assert public.read_bytes() == b"previous"
                    release.sendall(b"x")
                    assert proc.wait(timeout=30) == 0
                if mode == 0o300:
                    # A failed second write must retire its own cache in the original
                    # directory after chdir and leave the first published profile intact.
                    with writer(stage / Path(exe).name, "B", origin, other,
                                credentials=credentials, lib=stage) as (proc, release, cache):
                        assert cache.parent == origin and cache.read_bytes() == b""
                        release.sendall(b"x")
                        assert proc.wait(timeout=30) == 0
                denied = False
            except DumpOpenDenied:
                denied = True
            finally:
                # Only enumerate after the worker has exited; glob on an unreadable
                # directory can return an empty list even when a cache remains.
                origin.chmod(0o700)
            entries = sorted(p.name for p in origin.iterdir())
            clean = entries == ["item_data.dat", "other"]
            other_public = other / public.name
            unchanged = list(other.iterdir()) == [other_public] and other_public.read_bytes() == b"other profile"
            expected = b"previous" if denied else pending
            complete = public.read_bytes() == expected
            outcome = f"EACCES({errno.EACCES})" if denied else "published after chdir"
            print(f"uid={uid} mode={mode:04o}: {outcome}; expected_profile={complete} entries={entries}")
            action = "publishes after chdir" if mode == 0o300 else "rejects write"
            checks[f"non-root {mode:04o} {action}"] = (
                denied == (mode == 0o500) and complete and clean and unchanged
            )
    return checks


def main(exe, lib):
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
    checks.update(permission_checks(exe, lib))
    for name, ok in checks.items():
        print(f"ASSERT {name} {'PASS' if ok else 'FAIL'}")
    return int(not all(checks.values()))


if __name__ == "__main__":
    sys.exit(main(str(Path(sys.argv[1]).resolve()), Path(sys.argv[2]).resolve()))
