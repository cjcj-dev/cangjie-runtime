# Wasm32 JSPI export and import ABI

JSPI parks the engine stack. LLVM's mutable `__stack_pointer` global still
belongs to the instance. A second call can allocate below the first call's
frames, but a non-LIFO return would put the first stack pointer above live
frames of the second call. Switching only inside a suspending import is too
late to relocate escaped addresses, shadow frames, or an export's sret slot.

## Code generation

The C declarations are in CjWasmSync.h. Generate the entry and import
boundaries together using these Wasm32 signatures.

| Runtime function | Parameters | Indirect target |
| --- | --- | --- |
| `cjw_jspi_entry` | `(i32 body, i32 data)` | `(i32 owner, i32 data) -> ()` |
| `cjw_reactor_fiber_call` | `(i32 owner, i32 call, i32 data)` | `(i32 data) -> ()` |
| `cjw_jspi_fiber_call` | `(i32 owner, i32 import, i32 data)` | `(i32 data) -> ()` |
| `cjw_jspi_call` (legacy) | `(i32 import, i32 data)` | `(i32 data) -> ()` |

All return void. The body, call and import operands are table indices.
Recompile wrapped reactor bodies to use the owner-aware entry below.

1. Wrap each potentially suspending export in a **frameless** stub passed to
   `WebAssembly.promising`. Call `cjw_jspi_entry(body, data)` before any stack
   adjustment, alloca, managed call or shadow push. Leave the stub frameless
   through its return. Use Wasm locals or a per-invocation unmanaged argument
   and result block that lives through settlement. Use handles for managed
   values there. Release that block on both exits. Never borrow an outer
   activation's storage for a nested promise.
2. The body receives a non-null opaque `CjwJspiFiber*` on its new stack.
   Carry this owner through the invocation's call chain, including shared
   helpers and cooperative tasks executing on this stack. Keep it private
   to that invocation, never in ambient TLS, a global, or JS-visible data.
   It expires on exit or unwind. For reactors, put the owner and data in
   a fiber-local block and use `cjw_reactor_fiber_call(owner, call, block)`.
   This checks the non-null owner against the active fiber and prevents
   disposal until return or unwind. Perform handle conversion,
   sret allocation and shadow-frame publication inside the body.
3. At every suspending call site publish live roots as for any collecting
   call, then use `cjw_jspi_fiber_call(owner, import, data)`. The runtime
   checks the owner against the active fiber before switching stacks.
   Pass the raw `WebAssembly.Suspending` import or a **frameless** adapter
   that uses Wasm locals to load arguments and store results. Here the
   block may live on the calling fiber. The adapter runs on the host stack.
   It must not allocate a linear frame, publish roots or touch managed state.
   Reentrant JS calls use their own export boundaries. Fulfillment,
   synchronous return and rejection all switch back before running guest
   code or EH cleanup.
4. Keep the stubs outside shadow-frame instrumentation and verify their final
   machine code. In particular, an LLVM call after an export's sret alloca
   does not satisfy step 1. The C/Wasm fixture in
   `runtime/tests/wasm/CjWasmJspiTest.c` demonstrates the ABI. The compiler
   must emit both boundaries. JS wrapping alone cannot provide them.

## Reentry and exclusion

A synchronous JS import leaves the caller's fiber active. An export
reentered from JS starts a fresh invocation even when its SP lies inside
the caller's slab. A wrapped export gets its own owner and may suspend
independently.

An unwrapped reactor stub must be frameless and call
`cjw_reactor_call(call, data)` (CjWasmRuntime.h) before touching managed
state. If this worker has an active fiber, the entry traps before allocating
the export frame, incrementing `guestCalls` or `activeDepth`, changing the
shadow chain or exception, or invoking `call`. Put local frames and managed
work inside `call`. A parked fiber alone does not prevent host-stack entry.

At a suspending import, shared code must select the legacy `cjw_jspi_call`
path when its invocation carries no owner.
The legacy path traps before allocating a suspension record or invoking
the import if a fiber is active or the thread stack already has a parked
legacy call. A parked legacy call may coexist with wrapped fibers. Only
legacy records need the extra `cjw_trace_suspended` pass.

`CJ_MCC_ExclusiveScope` excludes cooperative scheduling and finalizer
drains on the same worker until the last scope exits. Each entry increments
one worker-local depth, and cleanup decrements it on return or exception.
Switching stacks leaves the depth unchanged. This covers nested scopes,
reentrant host calls and any order of promise settlement. The drainer checks
again before taking each next finalizer. If a callback leaves an exclusive
scope suspended, remaining work stays queued for a subsequent drain.
Other workers keep their own depth.

