"""Construct real held-exit and joined/unreaped worker states on native Linux."""
import argparse
from collections import Counter
import ctypes
import hashlib
import json
import os
from pathlib import Path
import platform
import signal
import re
import threading
import struct
import subprocess
import sys
from check_other_vm_teardown import runtime_workers, teardown_before_sentinel

TRACEME, PEEKTEXT, POKETEXT, CONT, SYSCALL = 0, 1, 4, 7, 24
SETOPTIONS, GETEVENTMSG, GETSIGINFO = 0x4200, 0x4201, 0x4202
GETREGSET, SETREGSET, GET_SYSCALL_INFO = 0x4204, 0x4205, 0x420e
WALL = 0x40000000
libc = ctypes.CDLL(None, use_errno=True)
libc.ptrace.restype = ctypes.c_long
libc.ptrace.argtypes = [ctypes.c_uint, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p]


def emit(kind, **values):
    print(kind + ' ' + json.dumps(values, sort_keys=True), flush=True)


class TraceError(OSError):
    pass


def trace(request, tid, address=0, data=0):
    ctypes.set_errno(0)
    result = libc.ptrace(request, tid, ctypes.c_void_p(address), ctypes.c_void_p(data))
    error = ctypes.get_errno()
    if result == -1 and error:
        emit('PTRACE_ERROR', request=request, tid=tid, errno=error)
        raise TraceError(error, f'request={request:#x} tid={tid}')
    return result


class X64Registers(ctypes.Structure):
    _fields_ = [(name, ctypes.c_uint64) for name in
                'r15 r14 r13 r12 rbp rbx r11 r10 r9 r8 rax rcx rdx rsi rdi orig_rax rip cs eflags rsp ss fs_base gs_base ds es fs gs'.split()]


class A64Registers(ctypes.Structure):
    _fields_ = [('regs', ctypes.c_uint64 * 31), ('sp', ctypes.c_uint64),
                ('pc', ctypes.c_uint64), ('pstate', ctypes.c_uint64)]


class Iovec(ctypes.Structure):
    _fields_ = [('base', ctypes.c_void_p), ('length', ctypes.c_size_t)]


class ABI:
    def __init__(self, machine):
        self.arm = machine == 'aarch64'
        self.register_type = A64Registers if self.arm else X64Registers
        self.audit_arch = 0xc00000b7 if self.arm else 0xc000003e
        self.futex = 98 if self.arm else 202
        self.clone = 220 if self.arm else 56
        self.clone3 = 435
        self.pc_name = 'pc' if self.arm else 'rip'
        self.elf_machine = 183 if self.arm else 62

    def regset(self, tid, values=None):
        writing = values is not None
        values = values if writing else self.register_type()
        iov = Iovec(ctypes.addressof(values), ctypes.sizeof(values))
        trace(SETREGSET if writing else GETREGSET, tid, 1, ctypes.addressof(iov))
        raw = bytes(values)
        emit('REGSET', tid=tid, writing=writing, length=iov.length, expected=ctypes.sizeof(values), raw=raw.hex())
        if iov.length != ctypes.sizeof(values):
            raise RuntimeError('incomplete NT_PRSTATUS regset')
        return values

    def entry(self, tid):
        # UAPI header is 24 bytes; entry is nr + six u64 arguments (80 total).
        buf = ctypes.create_string_buffer(88)
        length = trace(GET_SYSCALL_INFO, tid, ctypes.sizeof(buf), ctypes.addressof(buf))
        raw = buf.raw
        op, arch = raw[0], struct.unpack_from('<I', raw, 4)[0]
        if length < 24 or length > len(raw) or arch != self.audit_arch:
            raise RuntimeError(f'unsupported syscall-info length={length} arch={arch:#x}')
        if op == 2:
            if length < 33:
                raise RuntimeError('short syscall exit info')
            return None
        if op != 1 or length < 80:
            raise RuntimeError(f'unsupported syscall-info op={op} length={length}')
        nr, *args = struct.unpack_from('<7Q', raw, 24)
        if nr == self.futex:
            emit('SYSCALL_ENTRY', tid=tid, length=length, arch=arch, nr=nr, args=args, raw=raw[:length].hex())
        return nr, args

    def try_syscall(self, tid):
        try:
            return self.entry(tid)
        except RuntimeError:
            return None


