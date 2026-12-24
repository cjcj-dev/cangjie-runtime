// Managed heap and non-moving mark-sweep collector for wasm32-wasi. See CjWasmHeap.h.
#define _POSIX_C_SOURCE 200809L // clock_gettime under -std=c11
#include "CjWasmSync.h"
#include "CjWasmObjectModel.h"
#include "CjWasmRuntime.h"
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CJW_WASM_PAGE 65536u
#define CJW_BLOCK_SHIFT 12u
#define CJW_BLOCK_BYTES (1u << CJW_BLOCK_SHIFT)
#define CJW_GRANULE_SHIFT 3u
#define CJW_GRANULE (1u << CJW_GRANULE_SHIFT)
#define CJW_GRANULES_PER_BLOCK (CJW_BLOCK_BYTES >> CJW_GRANULE_SHIFT)
#define CJW_CHUNK_BYTES (1u << 20)   // default chunk = 16 wasm pages
#define CJW_SMALL_MAX 2048u
#define CJW_POISON 0xDB

enum { BK_FREE = 0, BK_SMALL = 1, BK_LARGE_HEAD = 2, BK_LARGE_CONT = 3 };

#define BK_FLAG_FRESH 1u
#define CJW_BITMAP_WORDS (CJW_GRANULES_PER_BLOCK / 64u)

typedef struct CjwChunk CjwChunk;
typedef struct CjwBlock {
    CjwChunk* chunk;
    struct CjwBlock* next;
    struct CjwBlock* prev;
    uint32_t run; // free boundary length, large head length or continuation offset
    uint16_t used;
    uint16_t markCount;
    uint8_t kind;
    uint8_t cls;
    uint8_t flags;
} CjwBlock;

struct CjwChunk {
    CjwChunk* next;
    uintptr_t base;
    uint32_t nblocks;
    uint64_t* allocBits;
    uint64_t* markBits;
    CjwBlock blocks[];
};

static const uint16_t kClassBytes[] = {
    16, 24, 32, 40, 48, 56, 64, 72, 80, 96, 112, 128, 144, 160, 192,
    224, 256, 288, 320, 384, 448, 512, 576, 640, 768, 896, 1024, 1360, 2048,
};
_Static_assert(sizeof(kClassBytes) / sizeof(*kClassBytes) == CJW_NCLASSES, "size class count");
// First class covering ceil(unit / 8) granules, including I-SLACK.
static const uint8_t kGranuleToClass[257] = {
    0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13,
    13, 14, 14, 14, 14, 15, 15, 15, 15, 16, 16, 16, 16, 17, 17, 17, 17, 18, 18, 18,
    18, 19, 19, 19, 19, 19, 19, 19, 19, 20, 20, 20, 20, 20, 20, 20, 20, 21, 21, 21,
    21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22, 22, 22, 23, 23, 23, 23, 23, 23, 23,
    23, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25,
    25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27,
    27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27,
    27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 28, 28, 28, 28, 28, 28, 28, 28, 28,
    28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28,
    28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28,
    28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28,
    28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28,
};
// ceil(2^24 / cell). For offsets < 4096 the rounding error is < 1/4096,
// smaller than the distance to the next quotient even for 2048-byte cells.
static const uint32_t kClassDivMagic[CJW_NCLASSES] = {
    1048576, 699051, 524288, 419431, 349526, 299594, 262144, 233017, 209716, 174763,
    149797, 131072, 116509, 104858, 87382, 74899, 65536, 58255, 52429, 43691,
    37450, 32768, 29128, 26215, 21846, 18725, 16384, 12337, 8192,
};
static uint64_t kClassCellMask[CJW_NCLASSES][CJW_BITMAP_WORDS];
static uint16_t g_classCells[CJW_NCLASSES];

static CjwChunk* g_chunks;
static CjwChunk* g_pageDir[1u << 16];
static uintptr_t g_heapMinAddr;
static uint64_t g_heapMaxAddr; // exclusive, possibly 2^32
static uint64_t g_gcMemEnd;
static CjwBlock* g_partialBlocks[CJW_NCLASSES];
#ifndef __wasm_atomics__
static CjwAllocCursor g_cursors[CJW_NCLASSES];
#endif

static int g_poison;
static int g_fixedThreshold;
static uint32_t g_gogc = 100;
static void** g_finalizers;              // registered, not yet found unreachable
static size_t g_nfinalizers, g_capFinalizers;
static void** g_pendingFinalizers;       // [g_pendingHead, g_npending) still have to run
static size_t g_pendingHead, g_capPending;
static _Atomic size_t g_npending;
static int g_draining;                   // protected by CJW_HEAP_GUARD()
static _Atomic int g_collecting = 0;   // set by cjw_gc_enable
static _Atomic int g_gcEvery = 0;      // CJ_WASM_GC_EVERY=1: collect at every allocation
static int g_growFirst = 0;    // growth rule: the last collection left > 1/2 of the heap live
static _Atomic int g_inGc = 0;
static _Atomic size_t g_autoThreshold = CJW_GC_DEFAULT_AUTO_THRESHOLD;
static _Atomic size_t g_sinceGc = 0;
static CjwGcStats g_stats;
static CjwGcHook g_hook = NULL;
static void* g_hookArg = NULL;

typedef struct { void** const* entries; size_t count; } CjwRootTable;
static CjwRootTable* g_tables = NULL;
static size_t g_ntables = 0, g_capTables = 0;
static void*** g_internal = NULL;
static size_t g_ninternal = 0, g_capInternal = 0;

static int g_verify = 0;
static int g_verifyVerbose = 0;
static CjwHeapVerifyStats g_vstats;

typedef struct { void* ref; size_t bytes; } CjwMarkEntry;
static CjwMarkEntry* g_markStack;
static size_t g_markSp = 0, g_markCap = 0;
static void** g_weakRefs = NULL;
static size_t g_nWeakRefs = 0, g_capWeakRefs = 0;

// ---------------------------------------------------------------------------
// Failure reporting
// Diagnostics also run on allocation failure: write directly to fd 2 without allocating.
static void DiagWrite(const char* s, size_t len)
{
    while (len != 0) {
        ssize_t n = write(STDERR_FILENO, s, len);
        if (n < 0 && errno == EINTR) { continue; }
        if (n <= 0) { return; }
        s += n;
        len -= (size_t)n;
    }
}

static void DiagNumber(uint64_t value, unsigned base, unsigned width, int prefix)
{
    char buf[24]; // 20 decimal digits (or 16 hex digits) and an optional prefix
    char* end = buf + sizeof(buf);
    char* p = end;
    do {
        *--p = "0123456789abcdef"[value % base];
        value /= base;
    } while (value != 0 || (unsigned)(end - p) < width);
    if (prefix) { *--p = 'x'; *--p = '0'; }
    DiagWrite(p, (size_t)(end - p));
}

// Only the conversions used in the two Wasm runtime translation units.
static void DiagMessage(const char* fmt, va_list args)
{
    while (*fmt) {
        const char* start = fmt;
        while (*fmt && *fmt != '%') { ++fmt; }
        DiagWrite(start, (size_t)(fmt - start));
        if (!*fmt) { break; }
        ++fmt;
        if (*fmt == 's') {
            const char* s = va_arg(args, const char*);
            if (s == NULL) { s = "(null)"; }
            DiagWrite(s, strlen(s));
        } else if (*fmt == 'u') {
            DiagNumber(va_arg(args, unsigned), 10, 0, 0);
        } else if (strncmp(fmt, "zu", 2) == 0) {
            DiagNumber(va_arg(args, size_t), 10, 0, 0);
            ++fmt;
        } else if (*fmt == 'd' || strncmp(fmt, "lld", 3) == 0) {
            int64_t n;
            if (*fmt == 'd') { n = va_arg(args, int); }
            else { n = va_arg(args, long long); fmt += 2; }
            if (n < 0) { DiagWrite("-", 1); }
            DiagNumber(n < 0 ? 0 - (uint64_t)n : (uint64_t)n, 10, 0, 0);
        } else if (*fmt == 'p') {
            uintptr_t p = (uintptr_t)va_arg(args, void*);
            DiagNumber(p, 16, 0, p != 0);
        } else if (strncmp(fmt, "#lx", 3) == 0) {
            unsigned long n = va_arg(args, unsigned long);
            DiagNumber(n, 16, 0, n != 0);
            fmt += 2;
        } else if (strncmp(fmt, "#x", 2) == 0 || strncmp(fmt, "02x", 3) == 0) {
            unsigned n = va_arg(args, unsigned);
            int padded = *fmt == '0';
            DiagNumber(n, 16, padded ? 2 : 0, !padded && n != 0);
            fmt += padded ? 2 : 1;
        } else {
            // Leave an unrecognized conversion visible in the diagnostic.
            DiagWrite("%", 1);
            DiagWrite(fmt, strlen(fmt));
            break;
        }
        ++fmt;
    }
}

__attribute__((format(printf, 1, 2), visibility("hidden")))
void cjw_diag(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    DiagMessage(fmt, ap);
    va_end(ap);
}

