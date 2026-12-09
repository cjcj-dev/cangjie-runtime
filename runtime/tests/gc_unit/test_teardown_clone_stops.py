"""Replay Linux wait statuses against the teardown probe's ownership checks."""
import contextlib
import io
import json
import os
from pathlib import Path
import signal
import tempfile
import threading
import unittest
from unittest.mock import call, patch

import check_other_vm_teardown as observer
import check_teardown_exit as probe


def stop(sig, event=0):
    return (event << 16) | (sig << 8) | 0x7f


class CloneStops(unittest.TestCase):
    def setUp(self):
        self.pid = os.getpid()
        self.tracees = probe.Tracees(self.pid)
        # Use a live non-leader TID so the probe checks real procfs membership.
        done = threading.Event()
        thread = threading.Thread(target=done.wait)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(done.set)
        self.child = thread.native_id
        self.initial = (self.child, stop(signal.SIGSTOP))
        self.clone = (self.pid, stop(signal.SIGTRAP, 3))

    def test_child_stop_before_clone(self):
        words = {}

        def resumed(request, tid):
            self.assertEqual((request, tid), (probe.CONT, self.child))
            self.assertIn(tid, self.tracees.owned)
            self.assertEqual(words[tid], 0x5000)

        with patch.object(probe.os, 'waitpid', side_effect=[self.initial, self.clone]), \
                patch.object(probe, 'trace', side_effect=resumed) as trace:
            self.assertEqual(self.tracees.wait(collecting_clones=True), self.clone)
            self.assertEqual(self.tracees.early_clone_stops, {self.child})
            self.assertEqual(self.tracees.owned, {self.pid})
            trace.assert_not_called()
            self.tracees.confirm_clone(self.child, words, 0x5000)
            trace.assert_called_once_with(probe.CONT, self.child)
            self.tracees.require_paired()

    def test_parent_event_before_child_stop(self):
        with patch.object(probe, 'trace') as trace:
            self.tracees.confirm_clone(self.child, {}, 0x5000)
            with patch.object(probe.os, 'waitpid', return_value=self.initial):
                self.assertEqual(self.tracees.wait(collecting_clones=True), self.initial)
            trace.assert_not_called()  # The caller dispatches this stop normally.

    def reject_wait(self, who, status):
        with patch.object(probe.os, 'waitpid', side_effect=[(who, status)]), \
                self.assertRaisesRegex(RuntimeError, f'^unowned wait tid={who}$'):
            self.tracees.wait(collecting_clones=True)
        self.assertEqual(self.tracees.owned, {self.pid})

    def test_unrelated_process(self):
        self.reject_wait(os.getppid(), stop(signal.SIGSTOP))

    def test_unknown_status(self):
        for status in (stop(signal.SIGTRAP), stop(signal.SIGSTOP, 3), 0, signal.SIGKILL):
            with self.subTest(status=status):
                self.reject_wait(self.child, status)

    def test_duplicate_initial_stop(self):
        self.tracees.early_clone_stops.add(self.child)
        self.reject_wait(*self.initial)

    def test_unpaired_at_completion(self):
        self.tracees.early_clone_stops.add(self.child)
        with self.assertRaisesRegex(RuntimeError, 'unpaired early clone stops'):
            self.tracees.require_paired()
        with patch.object(probe.os, 'waitpid', return_value=(self.pid, 0)), \
                self.assertRaisesRegex(RuntimeError, 'unpaired early clone stops'):
            self.tracees.wait()

    def test_binding_failure_does_not_resume_child(self):
        self.tracees.early_clone_stops.add(self.child)
        with patch.object(probe, 'trace') as trace:
            with self.assertRaisesRegex(RuntimeError, 'duplicate clone clear word'):
                self.tracees.confirm_clone(self.child, {self.pid: 0x5000}, 0x5000)
            trace.assert_not_called()
        self.assertEqual(self.tracees.early_clone_stops, {self.child})
        self.assertEqual(self.tracees.owned, {self.pid})

    def test_cleanup_reaps_unpaired_child(self):
        self.tracees.early_clone_stops.add(self.child)
        events = [(self.child, stop(signal.SIGTRAP, 6)),
                  (self.child, signal.SIGKILL), (self.pid, signal.SIGKILL)]
        with patch.object(probe.os, 'kill') as kill, \
                patch.object(probe.os, 'waitpid', side_effect=events) as wait, \
                patch.object(probe, 'trace') as trace:
            self.tracees.kill_and_reap()
            kill.assert_called_once_with(self.pid, signal.SIGKILL)
            trace.assert_called_once_with(probe.CONT, self.child, data=signal.SIGKILL)
            self.assertEqual(wait.call_args_list,
                             [call(self.child, probe.WALL), call(self.child, probe.WALL), call(-1, probe.WALL)])
        self.assertEqual(self.tracees.reaped, {self.pid, self.child})
        self.assertEqual(self.tracees.owned, {self.pid})


