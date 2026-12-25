// Pure-Cangjie Wasm32 Managed Heap & Segregated Size-Class Allocator
// Direct port of runtime/src/wasm/{CjWasmHeap.c, CjWasmHeap.h, CjWasmObjectModel.h, CjWasmRuntime.c}.
//
// Zero-Allocation Bootstrap Invariant:
//   Every runtime function in this file is annotated @NoHeapAlloc @NoStackGrow @OverflowWrapping.
//   All guest addresses are 32-bit Wasm linear memory offsets (UInt32 = WasmPtr), matching the
//   exact wasm32 ABI (8-byte object header, 16-byte array header, 4-byte reference slots,
//   4 KiB blocks, 64 KiB Wasm pages, 29 segregated size classes, 4-level run bitmap tree).
package rt_wasm

// This package's initializer assigns every global below. The C shim runs it before the
// image allocates (cjw_selfhost_prepare) and aborts if the heap is ever set up again.
// Pointers are kept as addresses (see the p_* views).

// ---- Minimal libc / linear-memory primitives (zero Cangjie heap allocation) ----
@FastNative
foreign func calloc(nmemb: UIntNative, size: UIntNative): CPointer<Unit>
@FastNative
foreign func realloc(ptr: CPointer<Unit>, size: UIntNative): CPointer<Unit>
@FastNative
foreign func free(ptr: CPointer<Unit>): Unit
@FastNative
foreign func memset(s: CPointer<Unit>, c: Int32, n: UIntNative): CPointer<Unit>
@FastNative
foreign func memmove(dst: CPointer<Unit>, src: CPointer<Unit>, n: UIntNative): CPointer<Unit>
@FastNative
foreign func _exit(status: Int32): Unit

// Host seam implemented by CjWasmSelfhostShim.c.
foreign func cjw_selfhost_fail(errCode: UInt32, exitCode: Int32): Unit
foreign func cjw_selfhost_heap_ready(): Unit
foreign func cjw_selfhost_memory_grow(pages: UInt32): UInt32
foreign func cjw_selfhost_memory_size(): UInt32
foreign func cjw_selfhost_env(which: UInt32): UInt32
foreign func cjw_selfhost_now_us(): UInt64
foreign func cjw_selfhost_invoke_finalizer(obj: UInt32, method: UInt32): Unit
foreign func cjw_selfhost_gc_hook(phase: Int32): Unit
foreign func cjw_selfhost_alloc_redzone(size: UInt32): UInt32

// Implemented by CjWasmThreads.c, CjWasmJspi.c and CjWasmHandles.c.
foreign func cjw_in_exclusive_scope(): Bool
foreign func cjw_context(): CPointer<Unit>
foreign func cjw_trace_contexts(chain: CFunc<(UInt32) -> Unit>, root: CFunc<(UInt32, UInt32) -> Unit>): Unit
foreign func cjw_trace_suspended(chain: CFunc<(UInt32) -> Unit>, root: CFunc<(UInt32, UInt32) -> Unit>): Unit
foreign func cjw_trace_handles(root: CFunc<(UInt32, UInt32) -> Unit>): Unit

public const CJW_WASM_PAGE: UInt32 = 65536u32
public const CJW_BLOCK_SHIFT: UInt32 = 12u32
public const CJW_BLOCK_BYTES: UInt32 = 4096u32        // 1 << 12
public const CJW_GRANULE_SHIFT: UInt32 = 3u32
public const CJW_GRANULE: UInt32 = 8u32               // 1 << 3
public const CJW_GRANULES_PER_BLOCK: UInt32 = 512u32  // 4096 >> 3
public const CJW_BITMAP_WORDS: UInt32 = 8u32          // 512 / 64
public const CJW_CHUNK_BYTES: UInt32 = 1048576u32     // 1 << 20 = 16 wasm pages = 256 blocks
public const CJW_SMALL_MAX: UInt32 = 2048u32
public const CJW_NCLASSES: UInt32 = 29u32
public const CJW_POISON: UInt8 = 0xDBu8
public const CJW_PAGE_DIR_LEN: UInt32 = 65536u32      // 1 << 16 pages cover 4 GiB wasm32 space

// Block kinds (CjWasmHeap.c:23)
public const BK_FREE: UInt8 = 0u8
public const BK_SMALL: UInt8 = 1u8
public const BK_LARGE_HEAD: UInt8 = 2u8
public const BK_LARGE_CONT: UInt8 = 3u8
public const BK_FLAG_FRESH: UInt8 = 1u8

// Object & Array headers (CjWasmRuntime.h:14-16, CjWasmObjectModel.h:9-10)
public const CJW_OBJECT_HEADER_SIZE: UInt32 = 8u32
public const CJW_ARRAY_LENGTH_OFFSET: UInt32 = 8u32
public const CJW_ARRAY_HEADER_SIZE: UInt32 = 16u32

// TypeInfo / TypeTemplate 32-bit offsets (CjWasmRuntime.h:52-57, CjWasmObjectModel.h:12-24)
public const CJW_TI_KIND_OFFSET: UInt32 = 4u32
public const CJW_TI_FLAG_OFFSET: UInt32 = 5u32
public const CJW_TI_FIELDNUM_OFFSET: UInt32 = 6u32
public const CJW_TI_SIZE_OFFSET: UInt32 = 8u32
public const CJW_TI_GCTIB_OFFSET: UInt32 = 12u32
public const CJW_TI_TYPEARGNUM_OFFSET: UInt32 = 21u32
public const CJW_TI_OFFSETS_OFFSET: UInt32 = 24u32
public const CJW_TI_SOURCE_GENERIC_OFFSET: UInt32 = 28u32
public const CJW_TI_FIELDS_OFFSET: UInt32 = 36u32
public const CJW_TI_SUPER_OFFSET: UInt32 = 40u32
public const CJW_TI_STRUCT_SIZE: UInt32 = 56u32
public const CJW_TT_FINALIZER_OFFSET: UInt32 = 20u32
public const CJW_TT_STRUCT_SIZE: UInt32 = 36u32

// TypeInfo flags (CjWasmObjectModel.h:23-24, runtime/src/ObjectModel/Flags.h:58)
public const CJW_FLAG_HAS_REF_FIELD_BIT: UInt8 = 0x1u8
public const CJW_FLAG_HAS_FINALIZER_BIT: UInt8 = 0x2u8

// TypeKind values (CjWasmObjectModel.h:27-36, CjWasmRuntime.h:58-59)
public const CJW_KIND_CLASS: Int8 = -128i8
public const CJW_KIND_INTERFACE: Int8 = -127i8
public const CJW_KIND_RAWARRAY: Int8 = -126i8
public const CJW_KIND_WEAKREF: Int8 = -123i8
public const CJW_KIND_GENERIC_TI: Int8 = -1i8
public const CJW_KIND_GENERIC_CUSTOM: Int8 = -2i8
public const CJW_KIND_NOTHING: Int8 = 0i8
public const CJW_KIND_UNIT: Int8 = 1i8
public const CJW_KIND_VARRAY: Int8 = 20i8
public const CJW_KIND_TUPLE: Int8 = 21i8
public const CJW_KIND_STRUCT: Int8 = 22i8
public const CJW_KIND_ENUM: Int8 = 23i8

// GCTib 32-bit slot stride (CjWasmObjectModel.h:47)
public const CJW_GCTIB_SLOT_BYTES: UInt32 = 4u32

// Policy & exit codes (CjWasmHeap.h:109, 175; CjWasmRuntime.h:46-50)
public const CJW_GC_DEFAULT_AUTO_THRESHOLD: UInt32 = 8388608u32 // 8 << 20
public const CJW_RC_UNSUPPORTED: Int32 = 135i32
public const CJW_RC_GC_INTEGRITY: Int32 = 139i32

