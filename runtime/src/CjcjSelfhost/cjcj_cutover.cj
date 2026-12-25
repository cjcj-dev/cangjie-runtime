// Pure-Cangjie runtime entrypoints linked into libcangjie-runtime.so when
// CJCJ_SELFHOST_RUNTIME=ON (runtime/src/CjcjSelfhost/CMakeLists.txt).
//
// Compiled with `cjc --freestanding` (no std.core prelude, no runtime hooks,
// no GC statepoints) on top of cjcj-runtime `rt_obj`, whose TypeInfoRaw /
// StateWord mirrors are the layout source of truth here. Every function below
// replaces a C++ definition that CompilerCalls.cpp compiles out under
// CJCJ_SELFHOST_RUNTIME; the C++ anchor of each is cited beside it.
//
// Contract: every export is a plain C-ABI leaf. It reads the object header or
// TypeInfo words only, never allocates, never blocks, never calls back into
// the C++ runtime, and is safe from any thread state (mutator, GC worker,
// native).
//
// `MCC_*` twins keep the exported surface byte-identical to the C++ build
// (export.map exports `*`); nothing inside the runtime references them.

package cjcj_cutover

import rt_obj.{
    TypeInfoRaw, stateWordBitsTypeInfoAddr, TI64_NAME_OFFSET, TI64_TYPE_OFFSET, TI64_TYPE_ARGS_OFFSET,
    TI64_SUPER_OFFSET, typeKindIsClass, typeKindIsInterface, typeKindIsStruct, typeKindIsTuple, typeKindIsEnum,
    typeKindIsTempEnum, typeKindIsFunc, typeKindIsGeneric, typeKindIsPrimitiveType,
    typeKindIsReflectUnsupportedType
}

// Raw word reads at fixed TypeInfo offsets (rt_obj TI64_* == MClass.h TypeInfo layout,
// pinned by TypeInfoLayoutCheck). No TypeInfoRaw value is materialized: struct methods
// carry a hidden `this` TypeInfo argument that --freestanding does not emit.
@Frozen
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
func at<T>(p: CPointer<TypeInfoRaw>, off: UIntNative): CPointer<T> where T <: CType {
    return CPointer<T>(unsafe { CPointer<UInt8>(p) + Int64(off) })
}

@Frozen
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
func kindOf(p: CPointer<TypeInfoRaw>): Int8 {
    return unsafe { at<Int8>(p, TI64_TYPE_OFFSET).read() }
}

@Frozen
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
func headerTypeInfo(obj: CPointer<UInt64>): CPointer<TypeInfoRaw> {
    let addr = stateWordBitsTypeInfoAddr(unsafe { obj.read() })
    return CPointer<TypeInfoRaw>(unsafe { CPointer<UInt8>() + Int64(addr) })
}

