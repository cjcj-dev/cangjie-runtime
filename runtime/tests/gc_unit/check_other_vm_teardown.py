# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.
# Run by gdb -batch -x against the real cj_gc_unit executable. All-stop
# breakpoints freeze the observation boundary; no runtime instrumentation.
import pathlib
import time

# Linux include/linux/sched.h: PF_EXITING is set in exit_signals() before
# exit_mm()/mm_release() clears CLONE_CHILD_CLEARTID and wakes pthread_join(),
# while exit_notify() marks procfs state Z/X later in do_exit().
PF_EXITING = 0x4


def settle_exiting_workers(pid, timeout=2.0, interval=0.005, tasks_root=None):
    """Wait boundedly for joined RuntimeWorker#* tasks already in kernel
    do_exit() (PF_EXITING, not ptrace-stopped) to reach procfs Z/X or vanish.

    Never waits on live workers (PF_EXITING clear) or ptrace-stopped tasks
    (state t/T), and never filters results out of runtime_workers(pid).
    """
    tasks = tasks_root if tasks_root is not None else (pathlib.Path("/proc") / str(pid) / "task")
    deadline = time.monotonic() + timeout
    logged = False
    while True:
        exiting = []
        for path in tasks.glob("*/stat"):
            try:
                record = path.read_text()
            except OSError:
                continue
            name = record[record.index("(") + 1:record.rindex(")")]
            if not name.startswith("RuntimeWorker#"):
                continue
            fields = record[record.rindex(")") + 2:].split()
            if len(fields) <= 6:
                continue
            state = fields[0]
            flags = int(fields[6])
            if state not in ("Z", "X", "t", "T") and (flags & PF_EXITING):
                exiting.append((path.parent.name, name, state, flags))
        if not exiting:
            return []
        if not logged:
            for tid, name, state, flags in sorted(exiting):
                print("TEARDOWN_SETTLE_EXITING tid=%s name=%s state=%s flags=%#x" %
                      (tid, name, state, flags), flush=True)
            logged = True
        if time.monotonic() >= deadline:
            return sorted(exiting)
        time.sleep(interval)


def runtime_workers(pid):
    tasks = pathlib.Path("/proc") / str(pid) / "task"
    workers = []
    for path in tasks.glob("*/stat"):
        try:
            record = path.read_text()
        except FileNotFoundError:
            continue
        name = record[record.index("(") + 1:record.rindex(")")]
        state = record[record.rindex(")") + 2:].split()[0]
        if name.startswith("RuntimeWorker#"):
            print("TEARDOWN_WORKER_STATE tid=%s name=%s state=%s" %
                  (path.parent.name, name, state), flush=True)
        if name.startswith("RuntimeWorker#") and state not in ("Z", "X"):
            workers.append(name)
    return sorted(workers)


def teardown_before_sentinel(completed):
    ordered = len(completed) == 1 and len(completed[0]) == 0
    print("ASSERT_TEARDOWN_BEFORE_SENTINEL samples=%d %s" %
          (len(completed), "PASS" if ordered else "FAIL"))
    return ordered


def main():
    import gdb

    live = []
    completed = []
    published = []
    exit_codes = []
    observation_errors = []

    class Observe(gdb.Breakpoint):
        def __init__(self, symbol, observations, completion=False):
            super().__init__(symbol, internal=True)
            self.observations = observations
            self.completion = completion

        def stop(self):
            try:
                pid = gdb.selected_inferior().pid
                if self.completion:
                    settle_exiting_workers(pid)
                workers = runtime_workers(pid)
                self.observations.append(workers)
                print("TEARDOWN_OBSERVE %s workers=%d names=%s" %
                      (self.location, len(workers), ",".join(workers)))
                if self.completion:
                    # All-stop observation must not execute getters in the inferior.
                    # Read the Linux/libstdc++ atomic storage through its debug type;
                    # missing fields remain observation errors, never zero counts.
                    pool = "MapleRuntime::ZCollectedHeap::_collected_heap->_runtime_workers._workers"
                    counts = tuple(int(gdb.parse_and_eval("%s.%s" % (pool, field)))
                                   for field in ("_created_workers._M_i", "_active_workers"))
                    published.append(counts)
                    print("TEARDOWN_POOL created=%d active=%d" % counts)
            except Exception as error:
                observation_errors.append(str(error))
            return False

    gdb.execute("set pagination off")
    gdb.execute("set confirm off")
    gdb.execute("set may-call-functions off")
    gdb.execute("set breakpoint pending on")
    Observe("MapleRuntime::Heap::StopGCWork()", live)
    Observe("MapleRuntime::GcUnit::CompleteTestRun(int)", completed, completion=True)
    gdb.events.exited.connect(lambda event: exit_codes.append(getattr(event, "exit_code", None)))
    gdb.execute("run")
    positive = len(live) == 1 and len(live[0]) > 0
    ordered = teardown_before_sentinel(completed)
    stopped = published == [(0, 0)]
    executed = exit_codes == [0] and not observation_errors
    print("ASSERT_TEARDOWN_LIVE samples=%d %s" % (len(live), "PASS" if positive else "FAIL"))
    print("ASSERT_TEARDOWN_POOL_STOPPED samples=%d %s" %
          (len(published), "PASS" if stopped else "FAIL"))
    print("ASSERT_TEARDOWN_EXECUTED exits=%s errors=%s %s" %
          (exit_codes, observation_errors, "PASS" if executed else "FAIL"))
    gdb.execute("quit %d" % (0 if positive and ordered and stopped and executed else 1))


if __name__ == "__main__":
    main()
