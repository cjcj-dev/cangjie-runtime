// Pure-Cangjie Wasm32 Non-Moving Mark-Sweep Collector, WeakRef Clearing & Post-STW Finalizers
// Direct port of runtime/src/wasm/CjWasmHeap.c:686-1463.
//
// Zero-Allocation Bootstrap Invariant:
//   Every GC function is annotated @NoHeapAlloc @NoStackGrow @OverflowWrapping.
//   Explicit iterative mark stack (zero recursion), precise GCTib tracing, two-phase
//   WeakRef clearing (pre-finalizer and post-finalizer), post-STW finalizer queue draining,
//   and bitmap-swapping sweep with free-block run coalescing.
package rt_wasm

public const CJW_MAX_DERIVED_SLOTS: UInt32 = 65536u32

@C
public struct CjwMarkEntry {
    public var refAddr: UInt32 = 0u32
    public var bytes: UInt32 = 0u32
}

// ---- Collector Worklists & Finalizer State (CjWasmHeap.c:94-125) --------------
// C layouts of CjwGcStats and CjwHeapVerifyStats in CjWasmHeap.h (size_t is 32 bits).
@C
public struct CjwGcStatsAbi {
    public var heapBytes: UInt32 = 0u32
    public var liveBytes: UInt32 = 0u32
    public var allocatedBytesTotal: UInt32 = 0u32
    public var freedBytesTotal: UInt32 = 0u32
    public var lastFreedBytes: UInt32 = 0u32
    public var lastMarkedObjects: UInt32 = 0u32
    public var lastMarkedBytes: UInt32 = 0u32
    public var nonHeapRefsSeen: UInt32 = 0u32
    public var gcTimeUs: UInt64 = 0u64
    public var collections: UInt32 = 0u32
    public var chunks: UInt32 = 0u32
    public var derivedGCTibs: UInt32 = 0u32
}

@C
public struct CjwHeapVerifyStatsAbi {
    public var objects: UInt32 = 0u32
    public var heapRefs: UInt32 = 0u32
    public var nonHeapRefs: UInt32 = 0u32
    public var untraceable: UInt32 = 0u32
    public var unmarkedHeapWords: UInt32 = 0u32
}

public var g_markStack: UInt32 = 0u32
public var g_markSp: UInt32 = 0u32
public var g_markCap: UInt32 = 0u32

// TypeInfos at 1..g_staticTiLimit lie below the first chunk, inside linear memory.
var g_staticTiLimit: UInt32 = 0u32

public var g_weakRefs: UInt32 = 0u32
public var g_nWeakRefs: UInt32 = 0u32
public var g_capWeakRefs: UInt32 = 0u32

public var g_finalizers: UInt32 = 0u32
public var g_nfinalizers: UInt32 = 0u32
public var g_capFinalizers: UInt32 = 0u32

public var g_pendingFinalizers: UInt32 = 0u32
public var g_pendingHead: UInt32 = 0u32
public var g_npending: UInt32 = 0u32
public var g_capPending: UInt32 = 0u32
public var g_draining: UInt8 = 0u8
public var g_drainingObj: UInt32 = 0u32

// Wasm indirect function table mirror for ~init() callbacks (index 0 = null, indices 1..N = valid CFunc)

// Heap verifier state
public var g_verify: UInt8 = 0u8
public var g_gcTimeUs: UInt64 = 0u64
public var g_vstats_objects: UInt64 = 0u64
public var g_vstats_heapRefs: UInt64 = 0u64
public var g_vstats_nonHeapRefs: UInt64 = 0u64
public var g_vstats_untraceable: UInt64 = 0u64
public var g_vstats_unmarkedHeapWords: UInt64 = 0u64

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwGcStateReset(): Unit {
    g_markStack = 0u32
    g_markSp = 0u32
    g_markCap = 0u32
    g_weakRefs = 0u32
    g_nWeakRefs = 0u32
    g_capWeakRefs = 0u32
    g_finalizers = 0u32
    g_nfinalizers = 0u32
    g_capFinalizers = 0u32
    g_pendingFinalizers = 0u32
    g_pendingHead = 0u32
    g_npending = 0u32
    g_capPending = 0u32
    g_draining = 0u8
    g_drainingObj = 0u32
    g_verify = 0u8
    g_vstats_objects = 0u64
    g_vstats_heapRefs = 0u64
    g_vstats_nonHeapRefs = 0u64
    g_vstats_untraceable = 0u64
    g_vstats_unmarkedHeapWords = 0u64
}