## Lifetime and bounds

Every entry owns a 16-byte-aligned 1 MiB downward-growing stack allocated
outside the managed heap. `cjw_jspi_stack_limit()` returns its inclusive low
address, or zero on the ordinary thread stack. Generated stack checks must
reject subtraction underflow and a proposed SP below that limit **before**
writing frame slots (including dynamic allocations, alignment and red-zone
use). Allow space for callees without probes. The runtime checks SP bounds
and a canary at the top of a 4 KiB guard area on suspension and exit. Wasm
linear memory has no per-slab page protection. These diagnostics cannot stop
an unchecked frame from jumping over the guard. Treat stack violations
as fatal. Only normal and catchable exceptional exits run cleanup. The
legacy guard leaves the outer fiber intact when called from a frameless
stub. It cannot unwind frames or undo managed state changes made by an
unwrapped export before the trap.

Resume on the same instance and worker. A parked fiber keeps its registered
execution context, thread ID, exception, TLAB and separate shadow chain.
The collector visits those slots in `cjw_trace_contexts`. A cooperative
task can own the stack at suspension while its parent remains registered.
On resume the trampoline samples the current host SP and context again,
since a synchronous caller may already have returned. On exit the runtime
returns the TLAB, unregisters the context and frees the slab on the host
stack. An escaping exception propagates to JS without installing a managed
root in the host or a sibling. A pending promise retains its stack until it
settles.

## WASI 0.3 fibers (`CJW_WASIP3`)

WASI 0.3 has no promise integration, and `cjw_switch_context` moves only the
linear stack and the GC context. Nothing in core Wasm can set the engine's own
call stack aside, so a suspended fiber cannot return `CALLBACK_CODE_WAIT` to
the host. `thread.new-indirect` could do it, but Wasmtime puts it behind
`-W component-model-threading=y`.

`CjWasmWasip3.c` therefore nests fibers. A fiber that waits starts the next
queued task above itself, on its own 1 MiB linear stack and execution context.
When nothing is left to start, it blocks in `waitable-set-wait`, which wakes
for any fiber's event. `cjw_wasip3_run` finishes within that one call, reports
through `task-return-run` and returns `CALLBACK_CODE_EXIT`. The component must
still lift it with `cjw_wasip3_callback`, which is never entered.

Consequences:

- Waits overlap: three 20 ms sleeps take about 20 ms.
- A fiber resumes only after every fiber above it has returned, so it can wait
  longer than its own event takes.
- Two suspended fibers cannot take turns. Tasks that exchange several messages
  with each other stop with "resuming a fiber suspended below the running one".
  If no fiber below could continue either, the message is "waiting without a
  runnable task".
- The runtime recognises such a wait on a stream or future because both ends
  belong to this component. Call `cjw_wasip3_release_end` before passing an end
  from `cjw_wasip3_stream_u8_new` or `cjw_wasip3_future_u32_new` to the host or
  another component. Otherwise a wait for that peer can be reported as a
  deadlock. Ends received from outside need no call.
- An exception that escapes a task passes through the fibers below it. Each
  interrupted wait first cancels its subtask, stream or future operation, since
  the host may still use a buffer in the frame. A subtask is also dropped, and
  a monitor wait takes its mutex back. No task starts during this cleanup.
- Every suspended task costs 1 MiB of linear memory plus engine stack.
- Exports that wait, `CJ_MRT_Sleep` included, need an `async` function type.

The core imports are in module `cjcj:wasip3/async`. `CjWasmWasip3.c` and
`CjWasmWasip3Channels.c` declare them, and `tests/run_wasip3_async_test.sh`
shows the component wiring. Every program needs `subtask-cancel`, and those that
use streams or futures need the four `*-cancel-read` and `*-cancel-write`
built-ins. Both the synchronous and the `async` form work. `CjWasmJspiAsmP3.s` is `CjWasmJspiAsm.s` with
standard exception handling instructions. Keep the two in step.

`std.net` waits through the same set: `stdlib/libs/std/net/native/net_wasip3.c`
uses `cjw_wasip3_await_operation_until` and `cjw_wasip3_await_subtask_until`,
which cancel the host operation at a deadline, and `cjw_wasip3_interrupt`, which
cancels it when another fiber closes the socket. Its imports are in module
`cjcj:wasip3/sockets`; `stdlib/tests/wasm/run_net_wasip3.sh` defines all of them.