__attribute__((format(printf, 1, 2)))
static _Noreturn void GcIntegrity(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    cjw_diag("cangjie wasm32 runtime: GC integrity failure: ");
    DiagMessage(fmt, ap);
    DiagWrite("\n", 1);
    va_end(ap);
    const char* trap = getenv("CJ_WASM_TRAP_ON_UNSUPPORTED");
    if (trap != NULL && trap[0] == '1') { __builtin_trap(); }
    exit(CJW_RC_GC_INTEGRITY);
}

static _Noreturn void OutOfMemory(size_t size)
{
    CJW_HEAP_GUARD();
    cjw_diag("cangjie wasm32 runtime: out of memory allocating %zu bytes (arena %zu bytes)\n", size,
            g_stats.heapBytes);
    exit(CJW_RC_UNSUPPORTED);
}

static void* XRealloc(void* p, size_t n)
{
    void* q = realloc(p, n);
    if (q == NULL) { OutOfMemory(n); }
    return q;
}

// ---------------------------------------------------------------------------
// Chunks and bitmaps
static inline uint64_t LoadWord(const uint64_t* p)
{
#ifdef __wasm_atomics__
    return __atomic_load_n(p, __ATOMIC_RELAXED);
#else
    return *p;
#endif
}

static inline void StoreWord(uint64_t* p, uint64_t word)
{
#ifdef __wasm_atomics__
    __atomic_store_n(p, word, __ATOMIC_RELAXED);
#else
    *p = word;
#endif
}

static inline int TestBit(const uint64_t* bits, size_t i)
{
    return (LoadWord(bits + (i >> 6)) >> (i & 63u)) & 1u;
}

static inline size_t GranuleOf(const CjwChunk* c, uintptr_t a) { return (a - c->base) >> CJW_GRANULE_SHIFT; }
static inline uint32_t BlockOf(const CjwChunk* c, uintptr_t a) { return (a - c->base) >> CJW_BLOCK_SHIFT; }
static inline uintptr_t BlockAddr(const CjwChunk* c, uint32_t b) { return c->base + (b << CJW_BLOCK_SHIFT); }
static inline CjwChunk* FindChunk(uintptr_t a) { return g_pageDir[a >> 16]; }

// Exact lengths, indexed by run - 1. Four 5-bit levels cover all 2^20
// wasm32 blocks. Unlike logarithmic bins, even the first candidate fits.
// Only the list heads up to the largest chunk need backing storage.
#define NBUCKETS 32u
static CjwBlock** g_freeRuns;
static uint32_t g_runCapacity;
static uint32_t g_freeRunNonEmpty;
static uint32_t g_runBits[32768], g_groups[1024], g_superGroups[NBUCKETS];
static uint32_t* const kRunLevels[] = { g_runBits, g_groups, g_superGroups, &g_freeRunNonEmpty };

static void SetRunPresent(uint32_t index, bool present)
{
    for (unsigned level = 0; level < 4; ++level) {
        uint32_t* word = &kRunLevels[level][index >> 5];
        uint32_t bit = 1u << (index & 31);
        uint32_t old = *word;
        *word = present ? old | bit : old & ~bit;
        if ((*word != 0) == (old != 0)) { break; }
        index >>= 5;
    }
}

static void LinkRun(CjwBlock* head, uint32_t n)
{
    head->run = head[n - 1].run = n;
    CjwBlock** list = &g_freeRuns[n - 1];
    head->prev = NULL;
    head->next = *list;
    if (*list) { (*list)->prev = head; }
    else { SetRunPresent(n - 1, true); }
    *list = head;
}

static void UnlinkRun(CjwBlock* head)
{
    uint32_t index = head->run - 1;
    if (head->prev) { head->prev->next = head->next; }
    else { g_freeRuns[index] = head->next; }
    if (head->next) { head->next->prev = head->prev; }
    if (!g_freeRuns[index]) { SetRunPresent(index, false); }
}

// The caller has already changed the released blocks to BK_FREE.
static void ReleaseRun(CjwBlock* head, uint32_t n)
{
    CjwChunk* c = head->chunk;
    if (head != c->blocks && head[-1].kind == BK_FREE) {
        uint32_t left = head[-1].run;
        head -= left;
        UnlinkRun(head);
        n += left;
    }
    if (head + n != c->blocks + c->nblocks && head[n].kind == BK_FREE) {
        UnlinkRun(head + n);
        n += head[n].run;
    }
    LinkRun(head, n);
}

static CjwBlock* TakeRun(uint32_t n)
{
    if (!g_freeRunNonEmpty || n > g_runCapacity) { return NULL; }
    uint32_t index = n - 1;
    unsigned level = 0;
    for (;;) {
        uint32_t group = index >> 5;
        uint32_t mask = kRunLevels[level][group] & (UINT32_MAX << (index & 31));
        if (mask) {
            index = group * 32 + (uint32_t)__builtin_ctz(mask);
            break;
        }
        // Ascend to find the next nonempty group, without wrapping at
        // the right edge of the directory.
        ++level;
        index = group + 1;
        if (level == 4 || index == (1u << (20 - 5 * level))) { return NULL; }
    }
    while (level) {
        index = index * 32 + (uint32_t)__builtin_ctz(kRunLevels[--level][index]);
    }
    CjwBlock* head = g_freeRuns[index];
    UnlinkRun(head);
    if (head->run > n) { LinkRun(head + n, head->run - n); }
    return head;
}

static void InitClasses(void)
{
    for (uint32_t cls = 0; cls < CJW_NCLASSES; ++cls) {
        uint32_t cell = kClassBytes[cls];
        g_classCells[cls] = CJW_BLOCK_BYTES / cell;
        for (uint32_t i = 0; i < g_classCells[cls]; ++i) {
            uint32_t g = i * cell / CJW_GRANULE;
            kClassCellMask[cls][g >> 6] |= UINT64_C(1) << (g & 63);
        }
    }
}

// Returns NULL when either the metadata or the pages cannot be allocated. The caller decides whether that is fatal.
static CjwChunk* NewChunk(uint32_t minBlocks)
{
    uint32_t bytes = minBlocks << CJW_BLOCK_SHIFT;
    if (bytes < CJW_CHUNK_BYTES) { bytes = CJW_CHUNK_BYTES; }
    uint32_t pages = (bytes + CJW_WASM_PAGE - 1) / CJW_WASM_PAGE;
    uint32_t n = pages * (CJW_WASM_PAGE / CJW_BLOCK_BYTES);
    if (n > g_runCapacity) {
        void* runs = realloc(g_freeRuns, n * sizeof(*g_freeRuns));
        if (!runs) { return NULL; }
        g_freeRuns = runs;
        memset(g_freeRuns + g_runCapacity, 0, (n - g_runCapacity) * sizeof(*g_freeRuns));
        g_runCapacity = n;
    }
    CjwChunk* c = calloc(1, sizeof(*c) + n * sizeof(CjwBlock));
    uint64_t* bits = calloc(2 * n * CJW_BITMAP_WORDS, sizeof(*bits));
    size_t old = c && bits ? __builtin_wasm_memory_grow(0, pages) : (size_t)-1;
    if (old == (size_t)-1) {
        free(c);
        free(bits);
        return NULL;
    }
    c->base = old * CJW_WASM_PAGE;
    c->nblocks = n;
    c->allocBits = bits;
    c->markBits = bits + n * CJW_BITMAP_WORDS;
    if (!g_chunks) {
        InitClasses();
        g_heapMinAddr = c->base;
    }
    if (c->base < g_heapMaxAddr) { GcIntegrity("memory.grow overlapped a heap chunk"); }
    g_heapMaxAddr = (uint64_t)(old + pages) * CJW_WASM_PAGE;
    // Only register pages returned to us. libc may grow memory between chunks.
    for (uint32_t i = 0; i < pages; ++i) { g_pageDir[old + i] = c; }
    for (uint32_t i = 0; i < n; ++i) {
        c->blocks[i].chunk = c;
        c->blocks[i].flags = BK_FLAG_FRESH;
    }
    c->next = g_chunks;
    g_chunks = c;
    LinkRun(c->blocks, n);
    g_stats.heapBytes += n * CJW_BLOCK_BYTES;
    g_stats.chunks++;
    return c;
}

// ---------------------------------------------------------------------------
// Allocation
static inline uint32_t SizeClass(size_t unit)
{
    return unit <= CJW_SMALL_MAX ? kGranuleToClass[(unit + CJW_GRANULE - 1) >> CJW_GRANULE_SHIFT] : CJW_NCLASSES;
}

static void LinkPartial(CjwBlock* blk)
{
    blk->next = g_partialBlocks[blk->cls];
    g_partialBlocks[blk->cls] = blk;
}

static CjwBlock* CarveBlock(uint32_t cls)
{
    CjwBlock* blk = TakeRun(1);
    if (blk) {
        blk->kind = BK_SMALL;
        blk->cls = (uint8_t)cls;
        blk->used = 0;
    }
    return blk;
}