class PeerExit(unittest.TestCase):
    def test_peer_still_running_after_exit_stop(self):
        parent, held, peer = 70, 71, 72
        tracees = probe.Tracees(parent)
        tracees.owned.update((held, peer))
        states = {held: 't', peer: 't'}

        def resume(request, tid):
            self.assertEqual(request, probe.CONT)
            states[tid] = 'R'

        def terminal(tid, options):
            self.assertEqual((tid, options, states[tid]), (peer, probe.WALL, 'R'))
            del states[tid]
            return tid, 0

        with patch.object(probe, 'trace', side_effect=resume), \
                patch.object(probe.os, 'waitpid', side_effect=terminal):
            tracees.finish_peer_exit(peer)
        self.assertEqual(states, {held: 't'})
        self.assertEqual(tracees.reaped, {peer})


class HeldWorkerJoin(unittest.TestCase):
    worker = 73

    def match(self, val, actual, addr=0x5000):
        return probe.match_held_worker_join(
            [addr, 265, val, 0, 0, 0xffffffff], {self.worker: addr},
            lambda _: probe.HELD_WORKER, lambda _: actual)

    def test_joinable_to_exiting_retries_before_matching(self):
        trace = io.StringIO()
        with contextlib.redirect_stdout(trace):
            self.assertIsNone(self.match(2, 1))
            self.assertEqual(self.match(1, 1), self.worker)
        kind, payload = trace.getvalue().split(' ', 1)
        self.assertEqual(kind, 'JOIN_EAGAIN_RETRY')
        self.assertEqual(json.loads(payload), dict(tid=self.worker, uaddr=0x5000, value=2, actual=1))

    def test_other_transitions_fail_closed(self):
        for val, actual in [(1, 2), (2, 0), (1, 0), (2, 3), (3, 1), (3, 3), (0, 0)]:
            with self.subTest(val=val, actual=actual), self.assertRaises(RuntimeError):
                self.match(val, actual)

    def test_unaligned_address_fails_even_on_retry(self):
        with self.assertRaises(RuntimeError):
            self.match(2, 1, addr=0x5001)


class SettleExitingWorkers(unittest.TestCase):
    @staticmethod
    def write_stat(root, tid, name, state, flags):
        task_dir = root / str(tid)
        task_dir.mkdir(parents=True, exist_ok=True)
        (task_dir / 'stat').write_text(
            f'{tid} ({name}) {state} 1 1 1 0 -1 {flags} 0 0 0 0 0 0 0 0 20 0 1 0 1\n'
        )

    def test_exiting_worker_settles_to_zombie(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.write_stat(root, 71220, 'RuntimeWorker#0', 'R', 0x400000 | observer.PF_EXITING)

            def transition(_interval):
                self.write_stat(root, 71220, 'RuntimeWorker#0', 'Z', 0x400000 | observer.PF_EXITING)

            trace = io.StringIO()
            with contextlib.redirect_stdout(trace), \
                    patch.object(observer.time, 'sleep', side_effect=transition) as sleep:
                remaining = observer.settle_exiting_workers(71200, timeout=1.0, interval=0.001, tasks_root=root)
            self.assertEqual(remaining, [])
            sleep.assert_called_once()
            self.assertIn('TEARDOWN_SETTLE_EXITING tid=71220 name=RuntimeWorker#0 state=R', trace.getvalue())

    def test_live_worker_without_pf_exiting_is_not_waited_on(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.write_stat(root, 71220, 'RuntimeWorker#0', 'R', 0x400000)
            with patch.object(observer.time, 'sleep') as sleep:
                remaining = observer.settle_exiting_workers(71200, timeout=1.0, interval=0.001, tasks_root=root)
            self.assertEqual(remaining, [])
            sleep.assert_not_called()

    def test_ptrace_stopped_worker_with_pf_exiting_is_not_waited_on(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.write_stat(root, 71220, 'RuntimeWorker#0', 't', 0x400000 | observer.PF_EXITING)
            with patch.object(observer.time, 'sleep') as sleep:
                remaining = observer.settle_exiting_workers(71200, timeout=1.0, interval=0.001, tasks_root=root)
            self.assertEqual(remaining, [])
            sleep.assert_not_called()

    def test_stuck_exiting_worker_respects_timeout_and_returns_remaining(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.write_stat(root, 71220, 'RuntimeWorker#0', 'R', 0x400000 | observer.PF_EXITING)
            ticks = iter([0.0, 0.5, 1.5])
            trace = io.StringIO()
            with contextlib.redirect_stdout(trace), \
                    patch.object(observer.time, 'monotonic', side_effect=ticks), \
                    patch.object(observer.time, 'sleep') as sleep:
                remaining = observer.settle_exiting_workers(71200, timeout=1.0, interval=0.001, tasks_root=root)
            self.assertEqual(len(remaining), 1)
            self.assertEqual(remaining[0][:3], ('71220', 'RuntimeWorker#0', 'R'))
            sleep.assert_called_once()


if __name__ == '__main__':
    unittest.main()