// CompilerCalls.cpp:475-479 MCC_GetObjClass -> BaseObject::GetTypeInfo
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_GetObjClass(obj: CPointer<UInt64>): CPointer<TypeInfoRaw> {
    return headerTypeInfo(obj)
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_GetObjClass(obj: CPointer<UInt64>): CPointer<TypeInfoRaw> {
    return headerTypeInfo(obj)
}

// CompilerCalls.cpp:481 MCC_GetTypeForAny
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_GetTypeForAny(obj: CPointer<UInt64>): CPointer<TypeInfoRaw> {
    return headerTypeInfo(obj)
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_GetTypeForAny(obj: CPointer<UInt64>): CPointer<TypeInfoRaw> {
    return headerTypeInfo(obj)
}

// CompilerCalls.cpp MCC_GetTypeName -> TypeInfo::GetName (MClass.inline.h:84)
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_GetTypeName(p: CPointer<TypeInfoRaw>): CPointer<UInt8> {
    return unsafe { at<CPointer<UInt8>>(p, TI64_NAME_OFFSET).read() }
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_GetTypeName(p: CPointer<TypeInfoRaw>): CPointer<UInt8> {
    return unsafe { at<CPointer<UInt8>>(p, TI64_NAME_OFFSET).read() }
}

// CompilerCalls.cpp MCC_IsInterface -> MClass.inline.h:126
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_IsInterface(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsInterface(kindOf(p))
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_IsInterface(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsInterface(kindOf(p))
}

// CompilerCalls.cpp MCC_IsClass -> MClass.inline.h:128-134
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_IsClass(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsClass(kindOf(p))
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_IsClass(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsClass(kindOf(p))
}

// CompilerCalls.cpp MCC_IsStruct -> MClass.inline.h:158
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_IsStruct(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsStruct(kindOf(p))
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_IsStruct(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsStruct(kindOf(p))
}

// CompilerCalls.cpp MCC_IsPrimitive -> MClass.inline.h:214-217
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_IsPrimitive(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsPrimitiveType(kindOf(p))
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_IsPrimitive(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsPrimitiveType(kindOf(p))
}

// CompilerCalls.cpp MCC_IsGeneric -> MClass.inline.h:197-200
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_IsGeneric(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsGeneric(kindOf(p))
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_IsGeneric(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsGeneric(kindOf(p))
}

// CompilerCalls.cpp MCC_IsEnum: IsEnum() || IsTempEnum()
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_IsEnum(p: CPointer<TypeInfoRaw>): Bool {
    let k = kindOf(p)
    return typeKindIsEnum(k) || typeKindIsTempEnum(k)
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_IsEnum(p: CPointer<TypeInfoRaw>): Bool {
    let k = kindOf(p)
    return typeKindIsEnum(k) || typeKindIsTempEnum(k)
}

// CompilerCalls.cpp MCC_IsFunction: IsFunc() || super && super->IsFunc()
@Frozen
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
func isFunctionImpl(p: CPointer<TypeInfoRaw>): Bool {
    if (typeKindIsFunc(kindOf(p))) {
        return true
    }
    let sup = unsafe { at<CPointer<TypeInfoRaw>>(p, TI64_SUPER_OFFSET).read() }
    if (sup.isNull()) {
        return false
    }
    return typeKindIsFunc(kindOf(sup))
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_IsFunction(p: CPointer<TypeInfoRaw>): Bool {
    return isFunctionImpl(p)
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_IsFunction(p: CPointer<TypeInfoRaw>): Bool {
    return isFunctionImpl(p)
}

// CompilerCalls.cpp MCC_IsTuple -> MClass.inline.h:148
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_IsTuple(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsTuple(kindOf(p))
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_IsTuple(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsTuple(kindOf(p))
}

// CompilerCalls.cpp MCC_IsReflectUnsupportedType -> MClass.inline.h:202-205
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_IsReflectUnsupportedType(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsReflectUnsupportedType(kindOf(p))
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_IsReflectUnsupportedType(p: CPointer<TypeInfoRaw>): Bool {
    return typeKindIsReflectUnsupportedType(kindOf(p))
}

// CompilerCalls.cpp MCC_GetTypeArgs -> MClass.h:1165
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_GetTypeArgs(p: CPointer<TypeInfoRaw>): CPointer<CPointer<TypeInfoRaw>> {
    return unsafe { at<CPointer<CPointer<TypeInfoRaw>>>(p, TI64_TYPE_ARGS_OFFSET).read() }
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_GetTypeArgs(p: CPointer<TypeInfoRaw>): CPointer<CPointer<TypeInfoRaw>> {
    return unsafe { at<CPointer<CPointer<TypeInfoRaw>>>(p, TI64_TYPE_ARGS_OFFSET).read() }
}

// CompilerCalls.cpp MCC_GetSuperTypeInfo -> MClass.inline.h:274
@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func CJ_MCC_GetSuperTypeInfo(p: CPointer<TypeInfoRaw>): CPointer<TypeInfoRaw> {
    return unsafe { at<CPointer<TypeInfoRaw>>(p, TI64_SUPER_OFFSET).read() }
}

@C
@NoHeapAlloc
@NoStackGrow
@NoWriteBarrierRec
@OverflowWrapping
public func MCC_GetSuperTypeInfo(p: CPointer<TypeInfoRaw>): CPointer<TypeInfoRaw> {
    return unsafe { at<CPointer<TypeInfoRaw>>(p, TI64_SUPER_OFFSET).read() }
}
