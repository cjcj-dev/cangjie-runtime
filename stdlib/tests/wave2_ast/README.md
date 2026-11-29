Run `constructors.cj` against both builds of std.ast (local_mode_api=on/off).
It checks the public exception and the next token index. On x86-64 Linux,
`gdb -nx -batch -x counter.gdb --args ./constructors` also checks the
native out parameter: on return from the receiver parser, an x86 read
watchpoint covers its counter until libc frees it. Both a diagnostic
and a successful read must actually be observed. Use an unstripped
std.ast and select it in LD_LIBRARY_PATH.

The registered-host test needs a cjcj SDK with paired compiler and macro
runtimes. Install the candidate std.ast into a private copy of that SDK.
Inside an empty `imports/receiver` directory, run
`cjc --experimental --enable-local-mode --compile-macro /path/to/registered/receiver/defs.cj`.
Compile `registered/use.cj` with that SDK, `--import-path /path/to/imports`,
`--experimental --enable-local-mode --output-type=staticlib`.
The emitted archive must define verifiedReceiver. The macro checks the
mode, position and spelling of every token, the trailing comma, and rejection
of an extra ordinary parameter during expansion.
