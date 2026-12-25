// A separate archive member: only programs that use these operations import them.
#include "CjWasmWasip3.h"

CJW_P3_IMPORT("subtask-cancel") uint32_t cjw_p3_import_subtask_cancel(uint32_t subtask);
CJW_P3_IMPORT("subtask-drop") void cjw_p3_import_subtask_drop(uint32_t subtask);
CJW_P3_IMPORT("stream-u8-new") uint64_t cjw_p3_import_stream_u8_new(void);
CJW_P3_IMPORT("stream-u8-read") uint32_t cjw_p3_import_stream_u8_read(uint32_t rx, uint32_t ptr, uint32_t len);
CJW_P3_IMPORT("stream-u8-write") uint32_t cjw_p3_import_stream_u8_write(uint32_t tx, uint32_t ptr, uint32_t len);
CJW_P3_IMPORT("stream-u8-drop-readable") void cjw_p3_import_stream_u8_drop_readable(uint32_t rx);
CJW_P3_IMPORT("stream-u8-drop-writable") void cjw_p3_import_stream_u8_drop_writable(uint32_t tx);
CJW_P3_IMPORT("future-u32-new") uint64_t cjw_p3_import_future_u32_new(void);
CJW_P3_IMPORT("future-u32-read") uint32_t cjw_p3_import_future_u32_read(uint32_t rx, uint32_t ptr);
CJW_P3_IMPORT("future-u32-write") uint32_t cjw_p3_import_future_u32_write(uint32_t tx, uint32_t ptr);
CJW_P3_IMPORT("future-u32-drop-readable") void cjw_p3_import_future_u32_drop_readable(uint32_t rx);
CJW_P3_IMPORT("future-u32-drop-writable") void cjw_p3_import_future_u32_drop_writable(uint32_t tx);

static void SplitPair(uint64_t pair, uint32_t* outRx, uint32_t* outTx)
{
    *outRx = (uint32_t)pair;
    *outTx = (uint32_t)(pair >> 32);
}

// Results are `state | (count << 4)`; futures have no count.
static uint32_t Finish(uint32_t result, uint32_t handle, uint32_t event)
{
    if (result == CJW_P3_BLOCKED) { (void)cjw_wasip3_await_waitable(handle, event, &result); }
    return result;
}

void cjw_wasip3_stream_u8_new(uint32_t* outRx, uint32_t* outTx)
{
    SplitPair(cjw_p3_import_stream_u8_new(), outRx, outTx);
}

int64_t cjw_wasip3_stream_u8_read(uint32_t rx, uint8_t* dst, uint32_t len, uint32_t* outState)
{
    uint32_t result = Finish(cjw_p3_import_stream_u8_read(rx, (uint32_t)(uintptr_t)dst, len), rx,
        CJW_P3_EVENT_STREAM_READ);
    if (outState) { *outState = result & 0xf; }
    return result >> 4;
}

int64_t cjw_wasip3_stream_u8_write_all(uint32_t tx, const uint8_t* src, uint32_t len, uint32_t* outState)
{
    uint32_t done = 0;
    uint32_t state = CJW_P3_COMPLETED;
    while (done < len && state == CJW_P3_COMPLETED) {
        uint32_t result = Finish(cjw_p3_import_stream_u8_write(tx, (uint32_t)(uintptr_t)(src + done), len - done),
            tx, CJW_P3_EVENT_STREAM_WRITE);
        state = result & 0xf;
        done += result >> 4;
    }
    if (outState) { *outState = state; }
    return done;
}

void cjw_wasip3_stream_u8_close_readable(uint32_t rx) { cjw_p3_import_stream_u8_drop_readable(rx); }
void cjw_wasip3_stream_u8_close_writable(uint32_t tx) { cjw_p3_import_stream_u8_drop_writable(tx); }

void cjw_wasip3_future_u32_new(uint32_t* outRx, uint32_t* outTx)
{
    SplitPair(cjw_p3_import_future_u32_new(), outRx, outTx);
}

int32_t cjw_wasip3_future_u32_read(uint32_t rx, uint32_t* outValue)
{
    return (int32_t)(Finish(cjw_p3_import_future_u32_read(rx, (uint32_t)(uintptr_t)outValue), rx,
        CJW_P3_EVENT_FUTURE_READ) & 0xf);
}

int32_t cjw_wasip3_future_u32_write(uint32_t tx, uint32_t value)
{
    volatile uint32_t slot = value; // the host reads it until the write resolves
    return (int32_t)(Finish(cjw_p3_import_future_u32_write(tx, (uint32_t)(uintptr_t)&slot), tx,
        CJW_P3_EVENT_FUTURE_WRITE) & 0xf);
}

void cjw_wasip3_future_u32_close_readable(uint32_t rx) { cjw_p3_import_future_u32_drop_readable(rx); }
void cjw_wasip3_future_u32_close_writable(uint32_t tx) { cjw_p3_import_future_u32_drop_writable(tx); }

uint32_t cjw_wasip3_subtask_cancel(uint32_t subtask)
{
    uint32_t state = Finish(cjw_p3_import_subtask_cancel(subtask), subtask, CJW_P3_EVENT_SUBTASK);
    cjw_p3_import_subtask_drop(subtask);
    return state;
}
