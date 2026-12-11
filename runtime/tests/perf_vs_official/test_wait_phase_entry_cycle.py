"""The log observer releases only a completed minor, never a phase or a major."""

from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from gclog_schema import parse_gclog
from test_phase_entry_guard import cycle, entry

WAITER = Path(__file__).resolve().parents[1] / "gc_unit/wait_phase_entry_cycle.py"


class PhaseEntryWaitTest(unittest.TestCase):
    def run_fixture(self, record, expect_ack):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture = root / "fixture"
            source = root / "fixture.py"
            # This is a producer fixture for the observer, not a GC model.
            source.write_text("import pathlib, sys, time\n" +
                               f"print({record!r}, flush=True)\n" +
                               ("receipt = pathlib.Path(sys.argv[1])\n"
                                "deadline = time.monotonic() + 2\n"
                                "while not receipt.exists() and time.monotonic() < deadline:\n"
                                "    time.sleep(0.01)\n"
                                "assert receipt.read_text() == 'seq=1\\n'\n"
                                if expect_ack else ""))
            # Keep the kernel shebang short; relocated SDK interpreter paths
            # can exceed its limit. exec preserves the waiter's child status.
            fixture.write_text("#!/bin/sh\nexec " + shlex.quote(sys.executable) + " " +
                               shlex.quote(str(source)) + ' "$@"\n')
            fixture.chmod(0o700)
            result = subprocess.run([sys.executable, str(WAITER), str(fixture), str(root / "run.log")],
                                    capture_output=True, text=True, timeout=5)
            log = (root / "run.log").read_text()
            self.assertEqual(result.returncode, 0 if expect_ack else 1, log + result.stderr)
            self.assertEqual("PHASE_ENTRY_CYCLE_ACK seq=1" in log, expect_ack, log)
            self.assertIn(record, log)
            self.assertFalse(list(root.glob("cycle-ack-*")))

    def test_completed_minor_releases_receipt(self):
        self.run_fixture(cycle(1), True)

    def test_major_does_not_release_minor(self):
        self.run_fixture(cycle(1, "major"), False)

    def test_phase_does_not_release_minor(self):
        self.run_fixture(entry(1), False)

    def test_mid_line_chunk_split_does_not_corrupt_following_gclog_record(self):
        young_end = (
            "[GCLOG] v=6 rec=generation seq=1 gc_tag=y name=Young_Generation event=end "
            "start_ns=100 dur_ns=200 used_at_collection_start=4194304 used_at_collection_end=2097152"
        )
        cycle_end = (
            "[GCLOG] v=6 rec=cycle seq=1 gc_tag=- name=Minor_Collection cause=young event=end "
            "start_ns=90 dur_ns=220 used_at_start=4194304 used_at_end=2097152"
        )
        split = cycle_end.index("used_at_start=") + len("used_at_st")
        first_chunk = (young_end + "\n" + cycle_end[:split]).encode("utf-8")
        second_chunk = (cycle_end[split:] + "\n").encode("utf-8")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture = root / "fixture"
            source = root / "fixture.py"
            log_path = root / "run.log"
            source.write_text(
                "import os, pathlib, sys, time\n"
                f"os.write(1, {first_chunk!r})\n"
                "receipt = pathlib.Path(sys.argv[1])\n"
                "deadline = time.monotonic() + 2\n"
                "while not receipt.exists() and time.monotonic() < deadline:\n"
                "    time.sleep(0.01)\n"
                "assert receipt.read_text() == 'seq=1\\n'\n"
                f"early_log = pathlib.Path({str(log_path)!r}).read_text()\n"
                "assert 'PHASE_ENTRY_CYCLE_ACK seq=1\\n' in early_log, early_log\n"
                f"os.write(1, {second_chunk!r})\n"
            )
            fixture.write_text(
                "#!/bin/sh\nexec " + shlex.quote(sys.executable) + " " +
                shlex.quote(str(source)) + ' "$@"\n'
            )
            fixture.chmod(0o700)
            result = subprocess.run(
                [sys.executable, str(WAITER), str(fixture), str(log_path)],
                capture_output=True, text=True, timeout=5,
            )
            log = log_path.read_text()
            self.assertEqual(result.returncode, 0, log + result.stderr)
            self.assertEqual(
                log.splitlines(),
                [young_end, "PHASE_ENTRY_CYCLE_ACK seq=1", cycle_end],
            )
            parsed = parse_gclog(log)
            self.assertEqual(len(parsed.generations), 1)
            self.assertEqual(len(parsed.cycles), 1)
            self.assertEqual(parsed.cycles[0].used_at_start, 4194304)
            self.assertEqual(parsed.cycles[0].used_at_end, 2097152)


if __name__ == "__main__":
    unittest.main()
