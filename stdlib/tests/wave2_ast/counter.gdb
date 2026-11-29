set pagination off
set confirm off
set breakpoint pending on
handle SIGUSR1 SIGUSR2 SIGPIPE nostop noprint pass
python
import gdb
counts = dict(diagnostic=0, premature=0, valid=0, released=0)
pending = None
class Read(gdb.Breakpoint):
    def __init__(self, address, bad):
        super().__init__("*((long*)%d)" % address, type=gdb.BP_WATCHPOINT, wp_class=gdb.WP_READ, internal=True)
        self.bad = bad
    def stop(self):
        counts["premature" if self.bad else "valid"] += 1
        print("COUNTER READ diag=%s %s" % (self.bad, gdb.execute("x/i $pc",to_string=True).strip()))
        self.enabled = False
        return False
class OnFree(gdb.Breakpoint):
    def stop(self):
        global pending
        if pending is not None and int(gdb.parse_and_eval("$rdi")) == pending[0]:
            pending[1].enabled = False
            counts["released"] += 1
            pending = None
            self.enabled = False
        return False
class Returned(gdb.FinishBreakpoint):
    def __init__(self, addr):
        super().__init__(internal=True)
        self.addr = addr
    def stop(self):
        global pending
        raw = int(gdb.parse_and_eval("$rax"))
        bad = int(gdb.parse_and_eval("((void**)%d)[1]" % raw)) != 0
        counts["diagnostic"] += int(bad)
        pending = (self.addr, Read(self.addr, bad))
        free.enabled = True
        return False
class Entry(gdb.Breakpoint):
    def stop(self):
        Returned(int(gdb.parse_and_eval("$rdx")))
        return False
free = OnFree("__libc_free", internal=True)
free.enabled = False
Entry("CJ_AST_ParseReceiverDecl", internal=True)
end
run
python
print("WATCH SUMMARY",counts)
ok = int(gdb.parse_and_eval("$_exitcode")) == 0 and counts["diagnostic"] > 0 and counts["valid"] > 0 and counts["released"] >= 2 and counts["premature"] == 0
gdb.execute("quit %d" % (0 if ok else 1))
end