// ---- Mark Validation & Mark Stack Push (CjWasmHeap.c:687-761) -----------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func checkType(ti: UInt32): Bool {
    return ti - 1u32 < g_staticTiLimit || checkTypeSlow(ti)
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func checkTypeSlow(ti: UInt32): Bool {
    if (ti == 0u32 || UInt64(ti) + UInt64(CJW_TI_SUPER_OFFSET) + 4u64 > g_gcMemEnd || !findChunk(ti).isNull()) {
        cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
        return false
    }
    return true
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func updateStaticTiLimit(): Unit {
    let tail = CJW_TI_SUPER_OFFSET + 4u32
    g_staticTiLimit = if (g_chunks != 0u32 && g_heapMinAddr >= tail) { g_heapMinAddr - tail } else { 0u32 }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func checkHeaderAndIsLeaf(refAddr: UInt32, ti: UInt32): Bool {
    if (!checkType(ti)) { return true }
    let kind = cjwTiKind(ti)
    if (kind == CJW_KIND_GENERIC_TI || kind == CJW_KIND_GENERIC_CUSTOM) {
        cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
        return true
    }
    if (kind == CJW_KIND_RAWARRAY) {
        let comp = cjwTiSuper(ti)
        if (comp == 0u32 || !checkType(comp)) {
            cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
            return true
        }
        let len = wasmReadI64(refAddr + CJW_ARRAY_LENGTH_OFFSET)
        if (len < 0) {
            cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
            return true
        }
        let ck = cjwTiKind(comp)
        return !cjwKindIsRef(ck) && ck != CJW_KIND_VARRAY && (cjwTiFlag(comp) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0u8
    }
    if (kind == CJW_KIND_WEAKREF) { return false }
    return (cjwTiFlag(ti) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0u8
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func markRefInChunk(c: CPointer<CjwChunk>, a: UInt32, g: UInt32): Unit {
    if (g_verify != 0u8) {
        g_vstats_heapRefs += 1u64
        return
    }
    unsafe {
        let bit = 1u64 << (g & 63u32)
        let word = CPointer<CPointer<UInt64>>(c).read(CHK_MARK_BITS) + Int64(g >> 6)
        let old = word.read(0)
        if ((old & bit) != 0u64) { return }
        word.write(0, old | bit)

        // 512 granules per block.
        let blk = CPointer<CPointer<CjwBlock>>(c).read(CHK_BLOCKS) + Int64(g >> 9)
        let half = CPointer<UInt16>(blk)
        half.write(BLK16_MARK_COUNT, half.read(BLK16_MARK_COUNT) + 1u16)
        let kind = CPointer<UInt8>(blk).read(BLK8_KIND)
        var bytes: UInt32 = 0u32
        if (kind == BK_SMALL) {
            bytes = UInt32(g_hotClassBytes.read(Int64(CPointer<UInt8>(blk).read(BLK8_CLS))))
        } else if (kind == BK_LARGE_HEAD) {
            bytes = CPointer<UInt32>(blk).read(BLK_RUN) << CJW_BLOCK_SHIFT
        }
        g_stats_lastMarkedObjects += 1u64
        g_stats_lastMarkedBytes += UInt64(bytes)

        if (checkHeaderAndIsLeaf(a, cjwObjTi(a))) { return }
        if (g_markSp == g_markCap && !growMarkStack()) { return }
        let entry = CPointer<UInt32>(p_markStack() + Int64(g_markSp))
        entry.write(0, a)
        entry.write(1, bytes)
        g_markSp += 1u32
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func growMarkStack(): Bool {
    unsafe {
        let newCap = if (g_markCap != 0u32) { g_markCap * 2u32 } else { 1024u32 }
        let buf = realloc(CPointer<Unit>(p_markStack()), UIntNative(newCap) * sizeOf<CjwMarkEntry>())
        if (buf.isNull()) {
            cjwFail(CJW_ERR_OOM, CJW_RC_UNSUPPORTED)
            return false
        }
        g_markStack = UInt32(buf.toUIntNative())
        g_markCap = newCap
        return true
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func markRef(refAddr: UInt32): Unit {
    if (refAddr == 0u32) { return }
    let c = findChunk(refAddr)
    if (c.isNull()) {
        if (g_verify != 0u8) { g_vstats_nonHeapRefs += 1u64 } else { g_stats_nonHeapRefsSeen += 1u64 }
        return
    }
    unsafe {
        let g = (refAddr - CPointer<UInt32>(c).read(CHK_BASE)) >> CJW_GRANULE_SHIFT
        if ((refAddr & (CJW_GRANULE - 1u32)) != 0u32 || !testBit(CPointer<CPointer<UInt64>>(c).read(CHK_ALLOC_BITS), g)) {
            cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
            return
        }
        markRefInChunk(c, refAddr, g)
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func untraceable(): Unit {
    if (g_verify != 0u8) {
        g_vstats_untraceable += 1u64
        return
    }
    cjwFail(CJW_ERR_UNSUPPORTED, CJW_RC_UNSUPPORTED)
}

// ---- Runtime GCTib Derivation for Instantiated Generics (CjWasmHeap.c:780-846) ----
// Stored in non-heap wasm linear memory so TypeInfo.gctib holds a valid 32-bit WasmPtr.
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func setDerivedSlot(bitsAddr: UInt32, slot: UInt32, size: UInt32): Bool {
    if (slot >= CJW_MAX_DERIVED_SLOTS || UInt64(slot + 1u32) * UInt64(CJW_GCTIB_SLOT_BYTES) > UInt64(size)) {
        return false
    }
    let byteAddr = bitsAddr + (slot >> 3)
    let cur = wasmReadU8(byteAddr)
    wasmWriteU8(byteAddr, cur | UInt8(1u32 << (slot & 7u32)))
    return true
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func ensureGCTibDepth(ti: UInt32, depth: Int32): UInt32 {
    let have = cjwTiGctib(ti)
    if (have != 0u32) { return have }
    if (depth > 32i32 || (cjwTiFlag(ti) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0u8) { return 0u32 }
    let kind = cjwTiKind(ti)
    if (kind == CJW_KIND_RAWARRAY || kind == CJW_KIND_VARRAY ||
        kind == CJW_KIND_GENERIC_TI || kind == CJW_KIND_GENERIC_CUSTOM) {
        return 0u32
    }
    let n = UInt32(wasmReadU16(ti + CJW_TI_FIELDNUM_OFFSET))
    let offs = wasmReadU32(ti + CJW_TI_OFFSETS_OFFSET)
    let source = wasmReadU32(ti + CJW_TI_SOURCE_GENERIC_OFFSET)
    let fields = wasmReadU32(ti + CJW_TI_FIELDS_OFFSET)
    let size = cjwTiSize(ti)
    if (source == 0u32 || offs == 0u32 || fields == 0u32 || n == 0u32 || size == 0u32) {
        return 0u32
    }
    let nBytes = ((size >> 2) + 7u32) >> 3
    let tibAddr = wasmAllocStatic(4u32 + nBytes)
    if (tibAddr == 0u32) { return 0u32 }
    wasmWriteU32(tibAddr, nBytes)
    let bitsAddr = tibAddr + 4u32

    var f: UInt32 = 0u32
    while (f < n) {
        let fti = wasmReadU32(fields + f * 4u32)
        if (fti == 0u32) { return 0u32 }
        let fk = cjwTiKind(fti)
        if (fk == CJW_KIND_NOTHING || fk == CJW_KIND_UNIT) {
            f += 1u32
            continue
        }
        let off = wasmReadU32(offs + f * 4u32)
        if (cjwKindIsRef(fk)) {
            if ((off & 3u32) != 0u32 || !setDerivedSlot(bitsAddr, off >> 2, size)) {
                return 0u32
            }
            f += 1u32
            continue
        }
        if ((cjwTiFlag(fti) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0u8) {
            f += 1u32
            continue
        }
        let sub = if (cjwKindIsStruct(fk)) { ensureGCTibDepth(fti, depth + 1i32) } else { 0u32 }
        if (sub == 0u32 || (off & 3u32) != 0u32) { return 0u32 }
        let subNBytes = wasmReadU32(sub)
        var i: UInt32 = 0u32
        while (i < subNBytes) {
            let b = wasmReadU8(sub + 4u32 + i)
            var j: UInt32 = 0u32
            while (j < 8u32) {
                if (((UInt32(b) >> j) & 1u32) != 0u32) {
                    if (!setDerivedSlot(bitsAddr, (off >> 2) + i * 8u32 + j, size)) {
                        return 0u32
                    }
                }
                j += 1u32
            }
            i += 1u32
        }
        f += 1u32
    }
    wasmWriteU32(ti + CJW_TI_GCTIB_OFFSET, tibAddr)
    g_stats_derivedGCTibs += 1u32
    return tibAddr
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_ti_ensure_gctib(ti: UInt32): UInt32 {
    return ensureGCTibDepth(ti, 0i32)
}

// ---- GCTib Tracing & Verifier Probes (CjWasmHeap.c:848-993) -------------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func tibMarks(gctib: UInt32, slot: UInt32): Bool {
    if (gctib == 0u32) { return false }
    let nBytes = wasmReadU32(gctib)
    if ((slot >> 3) >= nBytes) { return false }
    let b = wasmReadU8(gctib + 4u32 + (slot >> 3))
    return ((UInt32(b) >> (slot & 7u32)) & 1u32) != 0u32
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func probeUnmarked(gctib: UInt32, baseAddr: UInt32, limit: UInt32): Unit {
    var slot: UInt32 = 0u32
    while ((slot + 1u32) * CJW_GCTIB_SLOT_BYTES <= limit) {
        if (!tibMarks(gctib, slot)) {
            let v = wasmReadU32(baseAddr + slot * CJW_GCTIB_SLOT_BYTES)
            if (v != 0u32 && unsafe { cjw_heap_is_object(v) } != 0i32) {
                g_vstats_unmarkedHeapWords += 1u64
            }
        }
        slot += 1u32
    }
}

// Visits reference slots marked by gctib in [baseAddr, baseAddr + limit).
// skipSlot0 == true for WeakRef<T> during mark so `_value` (payload slot 0) is not kept strongly alive.
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func visitGCTibEx(gctib: UInt32, baseAddr: UInt32, limit: UInt32, skipSlot0: Bool): Unit {
    let nBytes = wasmReadU32(gctib)
    var i: UInt32 = 0u32
    while (i < nBytes) {
        var bits = UInt32(wasmReadU8(gctib + 4u32 + i))
        while (bits != 0u32) {
            let j = ctz32(bits)
            bits &= bits - 1u32
            if (skipSlot0 && i == 0u32 && j == 0u32) { continue }
            let off = (i * 8u32 + j) * CJW_GCTIB_SLOT_BYTES
            if (off + CJW_GCTIB_SLOT_BYTES > limit) {
                cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
                return
            }
            markRef(wasmReadU32(baseAddr + off))
        }
        i += 1u32
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func traceArray(obj: UInt32, ti: UInt32, objBytes: UInt32): Unit {
    let len = wasmReadI64(obj + CJW_ARRAY_LENGTH_OFFSET)
    let comp = cjwTiSuper(ti)
    let ck = cjwTiKind(comp)
    let content = obj + CJW_ARRAY_HEADER_SIZE
    let room = objBytes - CJW_ARRAY_HEADER_SIZE

    if (cjwKindIsRef(ck)) {
        if (ck == CJW_KIND_GENERIC_TI || ck == CJW_KIND_GENERIC_CUSTOM) {
            untraceable()
            return
        }
        if (UInt64(len) > UInt64(room >> 2)) {
            cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
            return
        }
        var i: Int64 = 0
        while (i < len) {
            markRef(wasmReadU32(content + UInt32(i) * 4u32))
            i += 1
        }
        return
    }
    if (cjwKindIsStruct(ck)) {
        if ((cjwTiFlag(comp) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0u8) {
            let w = cjwTiSize(comp)
            if (g_verify != 0u8 && w != 0u32 && UInt64(len) <= UInt64(room) && UInt64(len) * UInt64(w) <= UInt64(room)) {
                var i: Int64 = 0
                while (i < len) {
                    probeUnmarked(0u32, content + UInt32(i) * w, w)
                    i += 1
                }
            }
            return
        }
        let gctib = ensureGCTibDepth(comp, 0i32)
        if (gctib == 0u32) {
            untraceable()
            return
        }
        let elem = cjwTiSize(comp)
        if (elem == 0u32 || UInt64(len) > UInt64(room) || UInt64(len) * UInt64(elem) > UInt64(room)) {
            cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
            return
        }
        var i: Int64 = 0
        while (i < len) {
            let elemBase = content + UInt32(i) * elem
            visitGCTibEx(gctib, elemBase, elem, false)
            if (g_verify != 0u8) { probeUnmarked(gctib, elemBase, elem) }
            i += 1
        }
        return
    }
    if (ck == CJW_KIND_VARRAY || (cjwTiFlag(comp) & CJW_FLAG_HAS_REF_FIELD_BIT) != 0u8) {
        untraceable()
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func traceObject(refAddr: UInt32, objBytes: UInt32): Unit {
    let ti = cjwObjTi(refAddr)
    if (g_verify != 0u8) {
        let _ = checkHeaderAndIsLeaf(refAddr, ti)
    }
    let kind = cjwTiKind(ti)
    if (kind == CJW_KIND_RAWARRAY) {
        traceArray(refAddr, ti, objBytes)
        return
    }
    if (kind == CJW_KIND_VARRAY) {
        if ((cjwTiFlag(ti) & CJW_FLAG_HAS_REF_FIELD_BIT) != 0u8) { untraceable() }
        return
    }
    if (kind == CJW_KIND_WEAKREF && g_verify == 0u8) {
        unsafe {
            if (g_nWeakRefs == g_capWeakRefs) {
                let newCap = if (g_capWeakRefs != 0u32) { g_capWeakRefs * 2u32 } else { 64u32 }
                let buf = realloc(CPointer<Unit>(p_weakRefs()), UIntNative(newCap) * sizeOf<UInt32>())
                if (buf.isNull()) {
                    cjwFail(CJW_ERR_OOM, CJW_RC_UNSUPPORTED)
                    return
                }
                g_weakRefs = UInt32(CPointer<UInt32>(buf).toUIntNative())
                g_capWeakRefs = newCap
            }
            p_weakRefs().write(Int64(g_nWeakRefs), refAddr)
            g_nWeakRefs += 1u32
        }
    }
    if ((cjwTiFlag(ti) & CJW_FLAG_HAS_REF_FIELD_BIT) == 0u8) {
        if (g_verify != 0u8) {
            probeUnmarked(0u32, refAddr + CJW_OBJECT_HEADER_SIZE, objBytes - CJW_OBJECT_HEADER_SIZE)
        }
        return
    }
    let gctib = ensureGCTibDepth(ti, 0i32)
    if (gctib == 0u32) {
        untraceable()
        return
    }
    let skipWeakReferent = (kind == CJW_KIND_WEAKREF) && (g_verify == 0u8)
    visitGCTibEx(gctib, refAddr + CJW_OBJECT_HEADER_SIZE, objBytes - CJW_OBJECT_HEADER_SIZE, skipWeakReferent)
    if (g_verify != 0u8) {
        probeUnmarked(gctib, refAddr + CJW_OBJECT_HEADER_SIZE, objBytes - CJW_OBJECT_HEADER_SIZE)
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func drainMarkStack(): Unit {
    unsafe {
        while (g_markSp > 0u32) {
            g_markSp -= 1u32
            let entry = CPointer<UInt32>(p_markStack() + Int64(g_markSp))
            let obj = entry.read(0)
            let objBytes = entry.read(1)
            let ti = cjwObjTi(obj)
            let kind = cjwTiKind(ti)
            // Only a type with reference fields, a WeakRef or a reference array is ever pushed, so
            // every other kind needs just its GCTib.
            let gctib = cjwTiGctib(ti)
            if (gctib == 0u32 || kind == CJW_KIND_RAWARRAY || kind == CJW_KIND_WEAKREF || kind == CJW_KIND_VARRAY) {
                traceObject(obj, objBytes)
            } else {
                visitGCTibEx(gctib, obj + CJW_OBJECT_HEADER_SIZE, objBytes - CJW_OBJECT_HEADER_SIZE, false)
            }
        }
    }
}

// ---- WeakRef Clearing (CjWasmHeap.c:1212-1232) --------------------------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func clearWeakRefs(): Unit {
    unsafe {
        var i: UInt32 = 0u32
        while (i < g_nWeakRefs) {
            let w = p_weakRefs().read(Int64(i))
            let slotAddr = w + CJW_OBJECT_HEADER_SIZE
            let referent = wasmReadU32(slotAddr)
            if (referent != 0u32) {
                let c = findChunk(referent)
                if (!c.isNull()) {
                    let g = granuleOf(c, referent)
                    if ((referent & (CJW_GRANULE - 1u32)) != 0u32 || !testBit(c.read(0).allocBits, g)) {
                        cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
                        return
                    }
                    if (!testBit(c.read(0).markBits, g)) {
                        wasmWriteU32(slotAddr, 0u32)
                    }
                }
            }
            i += 1u32
        }
    }
    g_nWeakRefs = 0u32
}

// ---- Finalizers & Post-STW Drain Queue (CjWasmHeap.c:1238-1364) ---------------
// Returns 1-based indirect function table index, or 0 if type has no finalizer.
@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_finalizer_of(obj: UInt32): UInt32 {
    if (obj == 0u32) { return 0u32 }
    let ti = cjwObjTi(obj)
    if ((cjwTiFlag(ti) & CJW_FLAG_HAS_FINALIZER_BIT) == 0u8) { return 0u32 }
    let source = wasmReadU32(ti + CJW_TI_SOURCE_GENERIC_OFFSET)
    if (wasmReadU8(ti + CJW_TI_TYPEARGNUM_OFFSET) == 0u8) { return source }
    if (source == 0u32) { return 0u32 }
    return wasmReadU32(source + CJW_TT_FINALIZER_OFFSET)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_finalizer_register(obj: UInt32): Unit {
    if (obj == 0u32 || unsafe { cjw_finalizer_of(obj) } == 0u32) { return }
    unsafe {
        var i: UInt32 = 0u32
        while (i < g_nfinalizers) {
            if (p_finalizers().read(Int64(i)) == obj) { return }
            i += 1u32
        }
        if (g_nfinalizers == g_capFinalizers) {
            let cap = if (g_capFinalizers != 0u32) { g_capFinalizers * 2u32 } else { 64u32 }
            let buf = realloc(CPointer<Unit>(p_finalizers()), UIntNative(cap) * sizeOf<UInt32>())
            if (buf.isNull()) {
                cjwFail(CJW_ERR_OOM, CJW_RC_UNSUPPORTED)
                return
            }
            g_finalizers = UInt32(CPointer<UInt32>(buf).toUIntNative())
            g_capFinalizers = cap
        }
        // Reserve pending queue capacity up front: collection must not allocate (CjWasmHeap.c:1261-1268)
        let need = g_npending + g_nfinalizers + 1u32
        if (need > g_capPending) {
            var cap = if (g_capPending != 0u32) { g_capPending * 2u32 } else { 64u32 }
            while (cap < need) { cap *= 2u32 }
            let buf = realloc(CPointer<Unit>(p_pendingFinalizers()), UIntNative(cap) * sizeOf<UInt32>())
            if (buf.isNull()) {
                cjwFail(CJW_ERR_OOM, CJW_RC_UNSUPPORTED)
                return
            }
            g_pendingFinalizers = UInt32(CPointer<UInt32>(buf).toUIntNative())
            g_capPending = cap
        }
        p_finalizers().write(Int64(g_nfinalizers), obj)
        g_nfinalizers += 1u32
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func selectFinalizable(): Unit {
    unsafe {
        var kept: UInt32 = 0u32
        var pending = g_npending
        var i: UInt32 = 0u32
        while (i < g_nfinalizers) {
            let obj = p_finalizers().read(Int64(i))
            let c = findChunk(obj)
            if (c.isNull() || testBit(c.read(0).markBits, granuleOf(c, obj))) {
                p_finalizers().write(Int64(kept), obj)
                kept += 1u32
                i += 1u32
                continue
            }
            p_pendingFinalizers().write(Int64(pending), obj)
            pending += 1u32
            markRef(obj)
            i += 1u32
        }
        g_npending = pending
        g_nfinalizers = kept
    }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_finalizers_drain(): Unit {
    if (g_npending == 0u32 || g_inGc != 0u8 || g_draining != 0u8) { return }
    if (unsafe { cjw_in_exclusive_scope() }) { return }
    if (g_pendingHead >= g_npending) {
        g_pendingHead = 0u32
        g_npending = 0u32
        refreshFastBudget()
        return
    }
    g_draining = 1u8
    refreshFastBudget()
    unsafe {
        while (g_pendingHead < g_npending) {
            let obj = p_pendingFinalizers().read(Int64(g_pendingHead))
            g_pendingHead += 1u32
            // Pin active finalizer object across nested allocations/GC (mirrors frame.obj in CjWasmHeap.c:1320-1337)
            g_drainingObj = obj
            let method = cjw_finalizer_of(obj)
            if (method == 0u32) {
                g_drainingObj = 0u32
                g_draining = 0u8
                cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
                return
            }
            cjw_selfhost_invoke_finalizer(obj, method)
            g_drainingObj = 0u32
            // A finalizer can leave a new exclusive fiber suspended; keep the rest queued.
            if (g_pendingHead < g_npending && cjw_in_exclusive_scope()) {
                g_draining = 0u8
                refreshFastBudget()
                return
            }
            if (g_pendingHead >= 64u32 && g_pendingHead * 2u32 >= g_npending) {
                let rest = g_npending - g_pendingHead
                let _ = memmove(
                    CPointer<Unit>(p_pendingFinalizers()),
                    CPointer<Unit>(p_pendingFinalizers() + Int64(g_pendingHead)),
                    UIntNative(rest) * sizeOf<UInt32>()
                )
                g_pendingHead = 0u32
                g_npending = rest
            }
        }
        g_pendingHead = 0u32
        g_npending = 0u32
    }
    g_draining = 0u8
    refreshFastBudget()
}

// ---- Sweep & Bitmap Swap (CjWasmHeap.c:1092-1149) -----------------------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func poisonDeadCells(c: CPointer<CjwChunk>, b: UInt32): Unit {
    unsafe {
        let cVal = c.read(0)
        let cls = Int64(cVal.blocks.read(Int64(b)).cls)
        let cell = UInt32(p_classBytes().read(cls))
        let base = blockAddr(c, b)
        var i: UInt32 = 0u32
        while (i < CJW_BITMAP_WORDS) {
            let w = Int64(b * CJW_BITMAP_WORDS + i)
            var dead = cVal.allocBits.read(w) & (cVal.markBits.read(w) ^ 0xFFFFFFFFFFFFFFFFu64)
            while (dead != 0u64) {
                let g = i * 64u32 + ctz64(dead)
                wasmFillMem(base + g * CJW_GRANULE, CJW_POISON, cell)
                dead &= dead - 1u64
            }
            i += 1u32
        }
    }
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func sweepHeap(): UInt64 {
    unsafe {
        let tableBytes = UIntNative(CJW_NCLASSES) * sizeOf<CPointer<CjwBlock>>()
        let _ = memset(CPointer<Unit>(p_partialBlocks()), 0i32, tableBytes)
        let _ = memset(CPointer<Unit>(p_partialTails()), 0i32, tableBytes)
        var cls: UInt32 = 0u32
        while (cls < CJW_NCLASSES) {
            let cur = p_cursors() + Int64(cls)
            CPointer<UInt64>(cur).write(CUR64_FREE, 0u64)
            CPointer<UInt32>(cur).write(CUR_BLOCK, 0u32)
            cls += 1u32
        }

        var c = p_chunks()
        while (!c.isNull()) {
            let bitmaps = CPointer<CPointer<UInt64>>(c)
            let oldAlloc = bitmaps.read(CHK_ALLOC_BITS)
            let blocks = CPointer<CPointer<CjwBlock>>(c).read(CHK_BLOCKS)
            let nblocks = CPointer<UInt32>(c).read(CHK_NBLOCKS)
            var released: UInt32 = 0u32
            var dirtyCount: UInt32 = 0u32 // small blocks just before b whose old bits are not cleared yet
            var b: UInt32 = 0u32
            while (b < nblocks) {
                let blk = blocks + Int64(b)
                let kind = CPointer<UInt8>(blk).read(BLK8_KIND)
                if (kind == BK_SMALL) {
                    if (g_poison != 0u8) { poisonDeadCells(c, b) }
                    dirtyCount += 1u32
                    b += 1u32
                    let half = CPointer<UInt16>(blk)
                    let live = half.read(BLK16_MARK_COUNT)
                    half.write(BLK16_USED, live)
                    half.write(BLK16_MARK_COUNT, 0u16)
                    if (live == 0u16) {
                        CPointer<UInt8>(blk).write(BLK8_KIND, BK_FREE)
                        released += 1u32
                        continue
                    }
                    let k = Int64(CPointer<UInt8>(blk).read(BLK8_CLS))
                    if (live < p_classCells().read(k)) {
                        // Append: the allocator then refills partial blocks in address order.
                        CPointer<CPointer<CjwBlock>>(blk).write(BLK_NEXT, CPointer<CjwBlock>())
                        let tail = p_partialTails().read(k)
                        if (tail.isNull()) {
                            p_partialBlocks().write(k, blk)
                        } else {
                            CPointer<CPointer<CjwBlock>>(tail).write(BLK_NEXT, blk)
                        }
                        p_partialTails().write(k, blk)
                    }
                    if (released != 0u32) {
                        releaseRun(blk + (0 - Int64(released)), released)
                        released = 0u32
                    }
                    continue
                }
                clearOldBits(oldAlloc, b, dirtyCount)
                dirtyCount = 0u32
                // The run length of a large object or of a maximal free run. Read it before
                // releaseRun merges into that run.
                let n = CPointer<UInt32>(blk).read(BLK_RUN)
                if (kind == BK_LARGE_HEAD) {
                    oldAlloc.write(Int64(b * CJW_BITMAP_WORDS), 0u64)
                    if (CPointer<UInt16>(blk).read(BLK16_MARK_COUNT) == 0u16) {
                        if (g_poison != 0u8) {
                            wasmFillMem(blockAddr(c, b), CJW_POISON, n * CJW_BLOCK_BYTES)
                        }
                        var i: UInt32 = 0u32
                        while (i < n) {
                            CPointer<UInt8>(blk + Int64(i)).write(BLK8_KIND, BK_FREE)
                            i += 1u32
                        }
                        released += n
                        b += n
                        continue
                    }
                    CPointer<UInt16>(blk).write(BLK16_MARK_COUNT, 0u16)
                } else if (kind != BK_FREE || n == 0u32) {
                    cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
                    return 0u64
                }
                if (released != 0u32) {
                    releaseRun(blk + (0 - Int64(released)), released)
                    released = 0u32
                }
                b += n
            }
            clearOldBits(oldAlloc, nblocks, dirtyCount)
            if (released != 0u32) {
                releaseRun(blocks + Int64(nblocks - released), released)
            }
            // The mark bits become the allocation bits; the old bits are all zero again.
            bitmaps.write(CHK_ALLOC_BITS, bitmaps.read(CHK_MARK_BITS))
            bitmaps.write(CHK_MARK_BITS, oldAlloc)
            c = c.read(0).next
        }
    }
    return g_stats_liveBytes - g_stats_lastMarkedBytes
}

// Zeroes the bitmap words of the count blocks before block end.
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func clearOldBits(bits: CPointer<UInt64>, end: UInt32, count: UInt32): Unit {
    if (count == 0u32) { return }
    unsafe {
        let first = bits + Int64((end - count) * CJW_BITMAP_WORDS)
        let _ = memset(CPointer<Unit>(first), 0i32, UIntNative(count * CJW_BITMAP_WORDS) * sizeOf<UInt64>())
    }
}

// ---- Collection Policy & Entry Points (CjWasmHeap.c:1153-1463) ----------------
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func updateThreshold(): Unit {
    if (g_fixedThreshold != 0u8) { return }
    if (g_gogc == 0u32) {
        g_autoThreshold = 0u32
        return
    }
    var target = (g_stats_liveBytes * UInt64(g_gogc)) / 100u64
    if (target < UInt64(CJW_GC_DEFAULT_AUTO_THRESHOLD)) {
        target = UInt64(CJW_GC_DEFAULT_AUTO_THRESHOLD)
    }
    g_autoThreshold = if (target > 0xFFFFFFFFu64) { 0xFFFFFFFFu32 } else { UInt32(target) }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_gc_enable(): Unit {
    ensureHeap()
    unsafe {
        g_gcEvery = UInt8(cjw_selfhost_env(0u32))
        g_poison = UInt8(cjw_selfhost_env(1u32))
        g_redzone = UInt8(cjw_selfhost_env(3u32))
        if (g_collecting == 0u8) {
            g_gogc = cjw_selfhost_env(2u32)
            if (g_fixedThreshold == 0u8 && g_gogc == 0u32) { g_autoThreshold = 0u32 }
        }
    }
    g_collecting = 1u8
    refreshFastBudget()
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_gc_enabled(): Int32 {
    return Int32(g_collecting)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_gc_set_auto_threshold(bytes: UInt32): Unit {
    ensureHeap()
    g_fixedThreshold = 1u8
    g_autoThreshold = bytes
    refreshFastBudget()
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwGcSetPoison(enabled: UInt8): Unit {
    g_poison = enabled
}

// Internal stop-the-world collection (CjWasmHeap.c:1373-1415)
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjwCollectInternal(): UInt64 {
    if (g_collecting == 0u8) { return 0u64 } // I-BOOT: nothing collects before cjw_gc_enable
    if (g_inGc != 0u8) {
        cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
        return 0u64
    }
    g_inGc = 1u8
    refreshFastBudget()
    let startUs = unsafe { cjw_selfhost_now_us() }
    g_gcMemEnd = UInt64(wasmMemorySizePages()) * UInt64(CJW_WASM_PAGE)
    updateStaticTiLimit()
    unsafe { cjw_selfhost_gc_hook(0i32) }
    g_stats_lastMarkedObjects = 0u64
    g_stats_lastMarkedBytes = 0u64
    g_markSp = 0u32
    g_nWeakRefs = 0u32

    // Phase 1: Strong roots + transitive mark
    markAllRoots()
    drainMarkStack()

    // Phase 2: Clear weak refs before finalizer resurrection (mirrors ZGC ReferenceProcessor)
    clearWeakRefs()

    // Phase 3: Rescue unreachable finalizable objects into pendingFinalizers & mark their subgraphs
    selectFinalizable()
    drainMarkStack()

    // Phase 4: Clear any weak refs discovered inside resurrected finalizer subgraphs
    clearWeakRefs()

    // Phase 5: Non-moving sweep, free-run coalescing, and allocBits/markBits swap
    let freed = sweepHeap()
    g_stats_liveBytes -= freed
    g_stats_freedBytesTotal += freed
    g_stats_lastFreedBytes = freed
    g_stats_collections += 1u32
    g_sinceGc = 0u64
    g_growFirst = if (g_stats_liveBytes > g_stats_heapBytes / 2u64) { 1u8 } else { 0u8 }
    updateThreshold()
    g_gcTimeUs += unsafe { cjw_selfhost_now_us() } - startUs
    unsafe { cjw_selfhost_gc_hook(1i32) }
    g_inGc = 0u8
    refreshFastBudget()
    return freed
}

// Public full GC + post-STW finalizer drain (CjWasmHeap.c:1366-1371)
@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_gc_collect(): UInt32 {
    let freed = cjwCollectInternal()
    unsafe { cjw_finalizers_drain() }
    return UInt32(freed)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_collect(): Unit {
    unsafe { let _ = cjw_gc_collect() }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_arena_bytes(): UInt32 {
    flushFastBytes()
    return UInt32(g_stats_liveBytes)
}

// The self-hosted heap has no per-thread buffers to return.
@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_tlab_return(_: UInt32): Unit {}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_gc_in_progress(): Int32 {
    return Int32(g_inGc)
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_runtime_gc_count(): UInt32 { return g_stats_collections }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_runtime_live_bytes(): UInt32 { return UInt32(g_stats_liveBytes) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_runtime_heap_bytes(): UInt32 { return UInt32(g_stats_heapBytes) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_gc_get_stats(out: CPointer<CjwGcStatsAbi>): Unit {
    flushFastBytes()
    var abi = CjwGcStatsAbi()
    abi.heapBytes = UInt32(g_stats_heapBytes)
    abi.liveBytes = UInt32(g_stats_liveBytes)
    abi.allocatedBytesTotal = UInt32(g_stats_allocatedBytesTotal)
    abi.freedBytesTotal = UInt32(g_stats_freedBytesTotal)
    abi.lastFreedBytes = UInt32(g_stats_lastFreedBytes)
    abi.lastMarkedObjects = UInt32(g_stats_lastMarkedObjects)
    abi.lastMarkedBytes = UInt32(g_stats_lastMarkedBytes)
    abi.nonHeapRefsSeen = UInt32(g_stats_nonHeapRefsSeen)
    abi.gcTimeUs = g_gcTimeUs
    abi.collections = g_stats_collections
    abi.chunks = g_stats_chunks
    abi.derivedGCTibs = g_stats_derivedGCTibs
    unsafe { out.write(0, abi) }
}

// Heap Verifier (CjWasmHeap.c:1432-1463)
@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_gc_verify_heap(out: CPointer<CjwHeapVerifyStatsAbi>): Unit {
    ensureHeap()
    if (g_inGc != 0u8) {
        cjwFail(CJW_ERR_INTEGRITY, CJW_RC_GC_INTEGRITY)
        return
    }
    g_inGc = 1u8
    refreshFastBudget()
    g_gcMemEnd = UInt64(wasmMemorySizePages()) * UInt64(CJW_WASM_PAGE)
    updateStaticTiLimit()
    g_verify = 1u8
    g_vstats_objects = 0u64
    g_vstats_heapRefs = 0u64
    g_vstats_nonHeapRefs = 0u64
    g_vstats_untraceable = 0u64
    g_vstats_unmarkedHeapWords = 0u64
    unsafe {
        var c = p_chunks()
        while (!c.isNull()) {
            let cVal = c.read(0)
            var b: UInt32 = 0u32
            while (b < cVal.nblocks) {
                let blk = cVal.blocks.read(Int64(b))
                let start = blockAddr(c, b)
                if (blk.kind == BK_SMALL) {
                    let cell = UInt32(p_classBytes().read(Int64(blk.cls)))
                    let ncells = UInt32(p_classCells().read(Int64(blk.cls)))
                    var i: UInt32 = 0u32
                    while (i < ncells) {
                        let a = start + i * cell
                        if (testBit(cVal.allocBits, granuleOf(c, a))) {
                            g_vstats_objects += 1u64
                            traceObject(a, cell)
                        }
                        i += 1u32
                    }
                } else if (blk.kind == BK_LARGE_HEAD && testBit(cVal.allocBits, granuleOf(c, start))) {
                    g_vstats_objects += 1u64
                    traceObject(start, blk.run * CJW_BLOCK_BYTES)
                }
                b += 1u32
            }
            c = cVal.next
        }
    }
    g_verify = 0u8
    g_inGc = 0u8
    refreshFastBudget()
    var abi = CjwHeapVerifyStatsAbi()
    abi.objects = UInt32(g_vstats_objects)
    abi.heapRefs = UInt32(g_vstats_heapRefs)
    abi.nonHeapRefs = UInt32(g_vstats_nonHeapRefs)
    abi.untraceable = UInt32(g_vstats_untraceable)
    abi.unmarkedHeapWords = UInt32(g_vstats_unmarkedHeapWords)
    unsafe { out.write(0, abi) }
}

// ---- Typed views of the address globals ----
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_markStack(): CPointer<CjwMarkEntry> { return CPointer<CjwMarkEntry>(wasmMemPtr(g_markStack)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_weakRefs(): CPointer<UInt32> { return CPointer<UInt32>(wasmMemPtr(g_weakRefs)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_finalizers(): CPointer<UInt32> { return CPointer<UInt32>(wasmMemPtr(g_finalizers)) }

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func p_pendingFinalizers(): CPointer<UInt32> { return CPointer<UInt32>(wasmMemPtr(g_pendingFinalizers)) }
