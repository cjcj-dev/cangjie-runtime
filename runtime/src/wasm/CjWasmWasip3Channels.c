// A separate archive member: only programs that use these operations import them.
#include "CjWasmWasip3.h"

CJW_P3_IMPORT("stream-u8-new") uint64_t cjw_p3_import_stream_u8_new(void);
CJW_P3_IMPORT("stream-u8-read") uint32_t cjw_p3_import_stream_u8_read(uint32_t rx, uint32_t ptr, uint32_t len);
CJW_P3_IMPORT("stream-u8-write") uint32_t cjw_p3_import_stream_u8_write(uint32_t tx, uint32_t ptr, uint32_t len);
CJW_P3_IMPORT("stream-u8-cancel-read") uint32_t cjw_p3_import_stream_u8_cancel_read(uint32_t rx);
CJW_P3_IMPORT("stream-u8-cancel-write") uint32_t cjw_p3_import_stream_u8_cancel_write(uint32_t tx);
CJW_P3_IMPORT("stream-u8-drop-readable") void cjw_p3_import_stream_u8_drop_readable(uint32_t rx);
CJW_P3_IMPORT("stream-u8-drop-writable") void cjw_p3_import_stream_u8_drop_writable(uint32_t tx);
CJW_P3_IMPORT("future-u32-new") uint64_t cjw_p3_import_future_u32_new(void);
CJW_P3_IMPORT("future-u32-read") uint32_t cjw_p3_import_future_u32_read(uint32_t rx, uint32_t ptr);
CJW_P3_IMPORT("future-u32-write") uint32_t cjw_p3_import_future_u32_write(uint32_t tx, uint32_t ptr);
CJW_P3_IMPORT("future-u32-cancel-read") uint32_t cjw_p3_import_future_u32_cancel_read(uint32_t rx);
CJW_P3_IMPORT("future-u32-cancel-write") uint32_t cjw_p3_import_future_u32_cancel_write(uint32_t tx);
CJW_P3_IMPORT("future-u32-drop-readable") void cjw_p3_import_future_u32_drop_readable(uint32_t rx);
CJW_P3_IMPORT("future-u32-drop-writable") void cjw_p3_import_future_u32_drop_writable(uint32_t tx);

enum { MAX_TRANSFER = (1u << 28) - 1 }; // the Canonical ABI traps on more

static void SplitPair(uint64_t pair, uint32_t* outRx, uint32_t* outTx)
{
    *outRx = (uint32_t)pair;
    *outTx = (uint32_t)(pair >> 32);
    cjw_wasip3_track_pair(*outRx, *outTx);
}

static uint32_t Clamp(uint32_t len) { return len < MAX_TRANSFER ? len : MAX_TRANSFER; }

// Results are `state | (count << 4)`; futures have no count.
static uint32_t Finish(uint32_t result, uint32_t handle, uint32_t event, CjwP3Cancel cancel)
{
    return result == CJW_P3_BLOCKED ? cjw_wasip3_await_operation(handle, event, cancel) : result;
}

void cjw_wasip3_stream_u8_new(uint32_t* outRx, uint32_t* outTx)
{
    SplitPair(cjw_p3_import_stream_u8_new(), outRx, outTx);
}

int64_t cjw_wasip3_stream_u8_read(uint32_t rx, uint8_t* dst, uint32_t len, uint32_t* outState)
{
    uint32_t result = Finish(cjw_p3_import_stream_u8_read(rx, (uint32_t)(uintptr_t)dst, Clamp(len)), rx,
        CJW_P3_EVENT_STREAM_READ, cjw_p3_import_stream_u8_cancel_read);
    if (outState) { *outState = result & 0xf; }
    return result >> 4;
}

int64_t cjw_wasip3_stream_u8_write_all(uint32_t tx, const uint8_t* src, uint32_t len, uint32_t* outState)
{
    uint32_t done = 0;
    uint32_t state = CJW_P3_COMPLETED;
    while (done < len && state == CJW_P3_COMPLETED) {
        uint32_t result = Finish(cjw_p3_import_stream_u8_write(tx, (uint32_t)(uintptr_t)(src + done),
            Clamp(len - done)), tx, CJW_P3_EVENT_STREAM_WRITE, cjw_p3_import_stream_u8_cancel_write);
        state = result & 0xf;
        done += result >> 4;
    }
    if (outState) { *outState = state; }
    return done;
}

void cjw_wasip3_stream_u8_close_readable(uint32_t rx)
{
    cjw_wasip3_release_end(rx);
    cjw_p3_import_stream_u8_drop_readable(rx);
}

void cjw_wasip3_stream_u8_close_writable(uint32_t tx)
{
    cjw_wasip3_release_end(tx);
    cjw_p3_import_stream_u8_drop_writable(tx);
}

void cjw_wasip3_future_u32_new(uint32_t* outRx, uint32_t* outTx)
{
    SplitPair(cjw_p3_import_future_u32_new(), outRx, outTx);
}

int32_t cjw_wasip3_future_u32_read(uint32_t rx, uint32_t* outValue)
{
    return (int32_t)(Finish(cjw_p3_import_future_u32_read(rx, (uint32_t)(uintptr_t)outValue), rx,
        CJW_P3_EVENT_FUTURE_READ, cjw_p3_import_future_u32_cancel_read) & 0xf);
}

int32_t cjw_wasip3_future_u32_write(uint32_t tx, uint32_t value)
{
    volatile uint32_t slot = value; // the host reads it until the write resolves
    return (int32_t)(Finish(cjw_p3_import_future_u32_write(tx, (uint32_t)(uintptr_t)&slot), tx,
        CJW_P3_EVENT_FUTURE_WRITE, cjw_p3_import_future_u32_cancel_write) & 0xf);
}

void cjw_wasip3_future_u32_close_readable(uint32_t rx)
{
    cjw_wasip3_release_end(rx);
    cjw_p3_import_future_u32_drop_readable(rx);
}

void cjw_wasip3_future_u32_close_writable(uint32_t tx)
{
    cjw_wasip3_release_end(tx);
    cjw_p3_import_future_u32_drop_writable(tx);
}