// Error codes recorded when g_abortOnError == 0 (for negative testing without exiting process)
public const CJW_ERR_NONE: UInt32 = 0u32
public const CJW_ERR_OOM: UInt32 = 1u32
public const CJW_ERR_INTEGRITY: UInt32 = 2u32
public const CJW_ERR_UNSUPPORTED: UInt32 = 3u32

// ---- Metadata Structs (off-heap C structs, matching CjWasmHeap.c:29-48, CjWasmSync.h:12-19) ----
@C
public struct CjwBlock {
    public var chunk: CPointer<CjwChunk> = CPointer<CjwChunk>()
    public var next: CPointer<CjwBlock> = CPointer<CjwBlock>()
    public var prev: CPointer<CjwBlock> = CPointer<CjwBlock>()
    public var run: UInt32 = 0u32
    public var used: UInt16 = 0u16
    public var markCount: UInt16 = 0u16
    public var kind: UInt8 = 0u8
    public var cls: UInt8 = 0u8
    public var flags: UInt8 = 0u8
    public var pad: UInt8 = 0u8
}

@C
public struct CjwChunk {
    public var next: CPointer<CjwChunk> = CPointer<CjwChunk>()
    public var base: UInt32 = 0u32
    public var nblocks: UInt32 = 0u32
    public var allocBits: CPointer<UInt64> = CPointer<UInt64>()
    public var markBits: CPointer<UInt64> = CPointer<UInt64>()
    public var blocks: CPointer<CjwBlock> = CPointer<CjwBlock>()
}

// The allocation fast path reads single fields by index (CUR_*), because a CPointer read copies the
// whole struct. The offsets of CjwBlock, CjwChunk and CjwAllocCursor below are the wasm32 ones.
@C
public struct CjwAllocCursor {
    public var freeCache: UInt64 = 0u64                            // free cells left in the current word
    public var wordMask: UInt64 = 0u64                             // cell starts of the current word
    public var wordPtr: CPointer<UInt64> = CPointer<UInt64>()      // allocation bits of the current word
    public var wordBase: CPointer<UInt8> = CPointer<UInt8>()       // address of bit 0 of the current word
    public var cell: UInt32 = 0u32                                 // bytes per cell, constant per class
    public var fresh: UInt32 = 0u32                                // the free cells are already zero
    public var block: CPointer<CjwBlock> = CPointer<CjwBlock>()
    public var bits: CPointer<UInt64> = CPointer<UInt64>()
    public var base: CPointer<UInt8> = CPointer<UInt8>()
    public var word: UInt32 = 0u32
}

// CjwAllocCursor fields as an index into 8-byte (CUR64_*) or 4-byte (CUR_*) elements.
const CUR64_FREE: Int64 = 0
const CUR64_MASK: Int64 = 1
const CUR_WORD_PTR: Int64 = 4
const CUR_WORD_BASE: Int64 = 5
const CUR_CELL: Int64 = 6
const CUR_FRESH: Int64 = 7
const CUR_BLOCK: Int64 = 8
const CUR_BITS: Int64 = 9
const CUR_BASE: Int64 = 10
const CUR_WORD: Int64 = 11

// CjwBlock fields as an index into 4-byte (BLK_*), 2-byte (BLK16_*) or 1-byte (BLK8_*) elements.
const BLK_CHUNK: Int64 = 0
const BLK_NEXT: Int64 = 1
const BLK_RUN: Int64 = 3
const BLK16_USED: Int64 = 8
const BLK16_MARK_COUNT: Int64 = 9
const BLK8_KIND: Int64 = 20
const BLK8_CLS: Int64 = 21
const BLK8_FLAGS: Int64 = 22

// CjwChunk fields as an index into 4-byte elements.
const CHK_BASE: Int64 = 1
const CHK_NBLOCKS: Int64 = 2
const CHK_ALLOC_BITS: Int64 = 3
const CHK_MARK_BITS: Int64 = 4
const CHK_BLOCKS: Int64 = 5

// ---- Heap Global State --------------------------------------------------------
// Always null: linear memory starts at address 0. A variable rather than a constant,
// because LLVM may treat an offset from a constant null pointer as null.
public var g_memBase: CPointer<UInt8> = CPointer<UInt8>()

public var g_heapInitialized: UInt8 = 0u8
public var g_abortOnError: UInt8 = 1u8
public var g_lastErrorCode: UInt32 = 0u32

public var g_chunks: UInt32 = 0u32
public var g_pageDir: UInt32 = 0u32
public var g_heapMinAddr: UInt32 = 0u32
public var g_heapMaxAddr: UInt64 = 0u64
public var g_gcMemEnd: UInt64 = 0u64

public var g_partialBlocks: UInt32 = 0u32
public var g_partialTails: UInt32 = 0u32
public var g_cursors: UInt32 = 0u32

// Class tables (allocated once at init; avoids VArray bounds-check exception emission under @NoHeapAlloc)
public var g_classBytes: UInt32 = 0u32        // [29]
public var g_granuleToClass: UInt32 = 0u32      // [257]
public var g_classDivMagic: UInt32 = 0u32     // [29]
public var g_classCellMask: UInt32 = 0u32     // [29 * 8]
public var g_classCells: UInt32 = 0u32        // [29]

// Typed copies of the tables on the hot paths: no g_memBase load per access.
public var g_granuleCursor: CPointer<CPointer<CjwAllocCursor>> = CPointer<CPointer<CjwAllocCursor>>() // [257]
public var g_hotPageDir: CPointer<CPointer<CjwChunk>> = CPointer<CPointer<CjwChunk>>()
public var g_hotClassBytes: CPointer<UInt16> = CPointer<UInt16>()

// Bytes the fast path may still allocate before allocSlow must run (CjWasmHeap.c:93-94). It is 0
// before the heap is set up, during a collection, and while finalizers wait to be drained.
// flushFastBytes moves g_fastBudget - g_fastRemain into the statistics.
public var g_fastBudget: UInt32 = 0u32
public var g_fastRemain: UInt32 = 0u32

// 4-level 5-bit free run directory (CjWasmHeap.c:270-275)
public var g_freeRuns: UInt32 = 0u32
public var g_runCapacity: UInt32 = 0u32
public var g_freeRunNonEmpty: UInt32 = 0u32
public var g_runBits: UInt32 = 0u32           // [32768]
public var g_groups: UInt32 = 0u32            // [1024]
public var g_superGroups: UInt32 = 0u32       // [32]

// GC control & stats shared across wasm_heap.cj / wasm_gc.cj
public var g_poison: UInt8 = 0u8
public var g_fixedThreshold: UInt8 = 0u8
public var g_gogc: UInt32 = 100u32
public var g_collecting: UInt8 = 0u8
public var g_gcEvery: UInt8 = 0u8
public var g_redzone: UInt8 = 0u8
public var g_growFirst: UInt8 = 0u8
public var g_inGc: UInt8 = 0u8
public var g_autoThreshold: UInt32 = 0u32 // set by cjwRuntimeInitTables
public var g_sinceGc: UInt64 = 0u64
public var g_stats_heapBytes: UInt64 = 0u64
public var g_stats_liveBytes: UInt64 = 0u64
public var g_stats_allocatedBytesTotal: UInt64 = 0u64
public var g_stats_freedBytesTotal: UInt64 = 0u64
public var g_stats_lastFreedBytes: UInt64 = 0u64
public var g_stats_lastMarkedObjects: UInt64 = 0u64
public var g_stats_lastMarkedBytes: UInt64 = 0u64
public var g_stats_nonHeapRefsSeen: UInt64 = 0u64
public var g_stats_collections: UInt32 = 0u32
public var g_stats_chunks: UInt32 = 0u32
public var g_stats_derivedGCTibs: UInt32 = 0u32

