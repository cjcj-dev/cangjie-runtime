// Pure-Cangjie single-threaded Wasm32 runtime ABI helpers.
// These are the allocation-free reference, generic-value, array-copy, and GC
// query entry points that used to live in CjWasmRuntime.c.
package rt_wasm

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func runtimeFail(exitCode: Int32): Unit {
    cjwFail(CJW_ERR_UNSUPPORTED, exitCode)
    unsafe { _exit(exitCode) }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func cjw_unsupported(_: UInt32, code: Int32): Unit {
    runtimeFail(code)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ReadRefField(_: UInt32, field: UInt32): UInt32 { return wasmReadU32(field) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ReadWeakRef(_: UInt32, field: UInt32): UInt32 { return wasmReadU32(field) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_WriteRefField(ref: UInt32, _: UInt32, field: UInt32): Unit { wasmWriteU32(field, ref) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_WriteRefField_Strong(ref: UInt32, _: UInt32, field: UInt32): Unit { wasmWriteU32(field, ref) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_WriteRefField_Weak(ref: UInt32, _: UInt32, field: UInt32): Unit { wasmWriteU32(field, ref) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_AtomicReadReference(_: UInt32, field: UInt32, _: Int32): UInt32 { return wasmReadU32(field) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_AtomicWriteReference(ref: UInt32, _: UInt32, field: UInt32, _: Int32): Unit { wasmWriteU32(field, ref) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_AtomicSwapReference(ref: UInt32, _: UInt32, field: UInt32, _: Int32): UInt32 {
    let old = wasmReadU32(field)
    wasmWriteU32(field, ref)
    return old
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_AtomicCompareAndSwapReference(oldRef: UInt32, newRef: UInt32, _: UInt32,
    field: UInt32, _: Int32, _: Int32): Bool {
    let observed = wasmReadU32(field)
    if (observed != oldRef) { return false }
    wasmWriteU32(field, newRef)
    return true
}

@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
func copyBytes(dst: UInt32, src: UInt32, n: UInt32): Unit {
    if (n == 0u32 || dst == src) { return }
    unsafe { let _ = memmove(CPointer<Unit>(wasmMemPtr(dst)), CPointer<Unit>(wasmMemPtr(src)), UIntNative(n)) }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_WriteStructField(_: UInt32, dst: UInt32, dstLen: UInt32, src: UInt32,
    srcLen: UInt32, _: UInt32): Unit { copyBytes(dst, src, if (srcLen < dstLen) { srcLen } else { dstLen }) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ReadStructField(dst: UInt32, _: UInt32, src: UInt32, size: UInt32, _: UInt32): Unit {
    copyBytes(dst, src, size)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_WriteGeneric(_: UInt32, fieldPtr: UInt32, src: UInt32, size: UInt32): Unit {
    if (src != 0u32) { copyBytes(fieldPtr, src + CJW_OBJECT_HEADER_SIZE, size) }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ReadGeneric(dst: UInt32, _: UInt32, fieldPtr: UInt32, size: UInt32): Unit {
    copyBytes(dst + CJW_OBJECT_HEADER_SIZE, fieldPtr, size)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_WriteGenericPayload(dst: UInt32, src: UInt32, size: UInt32): Unit {
    copyBytes(dst, src + CJW_OBJECT_HEADER_SIZE, size)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ReadGenericPayload(dst: UInt32, obj: UInt32, size: UInt32): Unit {
    copyBytes(dst + CJW_OBJECT_HEADER_SIZE, obj, size)
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_StringDedupCanonical(_: UInt32, candidate: UInt32): UInt32 { return candidate }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func SetDebugLocation(): Unit {}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_LLVM_BlackHole(p: UInt32): UInt32 { return p }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_AssignGeneric(dst: UInt32, src: UInt32, typeInfo: UInt32): Unit {
    if (dst == 0u32 || src == 0u32 || typeInfo == 0u32) { return }
    let size = cjwTiSize(typeInfo)
    if (size > CJW_OBJECT_HEADER_SIZE) { copyBytes(dst + CJW_OBJECT_HEADER_SIZE, src + CJW_OBJECT_HEADER_SIZE, size - CJW_OBJECT_HEADER_SIZE) }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ArrayCopyGeneric(_: UInt32, dstField: UInt32, dstSize: UInt32, _: UInt32,
    srcField: UInt32, srcSize: UInt32): Unit { copyBytes(dstField, srcField, if (srcSize < dstSize) { srcSize } else { dstSize }) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ReadStaticStruct(dst: UInt32, dstSize: UInt32, src: UInt32, srcSize: UInt32, _: UInt32): Unit {
    copyBytes(dst, src, if (srcSize < dstSize) { srcSize } else { dstSize })
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_WriteStaticStruct(dst: UInt32, dstSize: UInt32, src: UInt32, srcSize: UInt32, _: UInt32): Unit {
    copyBytes(dst, src, if (srcSize < dstSize) { srcSize } else { dstSize })
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ArrayCopyRef(_: UInt32, dstField: UInt32, dstSize: UInt32, _: UInt32,
    srcField: UInt32, srcSize: UInt32): Unit { copyBytes(dstField, srcField, if (srcSize < dstSize) { srcSize } else { dstSize }) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ArrayCopyStruct(_: UInt32, dstField: UInt32, dstSize: UInt32, _: UInt32,
    srcField: UInt32, srcSize: UInt32): Unit { copyBytes(dstField, srcField, if (srcSize < dstSize) { srcSize } else { dstSize }) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_AcquireRawData(array: UInt32, isCopy: UInt32): UInt32 {
    wasmWriteU8(isCopy, 0u8)
    return array + CJW_ARRAY_HEADER_SIZE
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_ReleaseRawData(_: UInt32, _: UInt32, _: Int32): Unit {}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_InvokeGC(_: Bool): Unit { unsafe { let _ = cjw_gc_collect() } }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_InvokeGCImpl(_: Bool): Unit { unsafe { let _ = cjw_gc_collect() } }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_GetGCCount(): UIntNative {
    unsafe {
        return UIntNative(cjw_runtime_gc_count())
    }
}

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_GetAllocatedHeapSize(): UIntNative { return UIntNative(cjw_runtime_live_bytes()) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_GetRealHeapSize(): IntNative { return IntNative(cjw_runtime_live_bytes()) }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_IsGCRunning(): Bool { unsafe { return cjw_gc_in_progress() != 0i32 } }

@C
@NoHeapAlloc
@NoStackGrow
@OverflowWrapping
public func CJ_MCC_SetGCThreshold(threshold: UInt64): Unit { unsafe { cjw_gc_set_auto_threshold(UInt32(threshold)) } }