# glibc nptl/descr.h joinstate: EXITED=0, EXITING=1, JOINABLE=2, DETACHED=3.
# pthread_clockjoin_ex waits on the CLONE_CHILD_CLEARTID word while it is 2 then 1.
# Older glibc waits on the tid word with the kernel tid. Same futex shape either way.
CLONE_CHILD_CLEARTID = 0x00200000
HELD_WORKER = 'RuntimeWorker#0'
JOIN_STATE_VALUES = (1, 2)
NO_CLEAR = object()


def join_shaped(params):
    # glibc shared WAIT_BITSET, optional CLOCK_REALTIME; no timeout; MATCH_ANY.
    # FUTEX_PRIVATE_FLAG waits are a different operation and never qualify.
    return (len(params) == 6 and params[1] in (9, 9 | 256)
            and list(params[3:6]) == [0, 0, 0xffffffff])


def decode_clear_uaddr(arm, nr, args, read_blob):
    """Return the clone3/clone child_tid pointer when CLONE_CHILD_CLEARTID is set."""
    if nr == 435:
        if len(args) < 2:
            raise RuntimeError('short clone3 arguments')
        uargs, size = args[0], args[1]
        if size < 32 or size > 256 or not uargs:
            raise RuntimeError(f'malformed clone3 size={size} uargs={uargs:#x}')
        blob = read_blob(uargs, 32)
        if len(blob) != 32:
            raise RuntimeError('short clone3 args')
        flags, _pidfd, child_tid, _parent_tid = struct.unpack_from('<4Q', blob)
    else:
        clone_nr = 220 if arm else 56
        if nr != clone_nr:
            raise RuntimeError(f'not a clone syscall {nr}')
        if len(args) < 5:
            raise RuntimeError('short clone arguments')
        flags = args[0]
        # x86_64: flags, stack, parent_tid, child_tid, tls.
        # aarch64: flags, stack, parent_tid, tls, child_tid.
        child_tid = args[4] if arm else args[3]
    if (flags & CLONE_CHILD_CLEARTID) == 0:
        return NO_CLEAR
    if not child_tid or child_tid % 4:
        raise RuntimeError(f'clone clear word invalid {child_tid:#x}')
    return child_tid


def note_clone_entry(pending, tid, arm, nr, args, read_blob):
    if tid in pending:
        raise RuntimeError('clone entry without event')
    pending[tid] = decode_clear_uaddr(arm, nr, args, read_blob)
    return pending[tid]


def bind_clear_word(clear_by_tid, child, clear):
    if clear is NO_CLEAR:
        return None
    if child in clear_by_tid or clear in clear_by_tid.values():
        raise RuntimeError('duplicate clone clear word')
    clear_by_tid[child] = clear
    return clear


def wait_event(tid):
    who, status = os.waitpid(tid, WALL)
    emit('WAIT_EVENT', tid=who, status=status, event=status >> 16)
    return who, status


