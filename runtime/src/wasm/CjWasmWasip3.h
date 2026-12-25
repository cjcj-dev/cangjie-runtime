// WASI 0.3 async operations and the fiber scheduler behind them (CJW_WASIP3 only).
// Every core import lives in module "cjcj:wasip3/async". The cjcj driver wires that module in the
// component it emits, so names and signatures here are a contract with it. See JSPI.md.
#ifndef CJ_WASM_WASIP3_H
#define CJ_WASM_WASIP3_H
#include "CjWasmSync.h"

#define CJW_P3_IMPORT(name) __attribute__((import_module("cjcj:wasip3/async"), import_name(name))) extern

enum { CJW_P3_SUBTASK_STARTING = 0, CJW_P3_SUBTASK_STARTED = 1, CJW_P3_SUBTASK_RETURNED = 2 };
#define CJW_P3_BLOCKED 0xffffffffu
enum { CJW_P3_COMPLETED = 0, CJW_P3_DROPPED = 1, CJW_P3_CANCELLED = 2 };
enum {
    CJW_P3_EVENT_NONE = 0,
    CJW_P3_EVENT_SUBTASK = 1,
    CJW_P3_EVENT_STREAM_READ = 2,
    CJW_P3_EVENT_STREAM_WRITE = 3,
    CJW_P3_EVENT_FUTURE_READ = 4,
    CJW_P3_EVENT_FUTURE_WRITE = 5
};
enum { CJW_P3_CB_EXIT = 0, CJW_P3_CB_YIELD = 1, CJW_P3_CB_WAIT = 2 };

// Suspending operations. Siblings run while the caller waits. A status is `state | (subtask << 4)`.
// await_subtask consumes the subtask handle and returns nonzero if it was cancelled.
int32_t cjw_wasip3_await_subtask(uint32_t status);
int32_t cjw_wasip3_await_waitable(uint32_t handle, uint32_t expectedEvent, uint32_t* outPayload);
uint64_t cjw_wasip3_monotonic_now(void);
int32_t cjw_wasip3_sleep_ns(uint64_t ns);

// Stream transfers return the byte count and store CJW_P3_COMPLETED, _DROPPED or _CANCELLED.
// _DROPPED may accompany the last bytes. Using the end again after it, except to close it, traps.
void cjw_wasip3_stream_u8_new(uint32_t* outRx, uint32_t* outTx);
int64_t cjw_wasip3_stream_u8_read(uint32_t rx, uint8_t* dst, uint32_t len, uint32_t* outState);
int64_t cjw_wasip3_stream_u8_write_all(uint32_t tx, const uint8_t* src, uint32_t len, uint32_t* outState);
void cjw_wasip3_stream_u8_close_readable(uint32_t rx);
void cjw_wasip3_stream_u8_close_writable(uint32_t tx);
// Future transfers return the state. A writer may close only after its value was taken.
void cjw_wasip3_future_u32_new(uint32_t* outRx, uint32_t* outTx);
int32_t cjw_wasip3_future_u32_read(uint32_t rx, uint32_t* outValue);
int32_t cjw_wasip3_future_u32_write(uint32_t tx, uint32_t value);
void cjw_wasip3_future_u32_close_readable(uint32_t rx);
void cjw_wasip3_future_u32_close_writable(uint32_t tx);
// Returns the state the subtask resolved to and drops it. Wasmtime 51 gates `subtask.cancel async`
// behind a further feature, so components should wire the synchronous form.
uint32_t cjw_wasip3_subtask_cancel(uint32_t subtask);

uint32_t cjw_wasip3_pending_waitables(void);
uint64_t cjw_wasip3_completed_events(void);

// wasi:cli/run@0.3.0#run, lifted `async` with cjw_wasip3_callback.
int32_t cjw_wasip3_run(void);
int32_t cjw_wasip3_callback(int32_t event, int32_t p1, int32_t p2);
void* cabi_realloc(void* oldPtr, size_t oldSize, size_t align, size_t newSize);

// Runtime internal.
bool cjw_wasip3_wait_word(_Atomic uint32_t* word, uint32_t expected, int64_t ns);
void cjw_wasip3_run_fiber(CjwCall call, void* arg);
bool cjw_wasip3_finish_main(int rc); // true if cjw_wasip3_run reports rc instead of exit()
#endif