#ifdef __wasm_atomics__
static void FlushBytes(CjwExecContext* ctx)
{
    g_stats.liveBytes += ctx->pendingBytes;
    g_stats.allocatedBytesTotal += ctx->pendingBytes;
    ctx->pendingBytes = 0;
}
#endif

void cjw_tlab_return(CjwExecContext* ctx)
{
#ifdef __wasm_atomics__
    FlushBytes(ctx);
    for (uint32_t cls = 0; cls < CJW_NCLASSES; ++cls) {
        CjwAllocCursor* cursor = &ctx->tlab[cls];
        CjwBlock* blk = cursor->block;
        if (blk && blk->used < g_classCells[cls]) { LinkPartial(blk); }
        cursor->block = NULL;
        cursor->freeCache = 0;
    }
#else
    (void)ctx;
#endif
}

static inline void* AllocFromCursor(CjwAllocCursor* cursor, uint32_t cls)
{
    uint64_t freeBits = cursor->freeCache;
    if (!freeBits) {
        if (!cursor->block) { return NULL; }
        do {
            if (++cursor->word == CJW_BITMAP_WORDS) {
                cursor->block = NULL;
                return NULL;
            }
            freeBits = kClassCellMask[cls][cursor->word] & ~LoadWord(cursor->bits + cursor->word);
        } while (!freeBits);
    }
    uint32_t bit = (uint32_t)__builtin_ctzll(freeBits);
    cursor->freeCache = freeBits & (freeBits - 1);
    // Exclusive ownership permits a store, even though heap queries may
    // concurrently read the word. Only cell starts can have allocation bits.
    StoreWord(cursor->bits + cursor->word, kClassCellMask[cls][cursor->word] ^ cursor->freeCache);
    cursor->block->used++;
    void* p = (void*)(cursor->base + (cursor->word * 64 + bit) * CJW_GRANULE);
    if (!cursor->fresh) { memset(p, 0, kClassBytes[cls]); }
    return p;
}

static void* TryAllocSmall(CjwAllocCursor* cursor, uint32_t cls)
{
    void* p = AllocFromCursor(cursor, cls);
    if (p) { return p; }
    CjwBlock* blk = g_partialBlocks[cls];
    if (blk) { g_partialBlocks[cls] = blk->next; }
    else { blk = CarveBlock(cls); }
    if (!blk) { return NULL; }
    CjwChunk* c = blk->chunk;
    uint32_t b = (uint32_t)(blk - c->blocks);
    cursor->block = blk;
    cursor->base = BlockAddr(c, b);
    cursor->bits = c->allocBits + b * CJW_BITMAP_WORDS;
    cursor->word = 0;
    cursor->freeCache = kClassCellMask[cls][0] & ~LoadWord(cursor->bits);
    cursor->fresh = (blk->flags & BK_FLAG_FRESH) != 0;
    blk->flags = 0; // a returned or swept block can contain dirty cells
    return AllocFromCursor(cursor, cls);
}

static void* TryAllocLarge(uint32_t n)
{
    CjwBlock* head = TakeRun(n);
    if (!head) { return NULL; }
    CjwChunk* c = head->chunk;
    uint32_t b = (uint32_t)(head - c->blocks);
    bool fresh = true;
    for (uint32_t i = 0; i < n; ++i) {
        fresh &= (head[i].flags & BK_FLAG_FRESH) != 0;
        head[i].flags = 0;
        head[i].kind = i ? BK_LARGE_CONT : BK_LARGE_HEAD;
        head[i].run = i ? i : n;
    }
    StoreWord(c->allocBits + b * CJW_BITMAP_WORDS, 1);
    void* p = (void*)BlockAddr(c, b);
    if (!fresh) { memset(p, 0, n * CJW_BLOCK_BYTES); }
    return p;
}

static inline bool ShouldCollect(size_t size)
{
    if (!g_collecting) { return false; }
    size_t threshold = g_autoThreshold;
    return g_gcEvery || (threshold && (size > threshold || g_sinceGc > threshold - size));
}

static size_t Collect(void);

static void* AllocSlow(size_t size, uint32_t cls, CjwAllocCursor* cursor)
{
    CJW_HEAP_GUARD();
    if (atomic_load_explicit(&g_inGc, memory_order_acquire)) { GcIntegrity("managed allocation of %zu bytes during a collection", size); }
#ifdef __wasm_atomics__
    FlushBytes(cjw_context());
#endif
    bool collected = false;
    if (ShouldCollect(size)) {
        (void)Collect();
        collected = true;
    }
    uint32_t blocks = cursor ? 1 : (size + CJW_BLOCK_BYTES) >> CJW_BLOCK_SHIFT;
    void* p = cursor ? TryAllocSmall(cursor, cls) : TryAllocLarge(blocks);
    if (!p && g_collecting && g_sinceGc && !g_growFirst) {
        (void)Collect();
        collected = true;
        p = cursor ? TryAllocSmall(cursor, cls) : TryAllocLarge(blocks);
    }
    if (!p) {
        bool grown = NewChunk(blocks);
        if (!grown && g_collecting && !collected) {
            // The memory limit is reached and this allocation has not collected yet; reclaim before giving up.
            (void)Collect();
            p = cursor ? TryAllocSmall(cursor, cls) : TryAllocLarge(blocks);
            grown = !p && NewChunk(blocks);
        }
        if (!p && !grown) { OutOfMemory(size); }
    }
    if (!p) {
        // Include allocations still pending in other threads' TLABs.
        g_growFirst = g_stats.lastMarkedBytes + g_sinceGc > g_stats.heapBytes / 2;
        p = cursor ? TryAllocSmall(cursor, cls) : TryAllocLarge(blocks);
        if (!p) { GcIntegrity("fresh heap chunk cannot satisfy %zu bytes", size); }
    }
    size_t got = cursor ? kClassBytes[cls] : blocks * CJW_BLOCK_BYTES;
    g_sinceGc += got;
    g_stats.liveBytes += got;
    g_stats.allocatedBytesTotal += got;
    return p;
}

void* cjw_heap_alloc(size_t size)
{
    if (!size) { size = CJW_GRANULE; }
    if (size > ((size_t)1 << 31)) { OutOfMemory(size); }
    // I-SLACK keeps a one-past address inside its own allocation unit.
    uint32_t cls = SizeClass(size + 1);
    if (cls == CJW_NCLASSES) { return AllocSlow(size, cls, NULL); }
#ifdef __wasm_atomics__
    CjwExecContext* ctx = cjw_context();
    CjwAllocCursor* cursor = &ctx->tlab[cls];
    if (!ctx->activeDepth) { return AllocSlow(size, cls, cursor); }
    cjw_safepoint();
#else
    CjwAllocCursor* cursor = &g_cursors[cls];
#endif
    if (!atomic_load_explicit(&g_inGc, memory_order_acquire) && !ShouldCollect(size)) {
        void* p = AllocFromCursor(cursor, cls);
        if (p) {
            size_t got = kClassBytes[cls];
#ifdef __wasm_atomics__
            ctx->pendingBytes += got;
            atomic_fetch_add_explicit(&g_sinceGc, got, memory_order_relaxed);
#else
            g_sinceGc += got;
            g_stats.liveBytes += got;
            g_stats.allocatedBytesTotal += got;
#endif
            return p;
        }
    }
    return AllocSlow(size, cls, cursor);
}

static size_t ObjectBytesIn(const CjwChunk* c, uintptr_t a)
{
    const CjwBlock* blk = &c->blocks[BlockOf(c, a)];
    if (blk->kind == BK_SMALL) { return kClassBytes[blk->cls]; }
    if (blk->kind == BK_LARGE_HEAD) { return (size_t)blk->run << CJW_BLOCK_SHIFT; }
    return 0;
}

int cjw_heap_is_object(const void* p)
{
    CJW_HEAP_GUARD();
    uintptr_t a = (uintptr_t)p;
    CjwChunk* c = FindChunk(a);
    return c != NULL && (a & (CJW_GRANULE - 1)) == 0 && TestBit(c->allocBits, GranuleOf(c, a));
}

int cjw_heap_contains(const void* p)
{
    CJW_HEAP_GUARD();
    return FindChunk((uintptr_t)p) != NULL;
}

size_t cjw_heap_object_bytes(const void* p)
{
    CJW_HEAP_GUARD();
    uintptr_t a = (uintptr_t)p;
    CjwChunk* c = FindChunk(a);
    if (!c || (a & (CJW_GRANULE - 1)) || !TestBit(c->allocBits, GranuleOf(c, a))) { return 0; }
    return ObjectBytesIn(c, a);
}

