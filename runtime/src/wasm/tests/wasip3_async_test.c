// Runs as a WASI 0.3 component: run_wasip3_async_test.sh. TEST_MODE picks the program.
#include "CjWasmObjectModel.h"
#include "CjWasmWasip3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SUITE = 0, DEADLOCK = 1, BURIED = 2, FAIL = 3 };
#ifndef TEST_MODE
#define TEST_MODE SUITE
#endif

typedef struct {
    const char* name;
    int8_t kind;
    uint8_t flags;
    uint16_t fields;
    uint32_t size;
    const void* tib;
    uint8_t rest[24];
    const void* component;
} Type;
static const struct { uint32_t n; uint8_t bits[1]; } oneRef = {1, {1}};
static const Type leaf = {.name = "Leaf", .kind = CJW_KIND_CLASS};
static const Type box = {.name = "Box", .kind = CJW_KIND_CLASS, .flags = 1, .size = 8, .tib = &oneRef};
extern void* CJ_MCC_NewObject(const void*, uint32_t);
extern void CJ_MCC_InvokeGC(bool);
extern void CJ_MRT_CjRuntimeInit(void);
extern void CJ_MRT_SetCommandLineArgs(int, const char**);
extern void CJ_MRT_CjRuntimeStart(int (*entry)(void));

#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __func__, __LINE__, #cond); exit(1); } \
} while (0)
#define MS 1000000ULL

typedef void (*Body)(void*, void*, void*);
enum { MAX_FUTURES = 4 };
static void* futures[MAX_FUTURES]; // registered roots

static void Start(int i, Body body)
{
    futures[i] = CJ_MCC_NewObject(&leaf, 48);
    CJ_MCC_FutureInit(futures[i]);
    CHECK(CJ_MCC_NewCJThread((void*)body, futures[i], NULL) != NULL);
}
static void Join(int i) { CJ_MCC_FutureWait(futures[i], INT64_MAX); CHECK(CJ_MCC_FutureIsComplete(futures[i])); }

// (a) Three sleeps overlap.
static int asleep, mostAsleep;
static void Sleeper(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    if (++asleep > mostAsleep) { mostAsleep = asleep; }
    CHECK(cjw_wasip3_sleep_ns(20 * MS) == 0);
    --asleep;
    CJ_MCC_FutureNotifyAll(future);
}
static void ConcurrentSleeps(void)
{
    uint64_t start = cjw_wasip3_monotonic_now(), events = cjw_wasip3_completed_events();
    for (int i = 0; i < 3; ++i) { Start(i, Sleeper); }
    size_t threads;
    cjw_thread_counts(&threads, NULL);
    CHECK(threads == 4);
    for (int i = 0; i < 3; ++i) { Join(i); }
    uint64_t elapsed = cjw_wasip3_monotonic_now() - start;
    fprintf(stderr, "sleeps: %u us, %d overlapping\n", (unsigned)(elapsed / 1000), mostAsleep);
    CHECK(mostAsleep == 3);
    CHECK(cjw_wasip3_completed_events() - events == 3);
    CHECK(elapsed >= 18 * MS && elapsed < 55 * MS);
}

// (b) Only the shadow frames of parked fibers keep their objects alive.
typedef struct { CjwRootFrame* prev; const void* ranges; uint32_t nslots; void* slot; } Frame;
static int holding, survivors;
static void Holder(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    Frame frame = {__cj_root_top, NULL, 1, NULL};
    __cj_root_top = (CjwRootFrame*)&frame;
    frame.slot = CJ_MCC_NewObject(&box, 16);
    uint32_t tag = 0xa5a50000u + (uint32_t)++holding;
    ((uint32_t*)frame.slot)[3] = tag;
    void* child = CJ_MCC_NewObject(&leaf, 16);
    ((uint32_t*)child)[2] = ~tag;
    ((void**)frame.slot)[2] = child;
    CHECK(cjw_wasip3_sleep_ns(10 * MS) == 0);
    child = ((void**)frame.slot)[2];
    CHECK(cjw_heap_is_object(frame.slot) && cjw_heap_is_object(child));
    CHECK(((uint32_t*)frame.slot)[3] == tag && ((uint32_t*)child)[2] == ~tag);
    ++survivors;
    __cj_root_top = frame.prev;
    CJ_MCC_FutureNotifyAll(future);
}
static void Collector(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    CHECK(holding == 2 && cjw_wasip3_pending_waitables() == 2);
    void* garbage = CJ_MCC_NewObject(&leaf, 16);
    CHECK(cjw_heap_is_object(garbage));
    CJ_MCC_InvokeGC(true);
    CHECK(!cjw_heap_is_object(garbage)); // the collection really swept
    for (int i = 0; i < 1000; ++i) { memset((uint8_t*)CJ_MCC_NewObject(&leaf, 16) + 8, 0xee, 8); }
    CHECK(survivors == 0);
    CJ_MCC_FutureNotifyAll(future);
}
static void RootsSurvive(void)
{
    Start(0, Holder);
    Start(1, Holder);
    Start(2, Collector);
    for (int i = 0; i < 3; ++i) { Join(i); }
    CHECK(survivors == 2);
}