class Tracees:
    def __init__(self, pid):
        self.pid = pid
        self.owned = {pid}
        self.early_clone_stops = set()
        self.reaped = set()

    def wait(self, tid=-1, *, collecting_clones=False):
        while True:
            who, status = wait_event(tid)
            if who in self.owned:
                if os.WIFEXITED(status) or os.WIFSIGNALED(status):
                    self.reaped.add(who)
                    if who == self.pid:
                        self.require_paired()
                return who, status
            # TRACECLONE's initial child stop can precede the parent's event.
            # Consume the stop, but do not dispatch or restart an unbound child.
            if (collecting_clones and os.WIFSTOPPED(status)
                    and os.WSTOPSIG(status) == signal.SIGSTOP and status >> 16 == 0
                    and who not in self.early_clone_stops
                    and os.path.isdir(f'/proc/{self.pid}/task/{who}')):
                self.early_clone_stops.add(who)
                continue
            raise RuntimeError(f'unowned wait tid={who}')

    def confirm_clone(self, child, clear_by_tid, clear):
        if child in self.owned:
            raise RuntimeError('duplicate clone identity')
        bound = bind_clear_word(clear_by_tid, child, clear)
        self.owned.add(child)
        if child in self.early_clone_stops:
            self.early_clone_stops.remove(child)
            trace(CONT, child)
        return bound

    def require_paired(self):
        if self.early_clone_stops:
            raise RuntimeError(f'unpaired early clone stops: {sorted(self.early_clone_stops)}')

    def finish_peer_exit(self, tid):
        # PTRACE_EVENT_EXIT is a stop *before* exit. Even pthread_join can
        # return while procfs still reports R. Consume this worker's terminal
        # status now; only the held worker belongs in the classifier sample.
        trace(CONT, tid)
        _, status = self.wait(tid)
        if not os.WIFEXITED(status) or os.WEXITSTATUS(status) != 0:
            raise RuntimeError(f'worker exit did not complete normally tid={tid} status={status:#x}')

    def kill_and_reap(self):
        # SIGKILL targets the fork's thread group, including unpaired children.
        if self.pid not in self.reaped:
            try:
                os.kill(self.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        remaining = (self.owned | self.early_clone_stops) - self.reaped
        while remaining:
            # Finish parked children even if an unrelated wait is also pending.
            target = next(iter(remaining & self.early_clone_stops), -1)
            try:
                tid, status = wait_event(target)
            except ChildProcessError:
                if target == -1:
                    break
                # Its terminal status may itself have been the rejected wait.
                remaining.remove(target)
                continue
            if tid not in remaining:
                raise RuntimeError(f'unowned wait tid={tid}')
            if os.WIFSTOPPED(status):
                trace(CONT, tid, data=signal.SIGKILL)
            elif os.WIFEXITED(status) or os.WIFSIGNALED(status):
                remaining.remove(tid)
                self.reaped.add(tid)


def match_held_worker_join(params, clear_by_tid, comm_of, word_at):
    """Return the held worker tid, None if this futex is not that join, or raise.

    The address has to be that worker's captured clear word. val may be the
    kernel tid (tid-word glibc) or 1/2 (joinstate). Any other futex continues.
    An unknown value on the real clear word fails closed.
    """
    if not join_shaped(params):
        return None
    uaddr, val = params[0], params[2]
    owners = [tid for tid, addr in clear_by_tid.items() if addr == uaddr]
    if len(owners) > 1:
        raise RuntimeError('ambiguous clone clear word')
    # IDENTITY_GUARD: only the captured CLONE_CHILD_CLEARTID word can be the held worker.
    if len(owners) != 1:
        return None
    worker = owners[0]
    if comm_of(worker) != HELD_WORKER:
        return None
    if uaddr % 4:
        raise RuntimeError(f'unaligned join futex {uaddr:#x}')
    actual = word_at(uaddr)
    if val == 2 and actual == 1:
        # The worker started exiting after glibc loaded JOINABLE. Let the
        # kernel reject this wait with EAGAIN; inspect glibc's next entry.
        emit('JOIN_EAGAIN_RETRY', tid=worker, uaddr=uaddr, value=val, actual=actual)
        return None
    if actual != val:
        raise RuntimeError(f'join futex value mismatch: expected={val} actual={actual}')
    if val != worker and val not in JOIN_STATE_VALUES:
        raise RuntimeError(f'unknown clear-word join value {val}')
    return worker


def peek_bytes(tid, address, size):
    if address <= 0 or size <= 0 or size > 256:
        raise RuntimeError(f'bad peek {address:#x} size={size}')
    start = address & ~7
    end = (address + size + 7) & ~7
    out = bytearray()
    for word in range(start, end, 8):
        value = trace(PEEKTEXT, tid, word) & ((1 << 64) - 1)
        out += struct.pack('<Q', value)
    return bytes(out[address - start:address - start + size])


def futex_word(tid, uaddr):
    memory = trace(PEEKTEXT, tid, uaddr & ~7) & ((1 << 64) - 1)
    return (memory >> ((uaddr & 7) * 8)) & 0xffffffff


def task_comm(pid, tid):
    target = Path(f'/proc/{pid}/task/{tid}/comm')
    if not target.exists():
        return None
    return target.read_text().strip()


def completion_address(elf, pid, abi):
    data = Path(elf).read_bytes()
    if data[:6] != b'\x7fELF\x02\x01':
        raise RuntimeError('expected little-endian ELF64')
    kind, machine = struct.unpack_from('<HH', data, 16)
    if kind not in (2, 3) or machine != abi.elf_machine:
        raise RuntimeError('ELF type/architecture mismatch')
    phoff = struct.unpack_from('<Q', data, 32)[0]
    phsize, phnum = struct.unpack_from('<HH', data, 54)
    if phsize != 56 or phoff + phnum * phsize > len(data):
        raise RuntimeError('invalid ELF program headers')
    loads = [struct.unpack_from('<II6Q', data, phoff + i * phsize)
             for i in range(phnum) if struct.unpack_from('<I', data, phoff + i * phsize)[0] == 1]
    symbols = [line.split() for line in subprocess.check_output(
        ['nm', '--defined-only', '-C', elf], text=True).splitlines()
        if line.split(maxsplit=2)[-1] == 'MapleRuntime::GcUnit::CompleteTestRun(int)']
    if len(symbols) != 1:
        raise RuntimeError(f'completion symbol count={len(symbols)}')
    value = int(symbols[0][0], 16)
    page = os.sysconf('SC_PAGE_SIZE')
    maps = Path(f'/proc/{pid}/maps').read_text()
    emit('PRODUCT_MAPS', pid=pid, maps=maps)
    biases = set()
    elf_stat = Path(elf).stat()
    for line in maps.splitlines():
        fields = line.split(maxsplit=5)
        if len(fields) != 6 or fields[5] != elf or int(fields[4]) != elf_stat.st_ino:
            continue
        major, minor = (int(x, 16) for x in fields[3].split(':'))
        if os.makedev(major, minor) != elf_stat.st_dev:
            raise RuntimeError('ELF maps device mismatch')
        start = int(fields[0].split('-')[0], 16)
        offset = int(fields[2], 16)
        for _, flags, fileoff, vaddr, _, filesz, _, _ in loads:
            if offset == fileoff // page * page and ('x' in fields[1]) == bool(flags & 1):
                biases.add(start - vaddr // page * page)
    if len(biases) != 1:
        raise RuntimeError(f'ambiguous PT_LOAD/maps bias {biases}')
    bias = biases.pop()
    if kind == 2 and bias != 0:
        raise RuntimeError('ET_EXEC has nonzero bias')
    if not any(flags & 1 and vaddr <= value < vaddr + filesz
               for _, flags, _, vaddr, _, filesz, _, _ in loads):
        raise RuntimeError('completion symbol outside executable PT_LOAD')
    emit('ELF_BINDING', type=kind, bias=bias, symbol=value, address=bias+value)
    return bias + value


def task_record(pid, tid):
    base = Path(f'/proc/{pid}/task/{tid}')
    stat = base.joinpath('stat').read_text()
    name = stat[stat.index('(')+1:stat.rindex(')')]
    state = stat.rsplit(')', 1)[1].split()[0]
    tgid = int(next(line.split()[1] for line in base.joinpath('status').read_text().splitlines()
                    if line.startswith('Tgid:')))
    if tgid != pid:
        raise RuntimeError('worker TGID mismatch')
    emit('TASK_STATE', pid=pid, tid=tid, name=name, state=state, tgid=tgid)
    return name, state


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('elf')
    parser.add_argument('libdir')
    parser.add_argument('--live', action='store_true')
    args = parser.parse_args()
    machine = platform.machine()
    if sys.platform != 'linux' or machine not in ('x86_64', 'aarch64') or sys.byteorder != 'little' or ctypes.sizeof(ctypes.c_void_p) != 8:
        print('TEARDOWN_CONSTRUCTION_NOT_RUN unsupported ptrace architecture', flush=True)
        return 77
    abi = ABI(machine)
    elf, libdir = str(Path(args.elf).resolve()), str(Path(args.libdir).resolve())
    emit('CONSTRUCTION_DOMAIN', machine=machine, kernel=platform.release(), glibc=os.confstr('CS_GNU_LIBC_VERSION'), live=args.live)
    for artifact in (elf, libdir + '/libcangjie-runtime.so', libdir + '/libboundscheck.so'):
        print('TEARDOWN_IDENTITY sha256=%s path=%s' % (hashlib.sha256(Path(artifact).read_bytes()).hexdigest(), artifact), flush=True)
    output_read, output_write = os.pipe()
    pid = os.fork()
    if pid == 0:
        os.close(output_read)
        os.dup2(output_write, 1)
        os.dup2(output_write, 2)
        os.close(output_write)
        try:
            trace(TRACEME, 0)
        except TraceError as error:
            print(f'TEARDOWN_CONSTRUCTION_NOT_RUN stage=TRACEME errno={error.errno}', flush=True)
            os._exit(77)
        os.environ.update(LD_LIBRARY_PATH=libdir, GC_UNIT_OTHER_VM_CHILD='RuntimeWorkers.ActivePoolBeforeHarnessShutdown')
        os.execv(elf, [elf, '--gtest_filter=RuntimeWorkers.ActivePoolBeforeHarnessShutdown'])
    os.close(output_write)
    pool_records = []
    pool_ready = threading.Event()
    def forward_output():
        with os.fdopen(output_read) as stream:
            for line in stream:
                print(line, end='', flush=True)
                match = re.fullmatch(r'RUNTIME_WORKERS_LIVE created=(\d+) active=(\d+)\n', line)
                if match:
                    pool_records.append(tuple(map(int, match.groups())))
                    pool_ready.set()
    reader = threading.Thread(target=forward_output, daemon=True)
    reader.start()
    tracees = Tracees(pid)
    held, joined, join_tid = None, False, None
    workers, exits = set(), set()
    worker_names = {}
    pending_clear, clear_by_tid = {}, {}
    stage = 'exec-stop'
    try:
        _, status = tracees.wait(pid)
        if os.WIFEXITED(status) and os.WEXITSTATUS(status) == 77:
            return 77
        if not os.WIFSTOPPED(status) or os.WSTOPSIG(status) != signal.SIGTRAP:
            raise RuntimeError(f'product did not reach exec stop status={status:x}')
        trace(SETOPTIONS, pid, data=1 | 8 | 64 | 16 | 0x100000)
        stage = 'install-breakpoint'
        address = completion_address(elf, pid, abi)
        word_address = address & ~7
        shift = (address - word_address) * 8
        if abi.arm and address % 4:
            raise RuntimeError('unaligned A64 completion')
        mask = (0xffffffff if abi.arm else 0xff) << shift
        opcode = (0xd4200000 if abi.arm else 0xcc) << shift
        original = trace(PEEKTEXT, pid, word_address) & ((1 << 64)-1)
        patched = (original & ~mask) | opcode
        trace(POKETEXT, pid, word_address, patched)
        readback = trace(PEEKTEXT, pid, word_address) & ((1 << 64)-1)
        emit('BREAKPOINT_TEXT', address=address, word_address=word_address, original=original, patched=patched, readback=readback, shift=shift)
        if readback != patched:
            raise RuntimeError('breakpoint text write mismatch')
        stage = 'hold-and-join'
        trace(SYSCALL, pid)
        while True:
            tid, status = tracees.wait(collecting_clones=True)
            if os.WIFEXITED(status) or os.WIFSIGNALED(status):
                if tid == pid:
                    raise RuntimeError('product exited before construction')
                continue
            if not os.WIFSTOPPED(status):
                raise RuntimeError('unexpected wait state')
            sig, event = os.WSTOPSIG(status), status >> 16
            if event == 3:
                child = ctypes.c_ulong()
                trace(GETEVENTMSG, tid, data=ctypes.addressof(child))
                if tid in pending_clear:
                    clear = pending_clear.pop(tid)
                else:
                    stopped = abi.try_syscall(tid)
                    if not stopped or stopped[0] not in (abi.clone, abi.clone3):
                        raise RuntimeError(f'clone clear word not captured parent={tid} child={child.value}')
                    clear = decode_clear_uaddr(
                        abi.arm, stopped[0], stopped[1], lambda addr, size: peek_bytes(tid, addr, size))
                bound = tracees.confirm_clone(child.value, clear_by_tid, clear)
                emit('CLONE', parent=tid, child=child.value, clear_uaddr=bound)
                trace(SYSCALL if tid == pid else CONT, tid)
            elif event == 6:
                name, _ = task_record(pid, tid)
                if name.startswith('RuntimeWorker#'):
                    workers.add(tid)
                    if tid in worker_names:
                        raise RuntimeError('duplicate worker exit identity')
                    worker_names[tid] = name
                    exits.add(tid)
                    if name == 'RuntimeWorker#0':
                        if held is not None:
                            raise RuntimeError('duplicate held worker')
                        held = tid
                        print(f'CONSTRUCT_HOLD_EXIT tid={tid} name={name}', flush=True)
                    else:
                        tracees.finish_peer_exit(tid)
                else:
                    trace(CONT, tid)
            elif tid == pid and sig == signal.SIGTRAP | 128:
                entry = abi.entry(tid)
                if entry and entry[0] in (abi.clone, abi.clone3):
                    clear = note_clone_entry(
                        pending_clear, tid, abi.arm, entry[0], entry[1],
                        lambda addr, size: peek_bytes(tid, addr, size))
                    emit('CLONE_ENTRY', tid=tid, nr=entry[0],
                         clear_uaddr=None if clear is NO_CLEAR else clear)
                    trace(SYSCALL, tid)
                elif entry and entry[0] == abi.futex:
                    params = entry[1]
                    # Decide at syscall entry. PTRACE_SYSCALL here would block inside
                    # the join until the held worker is continued.
                    worker = match_held_worker_join(
                        params, clear_by_tid, lambda worker_tid: task_comm(pid, worker_tid),
                        lambda uaddr: futex_word(pid, uaddr))
                    if worker is None:
                        trace(SYSCALL, tid)
                    else:
                        joined = True
                        join_tid = worker
                        emit('JOIN_ABI', tid=worker, uaddr=params[0], value=params[2],
                             args=list(params), syscall=entry[0])
                        print(f'CONSTRUCT_JOIN_WAIT tid={worker} syscall={entry[0]}', flush=True)
                else:
                    trace(SYSCALL, tid)
            else:
                trace(SYSCALL if tid == pid else CONT, tid, data=0 if sig in (signal.SIGSTOP, signal.SIGTRAP) else sig)
            if held is not None and joined:
                # The product emitted this before initiating shutdown; the reader
                # drains it independently of ptrace. Outer timeout bounds blocking.
                pool_ready.wait()
                if len(pool_records) != 1 or not 0 < pool_records[0][1] <= pool_records[0][0]:
                    raise RuntimeError('invalid actual runtime worker pool')
                created, active = pool_records[0]
                if len(workers) < created:
                    continue
                if len(workers) != created or Counter(worker_names.values()) != Counter(f'RuntimeWorker#{i}'[:15] for i in range(created)):
                    raise RuntimeError('incomplete actual runtime worker set')
                if join_tid != held or held not in workers or not workers <= tracees.owned:
                    raise RuntimeError('worker/join identity mismatch')
                tracees.require_paired()
                emit('WORKER_SET', workers=sorted(workers), exit_events=sorted(exits), held=held, tgid=pid, created=created, active=active, names=worker_names)
                break
        name, state = task_record(pid, held)
        if name != 'RuntimeWorker#0' or state in ('Z', 'X'):
            raise RuntimeError('held live state not constructed')
        sample_passed = False
        if args.live:
            sample = runtime_workers(pid)
            if name not in sample:
                raise RuntimeError('live sample missing held worker')
            sample_passed = teardown_before_sentinel([sample])
            print(f'TEARDOWN_CONSTRUCT_PRE_EXIT tid={held} accepted={sample_passed}', flush=True)
        stage = 'held-exit-ready'
        trace(CONT, held)
        ready = os.waitid(os.P_PID, held, os.WEXITED | os.WNOWAIT | WALL)
        if ready.si_pid != held or ready.si_code != os.CLD_EXITED or ready.si_status != 0:
            raise RuntimeError(f'unexpected held exit event: {ready}')
        name, state = task_record(pid, held)
        if name != 'RuntimeWorker#0' or state != 'Z' or held in tracees.reaped:
            raise RuntimeError('held exit readiness is not unreaped Z')
        emit('HELD_EXIT_READY', tid=held, si_pid=ready.si_pid, si_code=ready.si_code,
             si_status=ready.si_status, state=state, reaped=False)
        stage = 'completion-breakpoint'
        trace(CONT, pid)
        waited, status = tracees.wait(pid)
        if not os.WIFSTOPPED(status) or os.WSTOPSIG(status) != signal.SIGTRAP or status >> 16:
            raise RuntimeError(f'completion breakpoint not reached status={status:x}')
        values = abi.regset(pid)
        pc = getattr(values, abi.pc_name)
        siginfo = ctypes.create_string_buffer(128)
        trace(GETSIGINFO, pid, data=ctypes.addressof(siginfo))
        code = struct.unpack_from('<i', siginfo.raw, 8)[0]
        emit('BREAKPOINT_STOP', pc=pc, expected=address if abi.arm else address+1, si_code=code, siginfo=siginfo.raw.hex())
        if pc != address + (0 if abi.arm else 1) or code not in ((1,) if abi.arm else (1, 128)):
            raise RuntimeError('wrong breakpoint PC/si_code')
        name, state = task_record(pid, held)
        print(f'COMPLETE_AFTER_JOIN held_tid={held} comm={name} state={state}', flush=True)
        if name != 'RuntimeWorker#0' or state != 'Z':
            raise RuntimeError('deterministic stale task not constructed')
        if not args.live:
            sample_passed = teardown_before_sentinel([runtime_workers(pid)])
        _, held_status = tracees.wait(held)
        if not os.WIFEXITED(held_status) or os.WEXITSTATUS(held_status) != 0:
            raise RuntimeError('held worker reap failed')
        task = Path(f'/proc/{pid}/task/{held}')
        print(f'AFTER_TRACER_REAP task_exists={task.exists()}', flush=True)
        stage = 'restore'
        trace(POKETEXT, pid, word_address, original)
        restored = trace(PEEKTEXT, pid, word_address) & ((1 << 64)-1)
        if restored != original:
            raise RuntimeError('text restoration mismatch')
        setattr(values, abi.pc_name, address)
        abi.regset(pid, values)
        check = abi.regset(pid)
        if bytes(check) != bytes(values):
            raise RuntimeError('register restoration mismatch')
        emit('BREAKPOINT_RESTORED', word=restored, original=original, pc=address)
        trace(CONT, pid)
        stage = 'normal-exit'
        while True:
            tid, status = tracees.wait()
            if os.WIFEXITED(status):
                if tid != pid:
                    continue
                if os.WEXITSTATUS(status) != 0:
                    raise RuntimeError(f'product exit rc={os.WEXITSTATUS(status)}')
                reader.join()
                if len(pool_records) != 1:
                    raise RuntimeError('duplicate product pool record')
                print('TEARDOWN_CONSTRUCT_EXECUTED product_rc=0', flush=True)
                break
            if os.WIFSIGNALED(status):
                raise RuntimeError(f'product signal={os.WTERMSIG(status)}')
            trace(CONT, tid)
        return 0 if sample_passed else 1
    except TraceError as error:
        tracees.require_paired()
        print(f'TEARDOWN_CONSTRUCTION_NOT_RUN stage={stage} errno={error.errno} {error}', flush=True)
        return 77
    finally:
        tracees.kill_and_reap()
        emit('CONSTRUCTION_CLEANUP', owned=sorted(tracees.owned), reaped=sorted(tracees.reaped), stage=stage)


if __name__ == '__main__':
    sys.exit(main())