// ---------------------------------------------------------------------------
// Roots
void cjw_static_root_table_register(void** const* entries, size_t count)
{
    CJW_HEAP_GUARD();
    if (count == 0) { return; }
    if (entries == NULL) { GcIntegrity("static root table of %zu entries is NULL", count); }
    for (size_t i = 0; i < count; ++i) {
        if (entries[i] == NULL || FindChunk((uintptr_t)entries[i]) != NULL) {
            GcIntegrity("static root table %p entry %zu (%p) is NULL or inside the managed heap", (const void*)entries, i,
                        (void*)entries[i]);
        }
    }
    for (size_t t = 0; t < g_ntables; ++t) {
        if (g_tables[t].entries == entries && g_tables[t].count == count) { return; }
    }
    if (g_ntables == g_capTables) {
        g_capTables = g_capTables ? g_capTables * 2 : 16;
        g_tables = (CjwRootTable*)XRealloc(g_tables, g_capTables * sizeof(CjwRootTable));
    }
    g_tables[g_ntables].entries = entries;
    g_tables[g_ntables].count = count;
    g_ntables++;
}

void cjw_add_root(void** slot)
{
    CJW_HEAP_GUARD();
    if (g_ninternal == g_capInternal) {
        g_capInternal = g_capInternal ? g_capInternal * 2 : 16;
        g_internal = (void***)XRealloc(g_internal, g_capInternal * sizeof(void**));
    }
    g_internal[g_ninternal++] = slot;
}

void cjw_remove_root(void** slot)
{
    CJW_HEAP_GUARD();
    for (size_t i = g_ninternal; i > 0; --i) {
        if (g_internal[i - 1] == slot) {
            g_internal[i - 1] = g_internal[--g_ninternal];
            return;
        }
    }
    GcIntegrity("removing internal root slot %p that was never added", (void*)slot);
}

// ---------------------------------------------------------------------------
// Mark
static void CheckType(const void* ref, const uint8_t* ti)
{
    if (!ti) { GcIntegrity("managed object %p has no TypeInfo", ref); }
    if ((uint64_t)(uintptr_t)ti + CJW_TI_SUPER_OFFSET + sizeof(void*) > g_gcMemEnd) {
        GcIntegrity("managed object %p has a TypeInfo pointer %p outside linear memory", ref, (const void*)ti);
    }
    if (FindChunk((uintptr_t)ti)) {
        GcIntegrity("managed object %p has a TypeInfo %p inside the managed heap", ref, (const void*)ti);
    }
}

// Called once per object, before either skipping a leaf or tracing it.
// The verifier also checks headers, but visits leaf payloads for its probes.
static bool CheckHeaderAndIsLeaf(void* ref, const uint8_t* ti)
{
    CheckType(ref, ti);
    int8_t kind = cjw_ti_kind(ti);
    if (kind == CJW_KIND_GENERIC_TI || kind == CJW_KIND_GENERIC_CUSTOM) {
        GcIntegrity("managed object %p has a non-instantiable TypeInfo kind %d", ref, kind);
    }
    if (kind == CJW_KIND_RAWARRAY) {
        const uint8_t* comp = cjw_ti_super(ti);
        if (!comp) { GcIntegrity("RawArray %p has a TypeInfo without a component TypeInfo", ref); }
        CheckType(ref, comp);
        int64_t len = *(const int64_t*)((uint8_t*)ref + CJW_ARRAY_LENGTH_OFFSET);
        if (len < 0) { GcIntegrity("RawArray %p has negative length %lld", ref, (long long)len); }
        int8_t ck = cjw_ti_kind(comp);
        return !cjw_kind_is_ref(ck) && ck != CJW_KIND_VARRAY && !(cjw_ti_flag(comp) & CJW_FLAG_HAS_REF_FIELD_BIT);
    }
    if (kind == CJW_KIND_WEAKREF) { return false; }
    return !(cjw_ti_flag(ti) & CJW_FLAG_HAS_REF_FIELD_BIT);
}

// Both precise references and conservative words have checked the start bit.
static void MarkRefInChunk(CjwChunk* c, uintptr_t a, size_t g)
{
    if (g_verify) {
        g_vstats.heapRefs++;
        return;
    }
    uint64_t bit = UINT64_C(1) << (g & 63);
    uint64_t* word = &c->markBits[g >> 6];
    if (*word & bit) { return; }
    *word |= bit;
    CjwBlock* blk = &c->blocks[BlockOf(c, a)];
    ++blk->markCount;
    size_t bytes = ObjectBytesIn(c, a);
    g_stats.lastMarkedObjects++;
    g_stats.lastMarkedBytes += bytes;
    void* ref = (void*)a;
    const uint8_t* ti = cjw_obj_ti(ref);
    if (CheckHeaderAndIsLeaf(ref, ti)) { return; }
    if (g_markSp == g_markCap) {
        g_markCap = g_markCap ? g_markCap * 2 : 1024;
        g_markStack = XRealloc(g_markStack, g_markCap * sizeof(*g_markStack));
    }
    g_markStack[g_markSp++] = (CjwMarkEntry){ ref, bytes };
}

static void MarkRef(void* ref, const char* what, const void* where)
{
    if (ref == NULL) { return; }
    uintptr_t a = (uintptr_t)ref;
    CjwChunk* c = FindChunk(a);
    if (c == NULL) {
        if (g_verify) { g_vstats.nonHeapRefs++; } else { g_stats.nonHeapRefsSeen++; }
        return;
    }
    size_t g = GranuleOf(c, a);
    if ((a & (CJW_GRANULE - 1)) != 0 || !TestBit(c->allocBits, g)) {
        GcIntegrity("%s at %p holds %p, which points into the managed heap but not at the start of a live object",
                    what, where, ref);
    }
    MarkRefInChunk(c, a, g);
}

// A reference-carrying object the M1 collector cannot trace: fatal when collecting,
// counted by the verifier.
static void Untraceable(const char* what, const uint8_t* ti)
{
    if (g_verify) {
        g_vstats.untraceable++;
        if (g_verifyVerbose) {
            const char* name = ti != NULL ? *(const char* const*)ti : NULL;
            cjw_diag("cangjie wasm32 runtime: gc verify: untraceable %s: %s\n", name ? name : "?", what);
        }
        return;
    }
    cjw_unsupported(what, CJW_RC_UNSUPPORTED);
}

// ---------------------------------------------------------------------------
// GC tibs for TypeInfos instantiated at run time
#define CJW_MAX_DERIVED_SLOTS 65536u
static int SetDerivedSlot(uint8_t* bits, uint32_t slot, uint32_t size)
{
    if (slot >= CJW_MAX_DERIVED_SLOTS || ((size_t)slot + 1u) * CJW_GCTIB_SLOT_BYTES > size) { return 0; }
    bits[slot >> 3] |= (uint8_t)(1u << (slot & 7u));
    return 1;
}