// ---- Zero-Allocation Error Handling -------------------------------------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwFail(errCode: UInt32, exitCode: Int32): Unit {
    g_lastErrorCode = errCode
    if (g_abortOnError != 0u8) {
        unsafe {
            cjw_selfhost_fail(errCode, exitCode)
            _exit(exitCode)
        }
    }
}

// ---- Bit Utilities ----
// LLVM turns a shift-left-until-zero loop into one i32.ctz / i64.ctz instruction.
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func ctz32(x: UInt32): UInt32 {
    if (x == 0u32) { return 32u32 }
    var v = x << 1
    var n: UInt32 = 31u32
    while (v != 0u32) {
        v <<= 1
        n -= 1u32
    }
    return n
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func ctz64(x: UInt64): UInt32 {
    if (x == 0u64) { return 64u32 }
    var v = x << 1
    var n: UInt32 = 63u32
    while (v != 0u64) {
        v <<= 1
        n -= 1u32
    }
    return n
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmMemPtr(addr: UInt32): CPointer<UInt8> {
    unsafe { return g_memBase + Int64(addr) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmReadU8(addr: UInt32): UInt8 {
    unsafe { return wasmMemPtr(addr).read(0) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmReadI8(addr: UInt32): Int8 {
    unsafe { return CPointer<Int8>(wasmMemPtr(addr)).read(0) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmReadU16(addr: UInt32): UInt16 {
    unsafe { return CPointer<UInt16>(wasmMemPtr(addr)).read(0) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmReadU32(addr: UInt32): UInt32 {
    unsafe { return CPointer<UInt32>(wasmMemPtr(addr)).read(0) }
}

// Unaligned 32-bit little-endian read (mirrors memcpy(&word, slot, 4) in CjWasmHeap.c:1048)
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmReadU32Unaligned(addr: UInt32): UInt32 {
    let b0 = UInt32(wasmReadU8(addr))
    let b1 = UInt32(wasmReadU8(addr + 1u32))
    let b2 = UInt32(wasmReadU8(addr + 2u32))
    let b3 = UInt32(wasmReadU8(addr + 3u32))
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24)
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmReadI64(addr: UInt32): Int64 {
    unsafe { return CPointer<Int64>(wasmMemPtr(addr)).read(0) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmWriteU8(addr: UInt32, v: UInt8): Unit {
    unsafe { wasmMemPtr(addr).write(0, v) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmWriteI8(addr: UInt32, v: Int8): Unit {
    unsafe { CPointer<Int8>(wasmMemPtr(addr)).write(0, v) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmWriteU16(addr: UInt32, v: UInt16): Unit {
    unsafe { CPointer<UInt16>(wasmMemPtr(addr)).write(0, v) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmWriteU32(addr: UInt32, v: UInt32): Unit {
    unsafe { CPointer<UInt32>(wasmMemPtr(addr)).write(0, v) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmWriteI64(addr: UInt32, v: Int64): Unit {
    unsafe { CPointer<Int64>(wasmMemPtr(addr)).write(0, v) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmZeroMem(addr: UInt32, nbytes: UInt32): Unit {
    unsafe {
        let _ = memset(CPointer<Unit>(wasmMemPtr(addr)), 0i32, UIntNative(nbytes))
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmFillMem(addr: UInt32, byteVal: UInt8, nbytes: UInt32): Unit {
    unsafe {
        let _ = memset(CPointer<Unit>(wasmMemPtr(addr)), Int32(byteVal), UIntNative(nbytes))
    }
}

// ---- Object Model Inline Helpers (CjWasmObjectModel.h:49-60) ------------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwObjTi(obj: UInt32): UInt32 { return wasmReadU32(obj) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwTiKind(ti: UInt32): Int8 { return wasmReadI8(ti + CJW_TI_KIND_OFFSET) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwTiFlag(ti: UInt32): UInt8 { return wasmReadU8(ti + CJW_TI_FLAG_OFFSET) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwTiSize(ti: UInt32): UInt32 { return wasmReadU32(ti + CJW_TI_SIZE_OFFSET) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwTiGctib(ti: UInt32): UInt32 { return wasmReadU32(ti + CJW_TI_GCTIB_OFFSET) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwTiSuper(ti: UInt32): UInt32 { return wasmReadU32(ti + CJW_TI_SUPER_OFFSET) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwKindIsRef(kind: Int8): Bool { return kind < 0i8 }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwKindIsStruct(kind: Int8): Bool {
    return kind == CJW_KIND_STRUCT || kind == CJW_KIND_TUPLE || kind == CJW_KIND_ENUM
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmMemorySizePages(): UInt32 {
    unsafe { return cjw_selfhost_memory_size() }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmMemoryGrow(pages: UInt32): UInt32 {
    unsafe { return cjw_selfhost_memory_grow(pages) }
}

// Derived GCTibs live outside the managed heap for the life of the program.
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func wasmAllocStatic(size: UInt32): UInt32 {
    let p = unsafe { calloc(1, UIntNative(size)) }
    if (p.isNull()) {
        cjwFail(CJW_ERR_OOM, CJW_RC_UNSUPPORTED)
        return 0u32
    }
    return UInt32(p.toUIntNative())
}

// ---- Size-Class Table Initialization (CjWasmHeap.c:50-79, 353-363) ------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func initClassTables(): Unit {
    unsafe {
        g_classBytes = UInt32(CPointer<UInt16>(calloc(UIntNative(CJW_NCLASSES), sizeOf<UInt16>())).toUIntNative())
        g_granuleToClass = UInt32(CPointer<UInt8>(calloc(257, sizeOf<UInt8>())).toUIntNative())
        g_classDivMagic = UInt32(CPointer<UInt32>(calloc(UIntNative(CJW_NCLASSES), sizeOf<UInt32>())).toUIntNative())
        g_classCellMask = UInt32(CPointer<UInt64>(calloc(UIntNative(CJW_NCLASSES * CJW_BITMAP_WORDS), sizeOf<UInt64>())).toUIntNative())
        g_classCells = UInt32(CPointer<UInt16>(calloc(UIntNative(CJW_NCLASSES), sizeOf<UInt16>())).toUIntNative())

        // Exact 29 classes from CjWasmHeap.c:50-53
        p_classBytes().write(0, 16u16);    p_classDivMagic().write(0, 1048576u32)
        p_classBytes().write(1, 24u16);    p_classDivMagic().write(1, 699051u32)
        p_classBytes().write(2, 32u16);    p_classDivMagic().write(2, 524288u32)
        p_classBytes().write(3, 40u16);    p_classDivMagic().write(3, 419431u32)
        p_classBytes().write(4, 48u16);    p_classDivMagic().write(4, 349526u32)
        p_classBytes().write(5, 56u16);    p_classDivMagic().write(5, 299594u32)
        p_classBytes().write(6, 64u16);    p_classDivMagic().write(6, 262144u32)
        p_classBytes().write(7, 72u16);    p_classDivMagic().write(7, 233017u32)
        p_classBytes().write(8, 80u16);    p_classDivMagic().write(8, 209716u32)
        p_classBytes().write(9, 96u16);    p_classDivMagic().write(9, 174763u32)
        p_classBytes().write(10, 112u16);  p_classDivMagic().write(10, 149797u32)
        p_classBytes().write(11, 128u16);  p_classDivMagic().write(11, 131072u32)
        p_classBytes().write(12, 144u16);  p_classDivMagic().write(12, 116509u32)
        p_classBytes().write(13, 160u16);  p_classDivMagic().write(13, 104858u32)
        p_classBytes().write(14, 192u16);  p_classDivMagic().write(14, 87382u32)
        p_classBytes().write(15, 224u16);  p_classDivMagic().write(15, 74899u32)
        p_classBytes().write(16, 256u16);  p_classDivMagic().write(16, 65536u32)
        p_classBytes().write(17, 288u16);  p_classDivMagic().write(17, 58255u32)
        p_classBytes().write(18, 320u16);  p_classDivMagic().write(18, 52429u32)
        p_classBytes().write(19, 384u16);  p_classDivMagic().write(19, 43691u32)
        p_classBytes().write(20, 448u16);  p_classDivMagic().write(20, 37450u32)
        p_classBytes().write(21, 512u16);  p_classDivMagic().write(21, 32768u32)
        p_classBytes().write(22, 576u16);  p_classDivMagic().write(22, 29128u32)
        p_classBytes().write(23, 640u16);  p_classDivMagic().write(23, 26215u32)
        p_classBytes().write(24, 768u16);  p_classDivMagic().write(24, 21846u32)
        p_classBytes().write(25, 896u16);  p_classDivMagic().write(25, 18725u32)
        p_classBytes().write(26, 1024u16); p_classDivMagic().write(26, 16384u32)
        p_classBytes().write(27, 1360u16); p_classDivMagic().write(27, 12337u32)
        p_classBytes().write(28, 2048u16); p_classDivMagic().write(28, 8192u32)

        // Build kGranuleToClass[0..256] matching CjWasmHeap.c:56-70
        var c: UInt32 = 0u32
        var g: UInt32 = 0u32
        while (g <= 256u32) {
            let bytes = g * CJW_GRANULE
            while (c + 1u32 < CJW_NCLASSES && UInt32(p_classBytes().read(Int64(c))) < bytes) {
                c += 1u32
            }
            p_granuleToClass().write(Int64(g), UInt8(c))
            g += 1u32
        }

        // Build g_classCells[cls] & kClassCellMask[cls][0..7] matching InitClasses (CjWasmHeap.c:353-363)
        var cls: UInt32 = 0u32
        while (cls < CJW_NCLASSES) {
            let cell = UInt32(p_classBytes().read(Int64(cls)))
            var cells: UInt32 = 0u32
            while ((cells + 1u32) * cell <= CJW_BLOCK_BYTES) {
                cells += 1u32
            }
            p_classCells().write(Int64(cls), UInt16(cells))
            CPointer<UInt32>(p_cursors() + Int64(cls)).write(CUR_CELL, cell)
            var i: UInt32 = 0u32
            while (i < cells) {
                let gran = (i * cell) >> CJW_GRANULE_SHIFT
                let idx = Int64(cls * CJW_BITMAP_WORDS + (gran >> 6))
                let oldMask = p_classCellMask().read(idx)
                p_classCellMask().write(idx, oldMask | (1u64 << (gran & 63u32)))
                i += 1u32
            }
            cls += 1u32
        }

        // The fast path finds its cursor with one load, indexed by (size + CJW_GRANULE) >> CJW_GRANULE_SHIFT.
        g_granuleCursor = CPointer<CPointer<CjwAllocCursor>>(calloc(257, sizeOf<CPointer<CjwAllocCursor>>()))
        g = 0u32
        while (g <= 256u32) {
            g_granuleCursor.write(Int64(g), p_cursors() + Int64(p_granuleToClass().read(Int64(g))))
            g += 1u32
        }
        g_hotClassBytes = p_classBytes()
        g_hotPageDir = p_pageDir()
    }
}

// ---- Runtime Initialization & Teardown (for clean isolated test runs) ---------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func cjwRuntimeInitTables(): Unit {
    unsafe {
        g_pageDir = UInt32(CPointer<CPointer<CjwChunk>>(calloc(UIntNative(CJW_PAGE_DIR_LEN), sizeOf<CPointer<CjwChunk>>())).toUIntNative())
        g_partialBlocks = UInt32(CPointer<CPointer<CjwBlock>>(calloc(UIntNative(CJW_NCLASSES), sizeOf<CPointer<CjwBlock>>())).toUIntNative())
        g_partialTails = UInt32(CPointer<CPointer<CjwBlock>>(calloc(UIntNative(CJW_NCLASSES), sizeOf<CPointer<CjwBlock>>())).toUIntNative())
        g_cursors = UInt32(CPointer<CjwAllocCursor>(calloc(UIntNative(CJW_NCLASSES), sizeOf<CjwAllocCursor>())).toUIntNative())
        g_runBits = UInt32(CPointer<UInt32>(calloc(32768, sizeOf<UInt32>())).toUIntNative())
        g_groups = UInt32(CPointer<UInt32>(calloc(1024, sizeOf<UInt32>())).toUIntNative())
        g_superGroups = UInt32(CPointer<UInt32>(calloc(32, sizeOf<UInt32>())).toUIntNative())
    }
    g_chunks = 0u32
    g_heapMinAddr = 0u32
    g_heapMaxAddr = 0u64
    g_gcMemEnd = 0u64
    g_freeRuns = 0u32
    g_runCapacity = 0u32
    g_freeRunNonEmpty = 0u32
    g_poison = 0u8
    g_fixedThreshold = 0u8
    g_gogc = 100u32
    g_collecting = 0u8
    g_gcEvery = 0u8
    g_growFirst = 0u8
    g_inGc = 0u8
    g_autoThreshold = CJW_GC_DEFAULT_AUTO_THRESHOLD
    g_sinceGc = 0u64
    g_stats_heapBytes = 0u64
    g_stats_liveBytes = 0u64
    g_stats_allocatedBytesTotal = 0u64
    g_stats_freedBytesTotal = 0u64
    g_stats_lastFreedBytes = 0u64
    g_stats_lastMarkedObjects = 0u64
    g_stats_lastMarkedBytes = 0u64
    g_stats_nonHeapRefsSeen = 0u64
    g_stats_collections = 0u32
    g_stats_chunks = 0u32
    g_stats_derivedGCTibs = 0u32
    g_lastErrorCode = CJW_ERR_NONE
    initClassTables()
    cjwRootsReset()
    cjwGcStateReset()
    g_heapInitialized = 1u8
}

// ---- Chunk & Bitmap Inline Helpers (CjWasmHeap.c:239-265) ---------------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func testBit(bits: CPointer<UInt64>, i: UInt32): Bool {
    unsafe {
        let word = bits.read(Int64(i >> 6))
        return ((word >> (i & 63u32)) & 1u64) != 0u64
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func granuleOf(c: CPointer<CjwChunk>, a: UInt32): UInt32 {
    unsafe { return (a - c.read(0).base) >> CJW_GRANULE_SHIFT }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func blockOf(c: CPointer<CjwChunk>, a: UInt32): UInt32 {
    unsafe { return (a - c.read(0).base) >> CJW_BLOCK_SHIFT }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func blockAddr(c: CPointer<CjwChunk>, b: UInt32): UInt32 {
    unsafe { return c.read(0).base + (b << CJW_BLOCK_SHIFT) }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func findChunk(a: UInt32): CPointer<CjwChunk> {
    unsafe { return g_hotPageDir.read(Int64(a >> 16)) }
}

// Compute block index (blk - c.blocks) using constant-divisor fast paths for wasm32 (24B)
// and 64-bit hosts (40B), avoiding runtime div-by-zero checks (rt$CreateArithmeticException_msg).
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func blockIndex(c: CPointer<CjwChunk>, blk: CPointer<CjwBlock>): UInt32 {
    unsafe {
        let baseAddr = UInt64(c.read(0).blocks.toUIntNative())
        let blkAddr = UInt64(blk.toUIntNative())
        let diff = blkAddr - baseAddr
        let stride = UInt64(sizeOf<CjwBlock>())
        if (stride == 24u64) { return UInt32(diff / 24u64) }
        if (stride == 40u64) { return UInt32(diff / 40u64) }
        if (stride == 32u64) { return UInt32(diff >> 5) }
        if (stride == 0u64) { return 0u32 }
        var q: UInt32 = 0u32
        var rem = diff
        while (rem >= stride) {
            rem -= stride
            q += 1u32
        }
        return q
    }
}

// ---- 4-Level 5-Bit Free Run Bitmap Tree (CjWasmHeap.c:277-351) ----------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func runLevelWordRead(level: UInt32, idx: UInt32): UInt32 {
    unsafe {
        if (level == 0u32) { return p_runBits().read(Int64(idx)) }
        if (level == 1u32) { return p_groups().read(Int64(idx)) }
        if (level == 2u32) { return p_superGroups().read(Int64(idx)) }
        return g_freeRunNonEmpty
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func runLevelWordWrite(level: UInt32, idx: UInt32, v: UInt32): Unit {
    unsafe {
        if (level == 0u32) { p_runBits().write(Int64(idx), v); return }
        if (level == 1u32) { p_groups().write(Int64(idx), v); return }
        if (level == 2u32) { p_superGroups().write(Int64(idx), v); return }
        g_freeRunNonEmpty = v
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func setRunPresent(startIndex: UInt32, present: Bool): Unit {
    var index = startIndex
    var level: UInt32 = 0u32
    while (level < 4u32) {
        let wordIdx = index >> 5
        let bit = 1u32 << (index & 31u32)
        let old = runLevelWordRead(level, wordIdx)
        let updated = if (present) { old | bit } else { old & (bit ^ 0xFFFFFFFFu32) }
        runLevelWordWrite(level, wordIdx, updated)
        if ((updated != 0u32) == (old != 0u32)) { break }
        index >>= 5
        level += 1u32
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func linkRun(head: CPointer<CjwBlock>, n: UInt32): Unit {
    unsafe {
        var h = head.read(0)
        h.run = n
        h.prev = CPointer<CjwBlock>()
        let listHead = p_freeRuns().read(Int64(n - 1u32))
        h.next = listHead
        head.write(0, h)

        if (n > 1u32) {
            var tail = head.read(Int64(n - 1u32))
            tail.run = n
            head.write(Int64(n - 1u32), tail)
        }
        if (!listHead.isNull()) {
            var lh = listHead.read(0)
            lh.prev = head
            listHead.write(0, lh)
        } else {
            setRunPresent(n - 1u32, true)
        }
        p_freeRuns().write(Int64(n - 1u32), head)
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func unlinkRun(head: CPointer<CjwBlock>): Unit {
    unsafe {
        let h = head.read(0)
        let index = h.run - 1u32
        if (!h.prev.isNull()) {
            var p = h.prev.read(0)
            p.next = h.next
            h.prev.write(0, p)
        } else {
            p_freeRuns().write(Int64(index), h.next)
        }
        if (!h.next.isNull()) {
            var nx = h.next.read(0)
            nx.prev = h.prev
            h.next.write(0, nx)
        }
        if (p_freeRuns().read(Int64(index)).isNull()) {
            setRunPresent(index, false)
        }
    }
}

// Coalesce newly freed block run with free left/right neighbors (CjWasmHeap.c:310-324)
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func releaseRun(startHead: CPointer<CjwBlock>, startN: UInt32): Unit {
    unsafe {
        var head = startHead
        var n = startN
        let c = head.read(0).chunk
        let cVal = c.read(0)
        let idx = blockIndex(c, head)
        if (idx > 0u32 && (head + (-1)).read(0).kind == BK_FREE) {
            let left = (head + (-1)).read(0).run
            head = head + (0 - Int64(left))
            unlinkRun(head)
            n += left
        }
        let newIdx = blockIndex(c, head)
        if (newIdx + n < cVal.nblocks && (head + Int64(n)).read(0).kind == BK_FREE) {
            let rightPtr = head + Int64(n)
            let rightRun = rightPtr.read(0).run
            unlinkRun(rightPtr)
            n += rightRun
        }
        linkRun(head, n)
    }
}

// Best-fit exact-run lookup via 4-level bitmap tree (CjWasmHeap.c:326-351)
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func takeRun(n: UInt32): CPointer<CjwBlock> {
    if (g_freeRunNonEmpty == 0u32 || n == 0u32 || n > g_runCapacity) {
        return CPointer<CjwBlock>()
    }
    var index = n - 1u32
    var level: UInt32 = 0u32
    while (true) {
        let group = index >> 5
        let shiftMask = 0xFFFFFFFFu32 << (index & 31u32)
        let mask = runLevelWordRead(level, group) & shiftMask
        if (mask != 0u32) {
            index = group * 32u32 + ctz32(mask)
            break
        }
        level += 1u32
        index = group + 1u32
        if (level == 4u32 || index == (1u32 << (20u32 - 5u32 * level))) {
            return CPointer<CjwBlock>()
        }
    }
    while (level > 0u32) {
        level -= 1u32
        index = index * 32u32 + ctz32(runLevelWordRead(level, index))
    }
    unsafe {
        let head = p_freeRuns().read(Int64(index))
        unlinkRun(head)
        let hRun = head.read(0).run
        if (hRun > n) {
            linkRun(head + Int64(n), hRun - n)
        }
        return head
    }
}

// ---- Chunk Allocation (CjWasmHeap.c:366-409) ----------------------------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func newChunk(minBlocks: UInt32): CPointer<CjwChunk> {
    var bytes = minBlocks << CJW_BLOCK_SHIFT
    if (bytes < CJW_CHUNK_BYTES) { bytes = CJW_CHUNK_BYTES }
    let pages = (bytes + CJW_WASM_PAGE - 1u32) >> 16
    let n = pages << 4

    unsafe {
        if (n > g_runCapacity) {
            let runs = realloc(CPointer<Unit>(p_freeRuns()), UIntNative(n) * sizeOf<CPointer<CjwBlock>>())
            if (runs.isNull()) { return CPointer<CjwChunk>() }
            g_freeRuns = UInt32(CPointer<CPointer<CjwBlock>>(runs).toUIntNative())
            let clearPtr = CPointer<Unit>(p_freeRuns() + Int64(g_runCapacity))
            let _ = memset(clearPtr, 0i32, UIntNative(n - g_runCapacity) * sizeOf<CPointer<CjwBlock>>())
            g_runCapacity = n
        }
        let c = CPointer<CjwChunk>(calloc(1, sizeOf<CjwChunk>()))
        let blocks = CPointer<CjwBlock>(calloc(UIntNative(n), sizeOf<CjwBlock>()))
        let bits = CPointer<UInt64>(calloc(UIntNative(2u32 * n * CJW_BITMAP_WORDS), sizeOf<UInt64>()))
        if (c.isNull() || blocks.isNull() || bits.isNull()) {
            if (!c.isNull()) { free(CPointer<Unit>(c)) }
            if (!blocks.isNull()) { free(CPointer<Unit>(blocks)) }
            if (!bits.isNull()) { free(CPointer<Unit>(bits)) }
            return CPointer<CjwChunk>()
        }
        let old = wasmMemoryGrow(pages)
        if (old == 0xFFFFFFFFu32) {
            free(CPointer<Unit>(c))
            free(CPointer<Unit>(blocks))
            free(CPointer<Unit>(bits))
            return CPointer<CjwChunk>()
        }
        let baseAddr = old * CJW_WASM_PAGE
        var cVal = CjwChunk()
        cVal.next = p_chunks()
        cVal.base = baseAddr
        cVal.nblocks = n
        cVal.allocBits = bits
        cVal.markBits = bits + Int64(n * CJW_BITMAP_WORDS)
        cVal.blocks = blocks
        c.write(0, cVal)

        if (p_chunks().isNull()) {
            g_heapMinAddr = baseAddr
        }
        if (UInt64(baseAddr) < g_heapMaxAddr) {
            cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
            return CPointer<CjwChunk>()
        }
        g_heapMaxAddr = UInt64(old + pages) * UInt64(CJW_WASM_PAGE)

        var pi: UInt32 = 0u32
        while (pi < pages) {
            p_pageDir().write(Int64(old + pi), c)
            pi += 1u32
        }
        var bi: UInt32 = 0u32
        while (bi < n) {
            var bv = CjwBlock()
            bv.chunk = c
            bv.kind = BK_FREE
            bv.flags = BK_FLAG_FRESH
            blocks.write(Int64(bi), bv)
            bi += 1u32
        }
        g_chunks = UInt32(c.toUIntNative())
        linkRun(blocks, n)
        g_stats_heapBytes += UInt64(n) * UInt64(CJW_BLOCK_BYTES)
        g_stats_chunks += 1u32
        return c
    }
}

// ---- Small & Large Allocation (CjWasmHeap.c:413-636) --------------------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func sizeClassOf(unit: UInt32): UInt32 {
    if (unit <= CJW_SMALL_MAX) {
        unsafe { return UInt32(p_granuleToClass().read(Int64((unit + CJW_GRANULE - 1u32) >> CJW_GRANULE_SHIFT))) }
    }
    return CJW_NCLASSES
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func carveBlock(cls: UInt32): CPointer<CjwBlock> {
    let blk = takeRun(1u32)
    if (!blk.isNull()) {
        unsafe {
            var bVal = blk.read(0)
            bVal.kind = BK_SMALL
            bVal.cls = UInt8(cls)
            bVal.used = 0u16
            blk.write(0, bVal)
        }
    }
    return blk
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func zeroCell(p: CPointer<UInt8>, cell: UInt32): Unit {
    unsafe {
        if (cell > 64u32) {
            let _ = memset(CPointer<Unit>(p), 0i32, UIntNative(cell))
            return
        }
        // Cells are 16..64 bytes here: overlapping stores from both ends cover every size.
        let q = CPointer<UInt64>(p)
        let n = Int64(cell >> 3)
        q.write(0, 0u64)
        q.write(1, 0u64)
        q.write(n - 2, 0u64)
        q.write(n - 1, 0u64)
        if (cell > 32u32) {
            q.write(2, 0u64)
            q.write(3, 0u64)
            q.write(n - 4, 0u64)
            q.write(n - 3, 0u64)
        }
    }
}

// Claims the lowest free cell of the current word. freeBits is the cursor's freeCache and not 0.
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func popCell(cur: CPointer<UInt32>, freeBits: UInt64): CPointer<UInt8> {
    unsafe {
        let lanes = CPointer<UInt64>(cur)
        let nextFree = freeBits & (freeBits - 1u64)
        lanes.write(CUR64_FREE, nextFree)
        CPointer<CPointer<UInt64>>(cur).read(CUR_WORD_PTR).write(0, lanes.read(CUR64_MASK) ^ nextFree)
        let p = CPointer<CPointer<UInt8>>(cur).read(CUR_WORD_BASE) + Int64(ctz64(freeBits) << CJW_GRANULE_SHIFT)
        if (cur.read(CUR_FRESH) == 0u32) { zeroCell(p, cur.read(CUR_CELL)) }
        return p
    }
}

// The allocation fast path (AllocManagedFast in CjWasmHeap.c): null unless the budget covers the
// cell and the class's current bitmap word still has a free one.
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func allocFast(size: UInt32): CPointer<UInt8> {
    let remain = g_fastRemain
    if (remain == 0u32 || size >= CJW_SMALL_MAX) { return CPointer<UInt8>() }
    unsafe {
        let cur = CPointer<UInt32>(g_granuleCursor.read(Int64((size + CJW_GRANULE) >> CJW_GRANULE_SHIFT)))
        let cell = cur.read(CUR_CELL)
        let freeBits = CPointer<UInt64>(cur).read(CUR64_FREE)
        if (cell > remain || freeBits == 0u64) { return CPointer<UInt8>() }
        g_fastRemain = remain - cell
        return popCell(cur, freeBits)
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func flushFastBytes(): Unit {
    let delta = UInt64(g_fastBudget - g_fastRemain)
    if (delta != 0u64) {
        g_sinceGc += delta
        g_stats_liveBytes += delta
        g_stats_allocatedBytesTotal += delta
        g_fastBudget = g_fastRemain
    }
}

// Call after any change to the state it reads (RefreshFastBudget in CjWasmHeap.c).
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func refreshFastBudget(): Unit {
    flushFastBytes()
    var budget: UInt32 = 0u32
    if (g_heapInitialized != 0u8 && g_redzone == 0u8 && g_inGc == 0u8 && g_gcEvery == 0u8 &&
        (g_draining != 0u8 || g_pendingHead >= g_npending)) {
        let threshold = UInt64(g_autoThreshold)
        if (g_collecting == 0u8 || threshold == 0u64) {
            budget = 0xFFFFFFFFu32
        } else if (g_sinceGc < threshold) {
            budget = UInt32(threshold - g_sinceGc)
        }
    }
    g_fastBudget = budget
    g_fastRemain = budget
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func allocFromCursor(cursorPtr: CPointer<CjwAllocCursor>, cls: UInt32): UInt32 {
    unsafe {
        let cur = CPointer<UInt32>(cursorPtr)
        let ptrs = CPointer<CPointer<UInt64>>(cursorPtr)
        let lanes = CPointer<UInt64>(cursorPtr)
        var freeBits = lanes.read(CUR64_FREE)
        if (freeBits == 0u64) {
            if (cur.read(CUR_BLOCK) == 0u32) { return 0u32 }
            let bits = ptrs.read(CUR_BITS)
            let masks = p_classCellMask() + Int64(cls * CJW_BITMAP_WORDS)
            var w = cur.read(CUR_WORD)
            while (freeBits == 0u64) {
                w += 1u32
                if (w == CJW_BITMAP_WORDS) {
                    cur.write(CUR_BLOCK, 0u32)
                    return 0u32
                }
                freeBits = masks.read(Int64(w)) & (bits.read(Int64(w)) ^ 0xFFFFFFFFFFFFFFFFu64)
            }
            cur.write(CUR_WORD, w)
            ptrs.write(CUR_WORD_PTR, bits + Int64(w))
            lanes.write(CUR64_MASK, masks.read(Int64(w)))
            // One word covers 64 granules of 8 bytes.
            CPointer<CPointer<UInt8>>(cur).write(CUR_WORD_BASE, CPointer<CPointer<UInt8>>(cur).read(CUR_BASE) + Int64(w << 9))
        }
        return UInt32(popCell(cur, freeBits).toUIntNative())
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func tryAllocSmall(cursorPtr: CPointer<CjwAllocCursor>, cls: UInt32): UInt32 {
    let p = allocFromCursor(cursorPtr, cls)
    if (p != 0u32) { return p }
    unsafe {
        var blk = p_partialBlocks().read(Int64(cls))
        if (!blk.isNull()) {
            p_partialBlocks().write(Int64(cls), CPointer<CPointer<CjwBlock>>(blk).read(BLK_NEXT))
        } else {
            blk = carveBlock(cls)
        }
        if (blk.isNull()) { return 0u32 }
        let c = CPointer<CPointer<CjwChunk>>(blk).read(BLK_CHUNK)
        let b = blockIndex(c, blk)
        let base = wasmMemPtr(blockAddr(c, b))
        let bytes = CPointer<UInt8>(blk)
        var fresh = UInt32(bytes.read(BLK8_FLAGS) & BK_FLAG_FRESH)
        bytes.write(BLK8_FLAGS, 0u8)
        if (fresh == 0u32 && CPointer<UInt16>(blk).read(BLK16_USED) == 0u16) {
            // An empty recycled block: zero it once instead of once per cell.
            let _ = memset(CPointer<Unit>(base), 0i32, UIntNative(CJW_BLOCK_BYTES))
            fresh = 1u32
        }
        let bits = CPointer<CPointer<UInt64>>(c).read(CHK_ALLOC_BITS) + Int64(b * CJW_BITMAP_WORDS)
        let mask0 = p_classCellMask().read(Int64(cls * CJW_BITMAP_WORDS))
        var cur = CjwAllocCursor()
        cur.freeCache = mask0 & (bits.read(0) ^ 0xFFFFFFFFFFFFFFFFu64)
        cur.wordMask = mask0
        cur.wordPtr = bits
        cur.wordBase = base
        cur.cell = UInt32(p_classBytes().read(Int64(cls)))
        cur.fresh = fresh
        cur.block = blk
        cur.bits = bits
        cur.base = base
        cur.word = 0u32
        cursorPtr.write(0, cur)
        return allocFromCursor(cursorPtr, cls)
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func tryAllocLarge(n: UInt32): UInt32 {
    let head = takeRun(n)
    if (head.isNull()) { return 0u32 }
    unsafe {
        let c = head.read(0).chunk
        let b = blockIndex(c, head)
        var fresh: Bool = true
        var i: UInt32 = 0u32
        while (i < n) {
            var bv = head.read(Int64(i))
            if ((bv.flags & BK_FLAG_FRESH) == 0u8) { fresh = false }
            bv.flags = 0u8
            bv.kind = if (i != 0u32) { BK_LARGE_CONT } else { BK_LARGE_HEAD }
            bv.run = if (i != 0u32) { i } else { n }
            head.write(Int64(i), bv)
            i += 1u32
        }
        c.read(0).allocBits.write(Int64(b * CJW_BITMAP_WORDS), 1u64)
        let addr = blockAddr(c, b)
        if (!fresh) {
            wasmZeroMem(addr, n * CJW_BLOCK_BYTES)
        }
        return addr
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func shouldCollect(size: UInt32): Bool {
    if (g_collecting == 0u8) { return false }
    if (g_gcEvery != 0u8) { return true }
    let threshold = UInt64(g_autoThreshold)
    let sz = UInt64(size)
    return threshold != 0u64 && (sz > threshold || g_sinceGc > threshold - sz)
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func allocSlow(size: UInt32, cls: UInt32, cursorPtr: CPointer<CjwAllocCursor>): UInt32 {
    if (g_inGc != 0u8) {
        cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
        return 0u32
    }
    flushFastBytes()
    var collected = false
    if (shouldCollect(size)) {
        let _ = cjwCollectInternal()
        collected = true
    }
    let isSmall = !cursorPtr.isNull()
    let blocks = if (isSmall) { 1u32 } else { (size + CJW_BLOCK_BYTES) >> CJW_BLOCK_SHIFT }
    var p = if (isSmall) { tryAllocSmall(cursorPtr, cls) } else { tryAllocLarge(blocks) }
    if (p == 0u32 && g_collecting != 0u8 && g_sinceGc != 0u64 && g_growFirst == 0u8) {
        let _ = cjwCollectInternal()
        collected = true
        p = if (isSmall) { tryAllocSmall(cursorPtr, cls) } else { tryAllocLarge(blocks) }
    }
    if (p == 0u32) {
        var grown = !newChunk(blocks).isNull()
        if (!grown && g_collecting != 0u8 && !collected) {
            let _ = cjwCollectInternal()
            p = if (isSmall) { tryAllocSmall(cursorPtr, cls) } else { tryAllocLarge(blocks) }
            grown = (p == 0u32) && !newChunk(blocks).isNull()
        }
        if (p == 0u32 && !grown) {
            cjwFail(CJW_ERR_OOM, CJW_RC_UNSUPPORTED)
            return 0u32
        }
    }
    if (p == 0u32) {
        g_growFirst = if (g_stats_lastMarkedBytes + g_sinceGc > g_stats_heapBytes / 2u64) { 1u8 } else { 0u8 }
        p = if (isSmall) { tryAllocSmall(cursorPtr, cls) } else { tryAllocLarge(blocks) }
        if (p == 0u32) {
            cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
            return 0u32
        }
    }
    let got: UInt64 = if (isSmall) {
        unsafe { UInt64(p_classBytes().read(Int64(cls))) }
    } else {
        UInt64(blocks) * UInt64(CJW_BLOCK_BYTES)
    }
    g_sinceGc += got
    g_stats_liveBytes += got
    g_stats_allocatedBytesTotal += got
    refreshFastBudget()
    return p
}

// Primary heap allocation entry point (CjWasmHeap.c:574-605)
// I-SLACK: adds +1 so a one-past address always falls inside the same allocation unit.
@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_heap_alloc(reqSize: UInt32): UInt32 {
    let p = allocFast(reqSize)
    if (!p.isNull()) { return UInt32(p.toUIntNative()) }
    ensureHeap()
    var size = reqSize
    if (size == 0u32) { size = CJW_GRANULE }
    if (size > 0x80000000u32) {
        cjwFail(CJW_ERR_OOM, CJW_RC_UNSUPPORTED)
        return 0u32
    }
    let cls = sizeClassOf(size + 1u32)
    if (cls == CJW_NCLASSES) {
        return allocSlow(size, cls, CPointer<CjwAllocCursor>())
    }
    return allocSlow(size, cls, unsafe { p_cursors() + Int64(cls) })
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_alloc(size: UInt32, align: UInt32): UInt32 {
    if (align > CJW_GRANULE) {
        cjwFail(CJW_ERR_UNSUPPORTED, CJW_RC_UNSUPPORTED)
        return 0u32
    }
    // Drain pending finalizers before this allocation claims a cell (CjWasmHeap.c:1555)
    unsafe {
        cjw_finalizers_drain()
        if (g_redzone != 0u8) {
            return cjw_selfhost_alloc_redzone(size)
        }
        return cjw_heap_alloc(size)
    }
}

// ---- Heap Queries (CjWasmHeap.c:607-636) --------------------------------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func objectBytesIn(c: CPointer<CjwChunk>, a: UInt32): UInt32 {
    unsafe {
        let blk = c.read(0).blocks.read(Int64(blockOf(c, a)))
        if (blk.kind == BK_SMALL) { return UInt32(p_classBytes().read(Int64(blk.cls))) }
        if (blk.kind == BK_LARGE_HEAD) { return blk.run << CJW_BLOCK_SHIFT }
        return 0u32
    }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_heap_is_object(p: UInt32): Int32 {
    ensureHeap()
    let c = findChunk(p)
    if (c.isNull() || (p & (CJW_GRANULE - 1u32)) != 0u32) { return 0i32 }
    let ok = unsafe { testBit(c.read(0).allocBits, granuleOf(c, p)) }
    return if (ok) { 1i32 } else { 0i32 }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_heap_contains(p: UInt32): Int32 {
    ensureHeap()
    return if (!findChunk(p).isNull()) { 1i32 } else { 0i32 }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_heap_object_bytes(p: UInt32): UInt32 {
    ensureHeap()
    let c = findChunk(p)
    if (c.isNull() || (p & (CJW_GRANULE - 1u32)) != 0u32) { return 0u32 }
    if (!unsafe { testBit(c.read(0).allocBits, granuleOf(c, p)) }) { return 0u32 }
    return objectBytesIn(c, p)
}

// ---- Compiler Allocation Entry Points (CjWasmRuntime.c:34-86) -----------------
// Allocation entry points that compiled code calls by name. --freestanding cjc accepts these
// definitions; CMakeLists.txt renames them to cjw_mcc_* for a cjc without that option.
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func arrayElemBytes(arrayInfo: UInt32): UInt32 {
    let comp = cjwTiSuper(arrayInfo)
    if (comp == 0u32) {
        cjwFail(CJW_ERR_UNSUPPORTED, CJW_RC_UNSUPPORTED)
        return 0u32
    }
    if (cjwTiKind(comp) < 0i8) { return 4u32 } // sizeof(wasm32 void*) == 4
    return cjwTiSize(comp)
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func newArrayOf(arrayInfo: UInt32, nElems: Int64, elemBytes: UInt32): UInt32 {
    if (nElems < 0) {
        cjwFail(CJW_ERR_UNSUPPORTED, CJW_RC_UNSUPPORTED)
        return 0u32
    }
    // The product can wrap modulo 2^64 only if nElems itself exceeds maxPayload.
    let maxPayload: UInt64 = 0x7FFFFFFFu64 - UInt64(CJW_ARRAY_HEADER_SIZE)
    let count64 = UInt64(nElems)
    var payloadBytes: UInt64 = 0u64
    if (elemBytes != 0u32) {
        payloadBytes = count64 * UInt64(elemBytes)
        if (count64 > maxPayload || payloadBytes > maxPayload) {
            cjwFail(CJW_ERR_OOM, CJW_RC_UNSUPPORTED)
            return 0u32
        }
    }
    let size = CJW_ARRAY_HEADER_SIZE + UInt32(payloadBytes)
    unsafe {
        var obj = allocFast(size)
        if (obj.isNull()) {
            let slow = cjw_alloc(size, CJW_GRANULE)
            if (slow == 0u32) { return 0u32 }
            obj = wasmMemPtr(slow)
        }
        CPointer<UInt32>(obj).write(0, arrayInfo)
        CPointer<Int64>(obj).write(1, nElems) // CJW_ARRAY_LENGTH_OFFSET
        return UInt32(obj.toUIntNative())
    }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewObject(typeInfo: UInt32, size: UInt32): UInt32 {
    let allocSize = if (size < CJW_OBJECT_HEADER_SIZE) { CJW_OBJECT_HEADER_SIZE } else { size }
    unsafe {
        var obj = allocFast(allocSize)
        if (obj.isNull()) {
            let slow = cjw_alloc(allocSize, CJW_GRANULE)
            if (slow == 0u32) { return 0u32 }
            obj = wasmMemPtr(slow)
        }
        CPointer<UInt32>(obj).write(0, typeInfo)
        return UInt32(obj.toUIntNative())
    }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewPinnedObject(typeInfo: UInt32, size: UInt32): UInt32 {
    unsafe { return CJ_MCC_NewObject(typeInfo, size) }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewWeakRefObject(typeInfo: UInt32, size: UInt32): UInt32 {
    unsafe { return CJ_MCC_NewObject(typeInfo, size) }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_OnFinalizerCreated(obj: UInt32): UInt32 {
    unsafe { cjw_finalizer_register(obj) }
    return obj
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewArray8(arrayInfo: UInt32, nElems: Int64, unused: Int64): UInt32 {
    let _ = unused
    return newArrayOf(arrayInfo, nElems, 1u32)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewArray16(arrayInfo: UInt32, nElems: Int64, unused: Int64): UInt32 {
    let _ = unused
    return newArrayOf(arrayInfo, nElems, 2u32)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewArray32(arrayInfo: UInt32, nElems: Int64, unused: Int64): UInt32 {
    let _ = unused
    return newArrayOf(arrayInfo, nElems, 4u32)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewArray64(arrayInfo: UInt32, nElems: Int64, unused: Int64): UInt32 {
    let _ = unused
    return newArrayOf(arrayInfo, nElems, 8u32)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewObjArray(arrayInfo: UInt32, nElems: Int64, unused: Int64): UInt32 {
    let _ = unused
    return newArrayOf(arrayInfo, nElems, 4u32)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewArray(arrayInfo: UInt32, nElems: Int64, unused: Int64): UInt32 {
    let _ = unused
    return newArrayOf(arrayInfo, nElems, arrayElemBytes(arrayInfo))
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_NewArrayGeneric(arrayInfo: UInt32, nElems: Int64): UInt32 {
    return newArrayOf(arrayInfo, nElems, arrayElemBytes(arrayInfo))
}

// The first runtime call that needs the heap sets it up.
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func ensureHeap(): Unit {
    if (g_heapInitialized == 0u8) {
        cjwRuntimeInitTables()
        unsafe {
            cjw_selfhost_heap_ready()
            g_redzone = UInt8(cjw_selfhost_env(3u32))
        }
        refreshFastBudget()
    }
}

// ---- Typed views of the address globals ----
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_partialTails(): CPointer<CPointer<CjwBlock>> { return CPointer<CPointer<CjwBlock>>(wasmMemPtr(g_partialTails)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_chunks(): CPointer<CjwChunk> { return CPointer<CjwChunk>(wasmMemPtr(g_chunks)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_pageDir(): CPointer<CPointer<CjwChunk>> { return CPointer<CPointer<CjwChunk>>(wasmMemPtr(g_pageDir)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_partialBlocks(): CPointer<CPointer<CjwBlock>> { return CPointer<CPointer<CjwBlock>>(wasmMemPtr(g_partialBlocks)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_cursors(): CPointer<CjwAllocCursor> { return CPointer<CjwAllocCursor>(wasmMemPtr(g_cursors)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_classBytes(): CPointer<UInt16> { return CPointer<UInt16>(wasmMemPtr(g_classBytes)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_granuleToClass(): CPointer<UInt8> { return CPointer<UInt8>(wasmMemPtr(g_granuleToClass)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_classDivMagic(): CPointer<UInt32> { return CPointer<UInt32>(wasmMemPtr(g_classDivMagic)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_classCellMask(): CPointer<UInt64> { return CPointer<UInt64>(wasmMemPtr(g_classCellMask)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_classCells(): CPointer<UInt16> { return CPointer<UInt16>(wasmMemPtr(g_classCells)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_freeRuns(): CPointer<CPointer<CjwBlock>> { return CPointer<CPointer<CjwBlock>>(wasmMemPtr(g_freeRuns)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_runBits(): CPointer<UInt32> { return CPointer<UInt32>(wasmMemPtr(g_runBits)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_groups(): CPointer<UInt32> { return CPointer<UInt32>(wasmMemPtr(g_groups)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_superGroups(): CPointer<UInt32> { return CPointer<UInt32>(wasmMemPtr(g_superGroups)) }