// (c) A blocked writer drained by a later reader, then a blocked reader fed by a later writer.
enum { TOTAL = 40000, CHUNK = 7000 };
static uint8_t source[TOTAL], sink[TOTAL];
static uint32_t rx, tx, valueRx, valueTx;
static void Producer(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    uint32_t state = 9;
    CHECK(cjw_wasip3_stream_u8_write_all(tx, source, TOTAL, &state) == TOTAL);
    CHECK(state == CJW_P3_COMPLETED || state == CJW_P3_DROPPED);
    cjw_wasip3_stream_u8_close_writable(tx);
    CJ_MCC_FutureNotifyAll(future);
}
static void Consumer(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    CHECK(cjw_wasip3_pending_waitables() == 1); // the producer got BLOCKED
    CHECK(cjw_wasip3_sleep_ns(2 * MS) == 0);
    CHECK(cjw_wasip3_pending_waitables() == 1);
    for (uint32_t done = 0; done < TOTAL;) {
        uint32_t want = TOTAL - done < CHUNK ? TOTAL - done : CHUNK;
        uint32_t state = 9;
        int64_t n = cjw_wasip3_stream_u8_read(rx, sink + done, want, &state);
        CHECK(n > 0 && n <= want && state == CJW_P3_COMPLETED);
        done += (uint32_t)n;
    }
    cjw_wasip3_stream_u8_close_readable(rx);
    CJ_MCC_FutureNotifyAll(future);
}
static void Reader(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    uint32_t state = 9, value = 0;
    // The writer closed before this fiber resumed, so one event carries the bytes and the end.
    CHECK(cjw_wasip3_stream_u8_read(rx, sink, CHUNK, &state) == 100 && state == CJW_P3_DROPPED);
    cjw_wasip3_stream_u8_close_readable(rx);
    CHECK(cjw_wasip3_future_u32_read(valueRx, &value) == CJW_P3_COMPLETED);
    CHECK(value == 0xdeadbeefu);
    cjw_wasip3_future_u32_close_readable(valueRx);
    CJ_MCC_FutureNotifyAll(future);
}
static void Writer(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    CHECK(cjw_wasip3_pending_waitables() == 1); // the reader got BLOCKED
    CHECK(cjw_wasip3_stream_u8_write_all(tx, source + 1, 100, NULL) == 100);
    cjw_wasip3_stream_u8_close_writable(tx);
    CJ_MCC_FutureNotifyAll(future);
}
static void ValueWriter(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    CHECK(cjw_wasip3_pending_waitables() == 1);
    CHECK(cjw_wasip3_future_u32_write(valueTx, 0xdeadbeefu) == CJW_P3_COMPLETED);
    cjw_wasip3_future_u32_close_writable(valueTx);
    CJ_MCC_FutureNotifyAll(future);
}
static void Channels(void)
{
    for (int i = 0; i < TOTAL; ++i) { source[i] = (uint8_t)(i * 31 + (i >> 8)); }
    cjw_wasip3_stream_u8_new(&rx, &tx);
    uint64_t events = cjw_wasip3_completed_events();
    Start(0, Producer);
    Start(1, Consumer);
    Join(0);
    Join(1);
    CHECK(cjw_wasip3_completed_events() - events == 2); // the delay and the blocked write
    CHECK(memcmp(source, sink, TOTAL) == 0);

    memset(sink, 0, sizeof(sink));
    cjw_wasip3_stream_u8_new(&rx, &tx);
    cjw_wasip3_future_u32_new(&valueRx, &valueTx);
    events = cjw_wasip3_completed_events();
    Start(0, Reader);
    Start(1, Writer);
    Start(2, ValueWriter);
    for (int i = 0; i < 3; ++i) { Join(i); }
    CHECK(cjw_wasip3_completed_events() - events == 2); // the blocked stream and future reads
    CHECK(memcmp(source + 1, sink, 100) == 0 && sink[100] == 0);
}

