# Wasm32 JSPI export and import ABI

JSPI parks the engine stack. LLVM's mutable `__stack_pointer` global still
belongs to the instance. A second call can allocate below the first call's
frames, but a non-LIFO return would put the first stack pointer above live
frames of the second call. Switching only inside a suspending import is too
late to relocate escaped addresses, shadow frames, or an export's sret slot.

## Code generation

The C declarations are in CjWasmSync.h. Both trampolines use the Wasm32
signature `(i32 table_index, i32 data) -> ()`. The target at that table index
takes `(i32 data) -> ()`.

1. Wrap each potentially suspending export in a **frameless** stub passed to
   `WebAssembly.promising`. Call `cjw_jspi_entry(body, data)` before any stack
   adjustment, alloca, managed call or shadow push. Leave the stub frameless
   through its return. Use Wasm locals or a per-invocation unmanaged argument
   and result block that lives through settlement. Use handles for managed
   values there. Release that block on both exits. Never borrow an outer
   activation's storage for a nested promise.
2. The body runs on the new stack. For reactors call
   `cjw_reactor_call(guest, data)` here so the active export prevents disposal
   until return or unwind. Perform handle conversion, sret allocation and
   normal shadow-frame publication inside the body.
3. At every suspending call site publish live roots as for any collecting
   call, then use `cjw_jspi_call(import, data)`. The import must be the raw
   `WebAssembly.Suspending` import or a **frameless** adapter that uses Wasm
   locals to load arguments and store results. Here the block may live on the
   calling fiber. The adapter runs with the host stack selected. It must not
   allocate a linear frame, publish roots or touch managed state. Reentrant JS
   calls use their own export boundaries. Fulfillment, synchronous return and
   rejection all switch back before running guest code or EH cleanup.
4. Keep the stubs outside shadow-frame instrumentation and verify their final
   machine code. In particular, an LLVM call after an export's sret alloca
   does not satisfy step 1. The C/Wasm fixture in
   `runtime/tests/wasm/CjWasmJspiTest.c` demonstrates the ABI. The compiler
   must emit both boundaries. JS wrapping alone cannot provide them.

## Lifetime and bounds

Every entry owns a 16-byte-aligned 1 MiB downward-growing stack allocated
outside the managed heap. `cjw_jspi_stack_limit()` returns its inclusive low
address, or zero on the ordinary thread stack. Generated stack checks must
reject subtraction underflow and a proposed SP below that limit **before**
writing frame slots (including dynamic allocations, alignment and red-zone
use). Allow space for callees without probes. The runtime checks SP bounds
and a canary at the top of a 4 KiB guard area on suspension and exit. Wasm
linear memory has no per-slab page protection. These diagnostics cannot stop
an unchecked frame from jumping over the guard. Traps are fatal to the
instance. Only normal and catchable exceptional exits run cleanup.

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

Existing unwrapped callers of `cjw_jspi_call` share the original thread
stack. One such suspension can coexist with wrapped fibers. A second
unwrapped suspension on that same stack still traps. Only these legacy
records need the extra `cjw_trace_suspended` pass.