static const CjwGCTib* EnsureGCTib(const uint8_t* ti, int depth)
{
    const CjwGCTib* have = cjw_ti_gctib(ti);
    if (have != NULL) { return have; }
    if (depth > 32 || (cjw_ti_flag(ti) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0) { return NULL; }
    int8_t kind = cjw_ti_kind(ti);
    if (kind == CJW_KIND_RAWARRAY || kind == CJW_KIND_VARRAY || kind == CJW_KIND_GENERIC_TI ||
        kind == CJW_KIND_GENERIC_CUSTOM) {
        return NULL;
    }
    uint16_t n = *(const uint16_t*)(ti + CJW_TI_FIELDNUM_OFFSET);
    const uint32_t* offs = *(const uint32_t* const*)(ti + CJW_TI_OFFSETS_OFFSET);
    const void* source = *(const void* const*)(ti + CJW_TI_SOURCE_GENERIC_OFFSET);
    const uint8_t* const* fields = *(const uint8_t* const* const*)(ti + CJW_TI_FIELDS_OFFSET);
    uint32_t size = cjw_ti_size(ti);
    if (source == NULL || offs == NULL || fields == NULL || n == 0 || size == 0) { return NULL; }
    uint32_t nBytes = (size / CJW_GCTIB_SLOT_BYTES + 7u) / 8u;
    CjwGCTib* tib = (CjwGCTib*)calloc(1, sizeof(CjwGCTib) + nBytes);
    if (tib == NULL) { OutOfMemory(sizeof(CjwGCTib) + nBytes); }
    tib->nBytes = nBytes;
    for (uint16_t f = 0; f < n; ++f) {
        const uint8_t* fti = fields[f];
        if (fti == NULL) { free(tib); return NULL; }
        int8_t fk = cjw_ti_kind(fti);
        if (fk == CJW_KIND_NOTHING || fk == CJW_KIND_UNIT) { continue; }
        uint32_t off = offs[f];
        if (cjw_kind_is_ref(fk)) {
            if (off % CJW_GCTIB_SLOT_BYTES != 0 || !SetDerivedSlot(tib->bits, off / CJW_GCTIB_SLOT_BYTES, size)) {
                free(tib); return NULL;
            }
            continue;
        }
        if ((cjw_ti_flag(fti) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0) { continue; }
        const CjwGCTib* sub = cjw_kind_is_struct(fk) ? EnsureGCTib(fti, depth + 1) : NULL;
        if (sub == NULL || off % CJW_GCTIB_SLOT_BYTES != 0) { free(tib); return NULL; }   // VArray or untraceable value field
        for (uint32_t i = 0; i < sub->nBytes; ++i) {
            for (uint32_t j = 0; j < 8u; ++j) {
                if (((sub->bits[i] >> j) & 1u) != 0 &&
                    !SetDerivedSlot(tib->bits, off / CJW_GCTIB_SLOT_BYTES + i * 8u + j, size)) {
                    free(tib); return NULL;
                }
            }
        }
    }
    *(const CjwGCTib**)(uintptr_t)(ti + CJW_TI_GCTIB_OFFSET) = tib;   // cache, like TypeInfo::SetGCTib
    g_stats.derivedGCTibs++;
    if (g_verifyVerbose) {
        const char* name = *(const char* const*)ti;
        cjw_diag("cangjie wasm32 runtime: gc verify: derived tib for %s: size=%u bits[0]=%#x\n", name ? name : "?",
                size, nBytes ? tib->bits[0] : 0u);
    }
    return tib;
}

const void* cjw_ti_ensure_gctib(const void* typeInfo)
{
    CJW_HEAP_GUARD();
    return EnsureGCTib((const uint8_t*)typeInfo, 0);
}

static int TibMarks(const CjwGCTib* gctib, size_t slot)
{
    return gctib != NULL && slot / 8u < gctib->nBytes && ((gctib->bits[slot / 8u] >> (slot % 8u)) & 1u) != 0;
}

// Verifier only: unmarked words of [base, base+limit) that hold a live object start.
static void ProbeUnmarked(const CjwGCTib* gctib, const uint8_t* base, size_t limit)
{
    for (size_t slot = 0; (slot + 1u) * CJW_GCTIB_SLOT_BYTES <= limit; ++slot) {
        if (TibMarks(gctib, slot)) { continue; }
        const void* v = *(const void* const*)(base + slot * CJW_GCTIB_SLOT_BYTES);
        if (v != NULL && cjw_heap_is_object(v)) { g_vstats.unmarkedHeapWords++; }
    }
}

// Verifier level 3: print each distinct traced TypeInfo with its GC tib bytes once.
static const uint8_t* g_dumped[256];
static uint32_t g_ndumped = 0;
static void DumpTib(const uint8_t* ti, const CjwGCTib* gctib)
{
    for (uint32_t i = 0; i < g_ndumped; ++i) { if (g_dumped[i] == ti) { return; } }
    if (g_ndumped < 256u) { g_dumped[g_ndumped++] = ti; }
    const char* name = *(const char* const*)ti;
    cjw_diag("cangjie wasm32 runtime: gc verify: tib %s kind=%d size=%u nBytes=%u bits=", name ? name : "?",
            cjw_ti_kind(ti), cjw_ti_size(ti), gctib->nBytes);
    for (uint32_t i = 0; i < gctib->nBytes && i < 16u; ++i) { cjw_diag("%02x", gctib->bits[i]); }
    DiagWrite("\n", 1);
}

// Visits the reference slots that `gctib` marks in [base, base+limit).
// When `skipSlot0` is set (WeakRef<T> during mark), payload slot 0 (`_value`) is skipped
// so the referent is not kept alive; other fields (`_queue`, `_next`, `_discovered`) are traced.
static void VisitGCTibEx(const CjwGCTib* gctib, uint8_t* base, size_t limit, const void* owner, bool skipSlot0)
{
    for (uint32_t i = 0; i < gctib->nBytes; ++i) {
        uint32_t bits = gctib->bits[i];
        while (bits != 0) {
            uint32_t j = (uint32_t)__builtin_ctz(bits);
            bits &= bits - 1;
            if (skipSlot0 && i == 0 && j == 0) { continue; }
            size_t off = ((size_t)i * 8u + j) * CJW_GCTIB_SLOT_BYTES;
            if (off + CJW_GCTIB_SLOT_BYTES > limit) {
                GcIntegrity("GC tib of object %p marks a reference at +%zu beyond its %zu-byte traced region", owner,
                            off, limit);
            }
            MarkRef(*(void**)(base + off), "reference field", base + off);
        }
    }
}

static void VisitGCTib(const CjwGCTib* gctib, uint8_t* base, size_t limit, const void* owner)
{
    VisitGCTibEx(gctib, base, limit, owner, false);
}

static void TraceArray(uint8_t* obj, const uint8_t* ti, size_t objBytes)
{
    int64_t len = *(const int64_t*)(obj + CJW_ARRAY_LENGTH_OFFSET);
    const uint8_t* comp = cjw_ti_super(ti);
    int8_t ck = cjw_ti_kind(comp);
    uint8_t* content = obj + CJW_ARRAY_HEADER_SIZE;
    size_t room = objBytes - CJW_ARRAY_HEADER_SIZE;
    if (cjw_kind_is_ref(ck)) {
        if (ck == CJW_KIND_GENERIC_TI || ck == CJW_KIND_GENERIC_CUSTOM) {
            Untraceable("tracing a RawArray whose component is an unresolved generic TypeInfo", ti);
            return;
        }
        if ((uint64_t)len > room / sizeof(void*)) {
            GcIntegrity("RawArray %p of %lld references exceeds its %zu-byte cell", (void*)obj, (long long)len, objBytes);
        }
        void** slots = (void**)content;
        for (int64_t i = 0; i < len; ++i) { MarkRef(slots[i], "array element", &slots[i]); }
        return;
    }
    if (cjw_kind_is_struct(ck)) {
        if ((cjw_ti_flag(comp) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0) {
            // Verifier: a flagless struct/tuple/enum component claims to hold no references; probe that claim.
            uint32_t w = cjw_ti_size(comp);
            if (g_verify && w != 0 && (uint64_t)len <= room / w) {
                for (int64_t i = 0; i < len; ++i) { ProbeUnmarked(NULL, content + (size_t)i * w, w); }
            }
            return;
        }
        const CjwGCTib* gctib = EnsureGCTib(comp, 0);
        if (gctib == NULL) {
            Untraceable("tracing a struct array whose component TypeInfo has references but no GC tib", ti);
            return;
        }
        // Element width = the component TypeInfo's size, as MArray::GetElementSize and the allocation side
        // (CjWasmRuntime.c ArrayElemBytes); runtime-instantiated RawArray TypeInfos carry the pointer size.
        uint32_t elem = cjw_ti_size(comp);
        if (elem == 0) { GcIntegrity("struct array %p: component TypeInfo has size 0", (void*)obj); }
        if ((uint64_t)len > room / elem) {
            GcIntegrity("struct array %p of %lld x %u bytes exceeds its %zu-byte cell", (void*)obj, (long long)len,
                        elem, objBytes);
        }
        for (int64_t i = 0; i < len; ++i) {
            VisitGCTib(gctib, content + (size_t)i * elem, elem, obj);
            if (g_verify) { ProbeUnmarked(gctib, content + (size_t)i * elem, elem); }
        }
        return;
    }
    if (ck == CJW_KIND_VARRAY || (cjw_ti_flag(comp) & CJW_FLAG_HAS_REF_FIELD_BIT) != 0) {
        Untraceable("tracing a RawArray of VArray or other reference-carrying value components", ti);
    }
    // primitive components: nothing to trace
}

static void TraceObject(void* ref, size_t objBytes)
{
    uint8_t* obj = ref;
    const uint8_t* ti = cjw_obj_ti(obj);
    if (g_verify) { (void)CheckHeaderAndIsLeaf(ref, ti); }
    int8_t kind = cjw_ti_kind(ti);
    if (kind == CJW_KIND_RAWARRAY) {
        TraceArray(obj, ti, objBytes);
        return;
    }
    if (kind == CJW_KIND_VARRAY) {   // a boxed VArray value: component layout not traced in M1
        if ((cjw_ti_flag(ti) & CJW_FLAG_HAS_REF_FIELD_BIT) != 0) { Untraceable("tracing a boxed VArray with references", ti); }
        return;
    }
    if (kind == CJW_KIND_WEAKREF && !g_verify) {
        if (g_nWeakRefs == g_capWeakRefs) {
            g_capWeakRefs = g_capWeakRefs ? g_capWeakRefs * 2 : 64;
            g_weakRefs = (void**)XRealloc(g_weakRefs, g_capWeakRefs * sizeof(*g_weakRefs));
        }
        g_weakRefs[g_nWeakRefs++] = ref;
    }
    if ((cjw_ti_flag(ti) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0) {
        if (g_verify) { ProbeUnmarked(NULL, obj + CJW_OBJECT_HEADER_SIZE, objBytes - CJW_OBJECT_HEADER_SIZE); }
        return;
    }
    const CjwGCTib* gctib = EnsureGCTib(ti, 0);
    if (gctib == NULL) {
        Untraceable("tracing an object whose TypeInfo has reference fields but no GC tib (and no derivable runtime "
                    "field layout)", ti);
        return;
    }
    bool skipWeakReferent = (kind == CJW_KIND_WEAKREF) && !g_verify;
    VisitGCTibEx(gctib, obj + CJW_OBJECT_HEADER_SIZE, objBytes - CJW_OBJECT_HEADER_SIZE, ref, skipWeakReferent);
    if (g_verify) {
        ProbeUnmarked(gctib, obj + CJW_OBJECT_HEADER_SIZE, objBytes - CJW_OBJECT_HEADER_SIZE);
        if (g_verifyVerbose >= 2) { DumpTib(ti, gctib); }
    }
}

// A shadow-frame word (slot or range byte window): NULL, a non-heap address, or
// any address inside the heap. Interpreted conservatively by address: marks the
// live allocation unit containing it (I-SLACK makes a one-past address belong to
// its own unit); free cells, free blocks and a small block's unused tail hold no
// object and are ignored (stale stack words).
static void MarkFrameWord(void* v)
{
    uintptr_t a = (uintptr_t)v;
    CjwChunk* c = FindChunk(a);
    if (c == NULL) { return; }
    uint32_t b = BlockOf(c, a);
    if (c->blocks[b].kind == BK_LARGE_CONT) { b -= c->blocks[b].run; }
    const CjwBlock* blk = &c->blocks[b];
    uintptr_t start = BlockAddr(c, b);
    if (blk->kind == BK_SMALL) {
        uint32_t cell = kClassBytes[blk->cls];
        uint32_t k = ((a - start) * kClassDivMagic[blk->cls]) >> 24;
        if (k >= g_classCells[blk->cls]) { return; }
        start += (uintptr_t)k * cell;
    } else if (blk->kind != BK_LARGE_HEAD) {
        return;
    }
    size_t g = GranuleOf(c, start);
    if (TestBit(c->allocBits, g)) { MarkRefInChunk(c, start, g); }
}

static void MarkChain(CjwRootFrame* top)
{
    size_t frames = 0;
    for (CjwRootFrame* f = top; f != NULL; f = f->prev) {
        // I-FRAME diagnostics: frames live on the wasm stack (not the heap), the
        // chain ascends strictly in stack address and every length is bounded.
        if (FindChunk((uintptr_t)f) != NULL) { GcIntegrity("root frame %p lies inside the managed heap", (void*)f); }
        if (++frames > (1u << 24)) { GcIntegrity("shadow root stack longer than 2^24 frames (cycle?)"); }
        if (f->prev != NULL && (uintptr_t)f->prev <= (uintptr_t)f) {
            GcIntegrity("root frame %p is not below its caller frame %p", (void*)f, (void*)f->prev);
        }
        if (f->nslots > (1u << 20)) { GcIntegrity("root frame %p claims %u slots", (void*)f, f->nslots); }
        for (uint32_t i = 0; i < f->nslots; ++i) { MarkFrameWord(f->slots[i]); }
        const CjwFrameRanges* r = f->ranges;
        if (r == NULL) { continue; }
        if (FindChunk((uintptr_t)r) != NULL) { GcIntegrity("frame range table %p lies inside the managed heap", (const void*)r); }
        if (r->nranges > (1u << 16)) { GcIntegrity("root frame %p claims %u stack ranges", (void*)f, r->nranges); }
        for (uint32_t k = 0; k < r->nranges; ++k) {
            const uint8_t* start = r->ranges[k].start;
            if (FindChunk((uintptr_t)start) != NULL) { GcIntegrity("frame range %p lies inside the managed heap", (const void*)start); }
            if (r->ranges[k].bytes > (1u << 26)) { GcIntegrity("frame range %p claims %u bytes", (const void*)start, r->ranges[k].bytes); }
            // Stack-backed aggregates may be packed or written through a
            // borrowed address. Read full pointer representations, including
            // unaligned ones, without crossing the allocation boundary.
            for (size_t end = sizeof(void*); end <= r->ranges[k].bytes; ++end) {
                void* word;
                const void* slot = start + end - sizeof(word);
                memcpy(&word, slot, sizeof(word));
                if ((uintptr_t)word >= g_heapMinAddr && (uintptr_t)word < g_heapMaxAddr) {
                    MarkFrameWord(word);
                }
            }
        }
    }
}

static void MarkStrongRoot(void* value, const void* slot)
{
    MarkRef(value, "runtime root", slot);
}

static void MarkRoots(void)
{
    // Each JSPI fiber stays registered, with its own parked slot and exception.
    // Calls on the original, unswitched host stack use a separate saved chain.
    cjw_trace_contexts(MarkChain, MarkStrongRoot);
    cjw_trace_suspended(MarkChain, MarkStrongRoot);
    cjw_trace_handles(MarkStrongRoot);
    for (size_t t = 0; t < g_ntables; ++t) {
        for (size_t i = 0; i < g_tables[t].count; ++i) {
            void** slot = g_tables[t].entries[i];
            MarkRef(*slot, "static root table slot", slot);
        }
    }
    for (size_t r = 0; r < g_ninternal; ++r) { MarkRef(*g_internal[r], "internal root slot", g_internal[r]); }
    size_t npending = atomic_load_explicit(&g_npending, memory_order_relaxed);
    for (size_t p = g_pendingHead; p < npending; ++p) {
        MarkRef(g_pendingFinalizers[p], "pending finalizer", &g_pendingFinalizers[p]);
    }
}

static void DrainMarkStack(void)
{
    while (g_markSp > 0) {
        CjwMarkEntry entry = g_markStack[--g_markSp];
        TraceObject(entry.ref, entry.bytes);
    }
}

// ---------------------------------------------------------------------------
// Payload access during sweep is confined to the diagnostic poison mode.
static void PoisonDeadCells(const CjwChunk* c, uint32_t b)
{
    uint32_t cell = kClassBytes[c->blocks[b].cls];
    for (uint32_t i = 0; i < CJW_BITMAP_WORDS; ++i) {
        uint32_t w = b * CJW_BITMAP_WORDS + i;
        uint64_t dead = c->allocBits[w] & ~c->markBits[w];
        while (dead) {
            uint32_t g = i * 64 + (uint32_t)__builtin_ctzll(dead);
            memset((void*)(BlockAddr(c, b) + g * CJW_GRANULE), CJW_POISON, cell);
            dead &= dead - 1;
        }
    }
}

static size_t Sweep(void)
{
#ifndef __wasm_atomics__
    memset(g_cursors, 0, sizeof(g_cursors));
#endif
    memset(g_partialBlocks, 0, sizeof(g_partialBlocks));
    for (CjwChunk* c = g_chunks; c; c = c->next) {
        uint32_t released = 0;
        for (uint32_t b = 0; b < c->nblocks; ++b) {
            CjwBlock* blk = &c->blocks[b];
            if (blk->kind == BK_SMALL) {
                if (g_poison && blk->used != blk->markCount) { PoisonDeadCells(c, b); }
                blk->used = blk->markCount;
                blk->markCount = 0;
                if (!blk->used) {
                    blk->kind = BK_FREE;
                    ++released;
                    continue;
                }
                if (blk->used < g_classCells[blk->cls]) { LinkPartial(blk); }
            } else if (blk->kind == BK_LARGE_HEAD) {
                if (!blk->markCount) {
                    uint32_t n = blk->run;
                    if (g_poison) { memset((void*)BlockAddr(c, b), CJW_POISON, n * CJW_BLOCK_BYTES); }
                    for (uint32_t i = 0; i < n; ++i) { blk[i].kind = BK_FREE; }
                    released += n;
                    b += n - 1;
                    continue;
                }
                blk->markCount = 0;
            }
            if (released) {
                ReleaseRun(blk - released, released);
                released = 0;
            }
        }
        if (released) { ReleaseRun(c->blocks + c->nblocks - released, released); }
        uint64_t* old = c->allocBits;
        c->allocBits = c->markBits;
        c->markBits = old;
        memset(old, 0, c->nblocks * CJW_BITMAP_WORDS * sizeof(*old));
    }
    return g_stats.liveBytes - g_stats.lastMarkedBytes;
}

// ---------------------------------------------------------------------------
// Collection
static void UpdateThreshold(void)
{
    if (g_fixedThreshold) { return; }
    if (!g_gogc) {
        g_autoThreshold = 0;
        return;
    }
    uint64_t target = (uint64_t)g_stats.liveBytes * g_gogc / 100;
    if (target < CJW_GC_DEFAULT_AUTO_THRESHOLD) { target = CJW_GC_DEFAULT_AUTO_THRESHOLD; }
    g_autoThreshold = target > SIZE_MAX ? SIZE_MAX : (size_t)target;
}

static bool EnvEnabled(const char* name)
{
    const char* s = getenv(name);
    return s && s[0] == '1';
}

void cjw_gc_enable(void)
{
    CJW_HEAP_GUARD();
    g_gcEvery = EnvEnabled("CJ_WASM_GC_EVERY");
    g_poison = EnvEnabled("CJ_WASM_GC_POISON") || EnvEnabled("CJ_WASM_HEAP_REDZONE");
    if (!g_collecting) {
        const char* value = getenv("CJ_WASM_GOGC");
        if (value && !strcmp(value, "off")) {
            g_gogc = 0;
        } else if (value && *value >= '0' && *value <= '9') {
            uint64_t percent = 0;
            while (*value >= '0' && *value <= '9' && percent <= UINT32_MAX) {
                percent = percent * 10 + (*value++ - '0');
            }
            if (!*value && percent <= UINT32_MAX) { g_gogc = (uint32_t)percent; }
        }
        if (!g_fixedThreshold && !g_gogc) { g_autoThreshold = 0; }
    }
    g_collecting = 1;
}

int cjw_gc_enabled(void)
{
    CJW_HEAP_GUARD();
    return g_collecting;
}
void cjw_gc_set_auto_threshold(size_t bytes)
{
    CJW_HEAP_GUARD();
    g_fixedThreshold = 1;
    g_autoThreshold = bytes;
}
void cjw_gc_set_hook(CjwGcHook hook, void* arg)
{
    CJW_HEAP_GUARD();
    g_hook = hook;
    g_hookArg = arg;
}

static void RedzonesAfterCollect(void);

static void ClearWeakRefs(void)
{
    for (size_t i = 0; i < g_nWeakRefs; ++i) {
        uint8_t* w = (uint8_t*)g_weakRefs[i];
        void** slot = (void**)(w + CJW_OBJECT_HEADER_SIZE);
        void* referent = *slot;
        if (referent == NULL) { continue; }
        uintptr_t a = (uintptr_t)referent;
        CjwChunk* c = FindChunk(a);
        if (c == NULL) { continue; }
        size_t g = GranuleOf(c, a);
        if ((a & (CJW_GRANULE - 1)) != 0 || !TestBit(c->allocBits, g)) {
            GcIntegrity("weak reference %p holds %p, which points into the managed heap but not at the start of a live object",
                        (void*)w, referent);
        }
        if (!TestBit(c->markBits, g)) {
            *slot = NULL;
        }
    }
    g_nWeakRefs = 0;
}

// ---------------------------------------------------------------------------
// Finalizers. The registry holds its objects weakly. An object found unreachable moves to the pending
// queue, which is a root, so its ~init() runs once even if it makes the object reachable again.

void* cjw_finalizer_of(const void* obj)
{
    if (obj == NULL) { return NULL; }
    const uint8_t* ti = (const uint8_t*)cjw_obj_ti(obj);
    if (!(cjw_ti_flag(ti) & CJW_FLAG_HAS_FINALIZER_BIT)) { return NULL; }
    // TypeInfo::GetFinalizeMethod: an instantiated generic keeps the pointer in its TypeTemplate.
    const uint8_t* source = *(const uint8_t* const*)(ti + CJW_TI_SOURCE_GENERIC_OFFSET);
    if (ti[CJW_TI_TYPEARGNUM_OFFSET] == 0) { return (void*)source; }
    return source ? *(void* const*)(source + CJW_TT_FINALIZER_OFFSET) : NULL;
}

void cjw_finalizer_register(void* obj)
{
    if (obj == NULL || cjw_finalizer_of(obj) == NULL) { return; }
    CJW_HEAP_GUARD();
    for (size_t i = 0; i < g_nfinalizers; ++i) {
        if (g_finalizers[i] == obj) { return; }
    }
    if (g_nfinalizers == g_capFinalizers) {
        size_t cap = g_capFinalizers ? g_capFinalizers * 2 : 64;
        g_finalizers = (void**)XRealloc(g_finalizers, cap * sizeof(void*));
        g_capFinalizers = cap;
    }
    // Reserve the queue entry now: a collection must not allocate.
    size_t need = atomic_load_explicit(&g_npending, memory_order_relaxed) + g_nfinalizers + 1;
    if (need > g_capPending) {
        size_t cap = g_capPending ? g_capPending * 2 : 64;
        while (cap < need) { cap *= 2; }
        g_pendingFinalizers = (void**)XRealloc(g_pendingFinalizers, cap * sizeof(void*));
        g_capPending = cap;
    }
    g_finalizers[g_nfinalizers++] = obj;
}

static void SelectFinalizable(void)
{
    size_t kept = 0;
    size_t pending = atomic_load_explicit(&g_npending, memory_order_relaxed);
    for (size_t i = 0; i < g_nfinalizers; ++i) {
        void* obj = g_finalizers[i];
        CjwChunk* c = FindChunk((uintptr_t)obj);
        if (c == NULL || TestBit(c->markBits, GranuleOf(c, (uintptr_t)obj))) {
            g_finalizers[kept++] = obj;
            continue;
        }
        // The caller traces after this loop, so objects reachable only from each other are all selected.
        g_pendingFinalizers[pending++] = obj;
        MarkRef(obj, "unreachable finalizable object", &g_finalizers[i]);
    }
    atomic_store_explicit(&g_npending, pending, memory_order_release);
    g_nfinalizers = kept;
}

typedef struct { void* obj; void (*finalize)(void*, const void*); } FinalizeCall;

static void InvokeFinalize(void* data)
{
    const FinalizeCall* call = (const FinalizeCall*)data;
    call->finalize(call->obj, cjw_obj_ti(call->obj));
}

void cjw_finalizer_invoke(void* obj)
{
    void* method = cjw_finalizer_of(obj);
    if (method == NULL) { GcIntegrity("finalizing %p, whose type has no finalizer", obj); }
    FinalizeCall call = { obj, (void (*)(void*, const void*))method };
    InvokeFinalize(&call);
}

// Reentrant and concurrent drains return immediately. The active drainer
// releases the queue when empty or when its worker enters an exclusive scope.
void cjw_finalizers_drain(void)
{
    if (atomic_load_explicit(&g_npending, memory_order_acquire) == 0 || cjw_gc_in_progress() || cjw_heap_locked()) {
        return;
    }
    CjwExecContext* ctx = cjw_context();
    if (cjw_in_exclusive_scope()) { return; }
#ifdef __wasm_atomics__
    if (!ctx->activeDepth) { return; }
#endif
    // The interrupted code may be unwinding; its exception and the running object stay rooted here.
    struct { CjwRootFrame* prev; const CjwFrameRanges* ranges; uint32_t nslots; void* obj; void* inFlight; } frame =
        { __cj_root_top, NULL, 2, NULL, ctx->inFlightException };
    __cj_root_top = (CjwRootFrame*)&frame;
    {
        CJW_HEAP_GUARD();
        size_t n = atomic_load_explicit(&g_npending, memory_order_relaxed);
        if (g_draining || g_pendingHead >= n) {
            __cj_root_top = frame.prev;
            return;
        }
        g_draining = 1;
        frame.obj = g_pendingFinalizers[g_pendingHead++];
    }
    for (;;) {
        FinalizeCall call = { frame.obj, (void (*)(void*, const void*))cjw_finalizer_of(frame.obj) };
        ctx->inFlightException = NULL;
        if (!cjw_call_catching(InvokeFinalize, &call)) { __cj_root_top = (CjwRootFrame*)&frame; }
        frame.obj = NULL;
        bool done = false;
        {
            CJW_HEAP_GUARD();
            size_t n = atomic_load_explicit(&g_npending, memory_order_relaxed);
            // A finalizer can reenter JS and leave a new exclusive fiber suspended.
            if (g_pendingHead < n && !cjw_in_exclusive_scope()) {
                if (g_pendingHead >= 64 && g_pendingHead * 2 >= n) {
                    size_t rest = n - g_pendingHead;
                    memmove(g_pendingFinalizers, g_pendingFinalizers + g_pendingHead, rest * sizeof(void*));
                    g_pendingHead = 0;
                    atomic_store_explicit(&g_npending, rest, memory_order_release);
                }
                frame.obj = g_pendingFinalizers[g_pendingHead++];
            } else {
                if (g_pendingHead >= n) {
                    g_pendingHead = 0;
                    atomic_store_explicit(&g_npending, 0, memory_order_release);
                }
                g_draining = 0;
                done = true;
            }
        }
        if (done) { break; }
    }
    ctx->inFlightException = frame.inFlight;
    __cj_root_top = frame.prev;
}

size_t cjw_gc_collect(void)
{
    size_t freed = Collect();
    cjw_finalizers_drain();
    return freed;
}

static size_t Collect(void)
{
    CJW_HEAP_GUARD();
    if (!g_collecting) { return 0; }   // before CJ_MRT_CjRuntimeStart: nothing collects (I-BOOT)
    if (atomic_load_explicit(&g_inGc, memory_order_acquire)) { GcIntegrity("re-entrant collection"); }
    cjw_world_stop();
    atomic_store_explicit(&g_inGc, 1, memory_order_release);
    struct timespec gcStart, gcEnd;
    int hasStart = clock_gettime(CLOCK_MONOTONIC, &gcStart) == 0;
    g_gcMemEnd = (uint64_t)__builtin_wasm_memory_size(0) * CJW_WASM_PAGE;
    if (g_hook != NULL) { g_hook(CJW_GC_PHASE_BEGIN, &g_stats, g_hookArg); }
    g_stats.lastMarkedObjects = 0;
    g_stats.lastMarkedBytes = 0;
    g_markSp = 0;
    g_nWeakRefs = 0;
    MarkRoots();
    DrainMarkStack();
    // Clear weak references to objects not strongly reachable before finalizer resurrection
    // (mirrors ZGC ReferenceProcessor: weak refs do not observe finalizer-only reachability).
    ClearWeakRefs();
    SelectFinalizable();
    DrainMarkStack();
    // Clear any weak references discovered inside the resurrected finalizer subgraphs before sweep.
    ClearWeakRefs();
    size_t freed = Sweep();
    g_stats.liveBytes -= freed;
    g_stats.freedBytesTotal += freed;
    g_stats.lastFreedBytes = freed;
    g_stats.collections++;
    if (hasStart && clock_gettime(CLOCK_MONOTONIC, &gcEnd) == 0) {
        int64_t deltaNs = ((int64_t)gcEnd.tv_sec - (int64_t)gcStart.tv_sec) * 1000000000LL +
                          ((int64_t)gcEnd.tv_nsec - (int64_t)gcStart.tv_nsec);
        if (deltaNs > 0) { g_stats.gcTimeUs += (uint64_t)(deltaNs / 1000LL); }
    }
    g_sinceGc = 0;
    g_growFirst = g_stats.liveBytes > g_stats.heapBytes / 2;
    UpdateThreshold();
    RedzonesAfterCollect();   // drop records of reclaimed objects before their cells can be reused
    if (g_hook != NULL) { g_hook(CJW_GC_PHASE_END, &g_stats, g_hookArg); }
    atomic_store_explicit(&g_inGc, 0, memory_order_release);
    cjw_world_resume();
    return freed;
}

int cjw_gc_in_progress(void) { return atomic_load_explicit(&g_inGc, memory_order_acquire); }

void cjw_gc_get_stats(CjwGcStats* out)
{
    CJW_HEAP_GUARD();
#ifdef __wasm_atomics__
    bool inGc = atomic_load_explicit(&g_inGc, memory_order_acquire) != 0;
    if (!inGc) { cjw_world_stop(); }
#endif
    *out = g_stats;
#ifdef __wasm_atomics__
    if (!inGc) { cjw_world_resume(); }
#endif
}

void cjw_gc_verify_heap(CjwHeapVerifyStats* out)
{
    CJW_HEAP_GUARD();
    if (atomic_load_explicit(&g_inGc, memory_order_acquire)) { GcIntegrity("heap verification during a collection"); }
    cjw_world_stop();
    atomic_store_explicit(&g_inGc, 1, memory_order_release);
    g_gcMemEnd = (uint64_t)__builtin_wasm_memory_size(0) * CJW_WASM_PAGE;
    g_verify = 1;
    memset(&g_vstats, 0, sizeof(g_vstats));
    for (CjwChunk* c = g_chunks; c; c = c->next) {
        for (uint32_t b = 0; b < c->nblocks; ++b) {
            CjwBlock* blk = &c->blocks[b];
            uintptr_t start = BlockAddr(c, b);
            if (blk->kind == BK_SMALL) {
                uint32_t cell = kClassBytes[blk->cls];
                for (uint32_t i = 0; i < CJW_BLOCK_BYTES / cell; ++i) {
                    uintptr_t a = start + (uintptr_t)i * cell;
                    if (!TestBit(c->allocBits, GranuleOf(c, a))) { continue; }
                    g_vstats.objects++;
                    TraceObject((void*)a, cell);
                }
            } else if (blk->kind == BK_LARGE_HEAD && TestBit(c->allocBits, GranuleOf(c, start))) {
                g_vstats.objects++;
                TraceObject((void*)start, blk->run * CJW_BLOCK_BYTES);
            }
        }
    }
    g_verify = 0;
    atomic_store_explicit(&g_inGc, 0, memory_order_release);
    cjw_world_resume();
    *out = g_vstats;
}

// ---------------------------------------------------------------------------
// M0 collector boundary (CjWasmRuntime.h): every managed allocation of the
// runtime entry points goes through cjw_alloc.
static _Atomic bool g_diagnosticsReady;
static void PrintStatsAtExit(void)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    cjw_diag("cangjie wasm32 runtime: gc stats: heap=%zu live=%zu allocated=%zu freed=%zu collections=%u chunks=%u "
            "collecting=%d\n",
            stats.heapBytes, stats.liveBytes, stats.allocatedBytesTotal, stats.freedBytesTotal,
            stats.collections, stats.chunks, g_collecting);
}

static void VerifyAtExit(void)
{
    CJW_HEAP_GUARD();
    CjwHeapVerifyStats v;
    cjw_gc_verify_heap(&v);
    cjw_diag("cangjie wasm32 runtime: gc verify: objects=%zu heap_refs=%zu nonheap_refs=%zu untraceable=%zu "
            "derived_tibs=%u unmarked_heap_words=%zu internal_roots=%zu static_tables=%zu\n",
            v.objects, v.heapRefs, v.nonHeapRefs, v.untraceable, g_stats.derivedGCTibs, v.unmarkedHeapWords,
            g_ninternal, g_ntables);
}

// Diagnostic redzones (CJ_WASM_HEAP_REDZONE=1): every cjw_alloc request gets 16 extra bytes and the
// unused tail of its cell is filled with a pattern; before each allocation and at exit every live
// object's tail is checked, so a write past the requested size names the object instead of silently
// corrupting a neighbour. Debug only: O(objects) per allocation.
#define CJW_RZ_BYTES 16u
#define CJW_RZ_FILL 0xC5
typedef struct { uint8_t* p; uint32_t size; uint32_t cell; } CjwRedzone;
static int g_redzone = 0;
static CjwRedzone* g_rz = NULL;
static size_t g_nrz = 0, g_caprz = 0;

static void CheckRedzones(void)
{
    size_t keep = 0;
    for (size_t i = 0; i < g_nrz; ++i) {
        CjwRedzone* r = &g_rz[i];
        if (!cjw_heap_is_object(r->p)) { continue; }   // reclaimed: drop the record
        for (uint32_t k = r->size; k < r->cell; ++k) {
            if (r->p[k] != CJW_RZ_FILL) {
                const uint8_t* ti = cjw_obj_ti(r->p);
                uintptr_t memEnd = (uintptr_t)__builtin_wasm_memory_size(0) * CJW_WASM_PAGE;
                const char* name = (ti != NULL && (uintptr_t)ti < memEnd) ? *(const char* const*)ti : NULL;
                GcIntegrity("redzone of object %p (TypeInfo %p %s, requested %u bytes) overwritten at +%u "
                            "(byte %#x)", (void*)r->p, (const void*)ti, name ? name : "?", r->size, k, r->p[k]);
            }
        }
        g_rz[keep++] = *r;
    }
    g_nrz = keep;
}

static void RedzonesAtExit(void)
{
    CJW_HEAP_GUARD();
    CheckRedzones();
}
static void RedzonesAfterCollect(void)
{
    if (g_redzone) { CheckRedzones(); }   // reclaimed objects fail cjw_heap_is_object and are dropped here
}

static void InitDiagnostics(void)
{
    CJW_HEAP_GUARD();
    if (g_diagnosticsReady) { return; }
    const char* s = getenv("CJ_WASM_GC_STATS");
    if (s != NULL && s[0] == '1') { atexit(PrintStatsAtExit); }
    const char* rz = getenv("CJ_WASM_HEAP_REDZONE");
    if (rz != NULL && rz[0] == '1') {
        g_redzone = 1;
        atexit(RedzonesAtExit);
    }
    const char* v = getenv("CJ_WASM_GC_VERIFY");
    if (v != NULL && v[0] >= '1' && v[0] <= '3') {
        g_verifyVerbose = v[0] - '1';   // 1: counts, 2: +names of derived/untraceable, 3: +every tib
        atexit(VerifyAtExit);
    }
    g_diagnosticsReady = true;
}

void* cjw_alloc(size_t size, size_t align)
{
    if (align > CJW_GRANULE) { cjw_unsupported("managed allocation aligned above 8 bytes", CJW_RC_UNSUPPORTED); }
    if (!g_diagnosticsReady) { InitDiagnostics(); }
    // Finalizers left by an allocation's collection run here, before this allocation has a cell.
    cjw_finalizers_drain();
    if (!g_redzone) { return cjw_heap_alloc(size); }
    CJW_HEAP_GUARD();
    if (size > SIZE_MAX - CJW_RZ_BYTES) { OutOfMemory(size); }
    CheckRedzones();
    uint8_t* p = (uint8_t*)cjw_heap_alloc(size + CJW_RZ_BYTES);
    uint32_t cell = (uint32_t)cjw_heap_object_bytes(p);
    memset(p + size, CJW_RZ_FILL, cell - size);
    if (g_nrz == g_caprz) {
        g_caprz = g_caprz ? g_caprz * 2 : 256;
        g_rz = (CjwRedzone*)XRealloc(g_rz, g_caprz * sizeof(CjwRedzone));
    }
    g_rz[g_nrz++] = (CjwRedzone){ p, (uint32_t)size, cell };
    return p;
}

void cjw_collect(void) { (void)cjw_gc_collect(); }

size_t cjw_arena_bytes(void)
{
    CjwGcStats stats;
    cjw_gc_get_stats(&stats);
    return stats.liveBytes;
}