// (d) Exceptions and timeouts.
static int thrown, cleaned;
static void Throw(void* arg)
{
    CHECK(cjw_wasip3_sleep_ns(MS) == 0);
    ++thrown;
    __builtin_wasm_throw(0, arg);
}
static void Cleanup(void* arg, bool unwinding) { (void)arg; cleaned += unwinding; }
static void ThrowThroughCleanup(void* arg) { cjw_call_with_cleanup(Throw, arg, Cleanup); }
static void Thrower(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    CHECK(!cjw_call_catching(ThrowThroughCleanup, &thrown));
    CHECK(thrown == 1 && cleaned == 1);
    CHECK(cjw_wasip3_sleep_ns(MS) == 0);
    CJ_MCC_FutureNotifyAll(future);
}
// Escapes its task: the fiber trampoline must unwind to the waiter.
static void Escaper(void* unit, void* future, void* ti) { (void)unit; (void)ti; Throw(future); }
static void WaitForEscaper(void* arg) { (void)arg; Join(1); }
static void SleepBelowEscaper(void* arg) { (void)arg; (void)cjw_wasip3_sleep_ns(20 * MS); }
static void ShortSleeper(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    CHECK(cjw_wasip3_sleep_ns(5 * MS) == 0);
    CJ_MCC_FutureNotifyAll(future);
}
static void ExceptionsAndTimeouts(void)
{
    Start(0, Thrower);
    Join(0);
    Start(1, Escaper);
    CHECK(!cjw_call_catching(WaitForEscaper, NULL));
    CHECK(thrown == 2 && cjw_wasip3_pending_waitables() == 0);
    Start(1, Escaper);
    CHECK(!cjw_call_catching(SleepBelowEscaper, NULL));
    CHECK(thrown == 3 && cjw_wasip3_pending_waitables() == 0); // the interrupted sleep left the set
    __cj_root_top = NULL;

    futures[2] = CJ_MCC_NewObject(&leaf, 48);
    CJ_MCC_FutureInit(futures[2]);
    uint64_t start = cjw_wasip3_monotonic_now();
    CJ_MCC_FutureWait(futures[2], 10 * MS);
    uint64_t elapsed = cjw_wasip3_monotonic_now() - start;
    fprintf(stderr, "timeout: %u us\n", (unsigned)(elapsed / 1000));
    CHECK(!CJ_MCC_FutureIsComplete(futures[2]) && elapsed >= 9 * MS && elapsed < 60 * MS);

    Start(3, ShortSleeper); // completes long before the timeout
    start = cjw_wasip3_monotonic_now();
    CJ_MCC_FutureWait(futures[3], 2000 * MS);
    CHECK(CJ_MCC_FutureIsComplete(futures[3]) && cjw_wasip3_monotonic_now() - start < 500 * MS);
}

CJW_P3_IMPORT("monotonic-wait-for") uint32_t StartSleep(uint64_t ns);
static void Cancel(void)
{
    uint64_t start = cjw_wasip3_monotonic_now();
    uint32_t status = StartSleep(5000 * MS);
    CHECK((status & 0xf) == CJW_P3_SUBTASK_STARTED);
    CHECK(cjw_wasip3_subtask_cancel(status >> 4) == 4); // cancelled before it returned
    CHECK(cjw_wasip3_monotonic_now() - start < 1000 * MS);
}

static void Realloc(void)
{
    uint8_t* p = cabi_realloc(NULL, 0, 8, 5);
    CHECK(((uintptr_t)p & 7) == 0);
    memcpy(p, "abcde", 5);
    p = cabi_realloc(p, 5, 8, 4000);
    CHECK(memcmp(p, "abcde", 5) == 0);
    CHECK(cabi_realloc(p, 4000, 16, 0) == (void*)16);
}

// BURIED: `First` can run again only after `Second`, which waits for it.
static void Second(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    CJ_MCC_FutureNotifyAll(futures[2]);
    Join(3);
    CJ_MCC_FutureNotifyAll(future);
}
static void First(void* unit, void* future, void* ti)
{
    (void)unit; (void)ti;
    Join(2);
    CJ_MCC_FutureNotifyAll(futures[3]);
    CJ_MCC_FutureNotifyAll(future);
}

static int Entry(void)
{
    for (int i = 0; i < MAX_FUTURES; ++i) { cjw_add_root(&futures[i]); }
    if (TEST_MODE == FAIL) {
        fprintf(stderr, "main returns 3\n");
        return 3;
    }
    if (TEST_MODE != SUITE) {
        for (int i = 2; i < 4; ++i) {
            futures[i] = CJ_MCC_NewObject(&leaf, 48);
            CJ_MCC_FutureInit(futures[i]);
        }
        if (TEST_MODE == BURIED) {
            Start(0, First);
            Start(1, Second);
            Join(0);
        }
        Join(2);
        return 0;
    }
    ConcurrentSleeps();
    RootsSurvive();
    Channels();
    ExceptionsAndTimeouts();
    Cancel();
    Realloc();
    CHECK(cjw_wasip3_pending_waitables() == 0);
    fprintf(stderr, "PASS wasip3_async\n");
    return 0;
}

// What cjcj emits.
void Main(int argc, const char** argv) __asm__("main");
void Main(int argc, const char** argv)
{
    CJ_MRT_CjRuntimeInit();
    CJ_MRT_SetCommandLineArgs(argc, argv);
    CJ_MRT_CjRuntimeStart(Entry);
}
