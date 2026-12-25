/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.reflect

// Array strip baseptr for intrinsic function: include/cangjie/CodeGen/CGUtils.h: REFLECT_INTRINSIC_FUNC

// TypeInfo leaf queries
//
// On the 64-bit cjnative targets these are plain Cangjie loads at the fixed TypeInfo
// offsets, so they inline into their callers instead of calling CJ_MCC_*.
// TypeInfoLayoutCheck in runtime/src/ObjectModel/MClass.cpp asserts these offsets, and
// runtime/src/CjcjSelfhost/cjcj_cutover.cj reads the same ones. Every other target has a
// different TypeInfo layout and keeps the runtime entry points.
@When[arch == "x86_64" || arch == "aarch64"]
const TYPE_INFO_KIND_OFFSET: Int64 = 8

@When[arch == "x86_64" || arch == "aarch64"]
const TYPE_INFO_TYPE_ARGS_OFFSET: Int64 = 48

@When[arch == "x86_64" || arch == "aarch64"]
const TYPE_INFO_SUPER_OFFSET: Int64 = 64

// Values of TypeKind (runtime/src/ObjectModel/MClass.h).
const TYPE_KIND_CLASS: Int8 = -128
const TYPE_KIND_INTERFACE: Int8 = -127
const TYPE_KIND_FUNC: Int8 = -125
const TYPE_KIND_TEMP_ENUM: Int8 = -124
const TYPE_KIND_WEAKREF_CLASS: Int8 = -123
const TYPE_KIND_FOREIGN_PROXY: Int8 = -122
const TYPE_KIND_EXPORTED_REF: Int8 = -121
const TYPE_KIND_FINALREF_CLASS: Int8 = -120
const TYPE_KIND_GENERIC_CUSTOM: Int8 = -2
const TYPE_KIND_GENERIC_TI: Int8 = -1
const TYPE_KIND_NOTHING: Int8 = 0
const TYPE_KIND_CFUNC: Int8 = 19
const TYPE_KIND_VARRAY: Int8 = 20
const TYPE_KIND_TUPLE: Int8 = 21
const TYPE_KIND_STRUCT: Int8 = 22
const TYPE_KIND_ENUM: Int8 = 23

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func typeKindOf(ti: CPointer<Unit>): Int8 {
    unsafe { (CPointer<Int8>(ti) + TYPE_INFO_KIND_OFFSET).read() }
}

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func typeInfoWord(ti: CPointer<Unit>, offset: Int64): CPointer<Unit> {
    unsafe { CPointer<CPointer<Unit>>(CPointer<UInt8>(ti) + offset).read() }
}

// TypeInfo
@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func isInterface(ti: CPointer<Unit>): Bool

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func isInterface(ti: CPointer<Unit>): Bool {
    typeKindOf(ti) == TYPE_KIND_INTERFACE
}

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func isStruct(ti: CPointer<Unit>): Bool

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func isStruct(ti: CPointer<Unit>): Bool {
    typeKindOf(ti) == TYPE_KIND_STRUCT
}

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func isPrimitive(ti: CPointer<Unit>): Bool

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func isPrimitive(ti: CPointer<Unit>): Bool {
    let kind = typeKindOf(ti)
    kind >= TYPE_KIND_NOTHING && kind <= TYPE_KIND_CFUNC
}

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func isClass(ti: CPointer<Unit>): Bool

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func isClass(ti: CPointer<Unit>): Bool {
    let kind = typeKindOf(ti)
    kind == TYPE_KIND_CLASS || kind == TYPE_KIND_TEMP_ENUM || kind == TYPE_KIND_WEAKREF_CLASS ||
        kind == TYPE_KIND_FINALREF_CLASS || kind == TYPE_KIND_EXPORTED_REF || kind == TYPE_KIND_FOREIGN_PROXY
}

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func isTuple(ti: CPointer<Unit>): Bool

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func isTuple(ti: CPointer<Unit>): Bool {
    typeKindOf(ti) == TYPE_KIND_TUPLE
}

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func isFunction(ti: CPointer<Unit>): Bool

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func isFunction(ti: CPointer<Unit>): Bool {
    if (typeKindOf(ti) == TYPE_KIND_FUNC) {
        return true
    }
    let superTi = typeInfoWord(ti, TYPE_INFO_SUPER_OFFSET)
    !superTi.isNull() && typeKindOf(superTi) == TYPE_KIND_FUNC
}

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func isEnum(ti: CPointer<Unit>): Bool

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func isEnum(ti: CPointer<Unit>): Bool {
    let kind = typeKindOf(ti)
    kind == TYPE_KIND_ENUM || kind == TYPE_KIND_TEMP_ENUM
}

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func isGeneric(ti: CPointer<Unit>): Bool

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func isGeneric(ti: CPointer<Unit>): Bool {
    let kind = typeKindOf(ti)
    kind == TYPE_KIND_GENERIC_TI || kind == TYPE_KIND_GENERIC_CUSTOM
}

@Intrinsic
func isBox(ti: CPointer<Unit>): Bool

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func getTypeArgs(ti: CPointer<Unit>): CPointer<Unit>

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func getTypeArgs(ti: CPointer<Unit>): CPointer<Unit> {
    typeInfoWord(ti, TYPE_INFO_TYPE_ARGS_OFFSET)
}

@Intrinsic
func getOrCreateTypeInfoForReflect(typeTemplate: CPointer<Unit>, typeArgs: Array<CPointer<Unit>>): CPointer<Unit>

@Intrinsic
func getTypeTemplate(name: CPointer<UInt8>): CPointer<Unit>

@Intrinsic
func checkMethodActualArgs(methodInfo: CPointer<Unit>, genericTypeArgs: Array<CPointer<Unit>>, args: Array<Any>): Bool

@Intrinsic
func methodEntryPointIsNull(methodInfo: CPointer<Unit>): Bool

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func isReflectUnsupportedType(ti: CPointer<Unit>): Bool

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func isReflectUnsupportedType(ti: CPointer<Unit>): Bool {
    typeKindOf(ti) == TYPE_KIND_VARRAY
}

@Intrinsic
func getTypeForAny(obj: Any): CPointer<Unit>

@Intrinsic
func getTypeByMangledName<T>(): CPointer<Unit>

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func getTypeName(obj: CPointer<Unit>): CPointer<UInt8>

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func getTypeName(obj: CPointer<Unit>): CPointer<UInt8> {
    unsafe { CPointer<CPointer<UInt8>>(obj).read() }
}

@Intrinsic
func getTypeByQualifiedName(qualifiedName: CPointer<UInt8>): CPointer<Unit>

@Intrinsic
func getTypeQualifiedNameLength(ti: CPointer<Unit>): UInt32

@Intrinsic
func getTypeQualifiedName(ti: CPointer<Unit>, name: CPointer<UInt8>): Unit

@Intrinsic
func getNumOfInterface(ti: CPointer<Unit>): UInt32

@Intrinsic
func getInterface(ti: CPointer<Unit>, index: UInt32): CPointer<Unit>

@Intrinsic
func isSubType(ti: CPointer<Unit>, superTypeclassInfo: CPointer<Unit>): Bool
// return modifier flags, parsed in enum ModifierInfo
@Intrinsic
func getTypeInfoModifier(ti: CPointer<Unit>): UInt32

@Intrinsic
func getTypeInfoAnnotations(ti: CPointer<Unit>, arrayTi: CPointer<Unit>): Any

// ClassTypeInfo
@Intrinsic
func getObjClass(obj: Object): CPointer<Unit>

@When[arch != "x86_64" && arch != "aarch64"]
@Intrinsic
func getSuperTypeInfo(ti: CPointer<Unit>): CPointer<Unit>

@When[arch == "x86_64" || arch == "aarch64"]
@Frozen
func getSuperTypeInfo(ti: CPointer<Unit>): CPointer<Unit> {
    typeInfoWord(ti, TYPE_INFO_SUPER_OFFSET)
}

// InstanceFunctionInfo & StaticFunctionInfo
@Intrinsic
func getNumOfInstanceMethodInfos(ti: CPointer<Unit>): UInt32

@Intrinsic
func getInstanceMethodInfo(ti: CPointer<Unit>, index: UInt32): CPointer<Unit>

@Intrinsic
func getNumOfStaticMethodInfos(ti: CPointer<Unit>): UInt32

@Intrinsic
func getStaticMethodInfo(ti: CPointer<Unit>, index: UInt32): CPointer<Unit>

@Intrinsic
func getMethodName(methodInfo: CPointer<Unit>): CPointer<UInt8>

@Intrinsic
func getParameterInfo(methodInfo: CPointer<Unit>, index: UInt32): CPointer<Unit>

@Intrinsic
func getMethodReturnType(methodInfo: CPointer<Unit>): CPointer<Unit>

@Intrinsic
func getMethodModifier(methodInfo: CPointer<Unit>): UInt32

@Intrinsic
func getMethodAnnotations(methodInfo: CPointer<Unit>, arrayTi: CPointer<Unit>): Any

@Intrinsic
func getNumOfActualParameters(methodInfo: CPointer<Unit>): UInt32

@Intrinsic
func getNumOfGenericParameters(methodInfo: CPointer<Unit>): UInt32

@Intrinsic
func getActualParameterInfo(methodInfo: CPointer<Unit>, idx: UInt32): CPointer<Unit>

@Intrinsic
func getGenericParameterInfo(methodInfo: CPointer<Unit>, idx: UInt32): CPointer<Unit>
// InstanceVariableInfo & StaticVariableInfo
@Intrinsic
func getNumOfInstanceFieldInfos(ti: CPointer<Unit>): UInt32

@Intrinsic
func getInstanceFieldInfo(ti: CPointer<Unit>, index: UInt32): CPointer<Unit>

@Intrinsic
func getNumOfStaticFieldInfos(ti: CPointer<Unit>): UInt32

@Intrinsic
func getStaticFieldInfo(ti: CPointer<Unit>, index: UInt32): CPointer<Unit>

@Intrinsic
func getStaticFieldName(fieldInfo: CPointer<Unit>): CPointer<UInt8>

@Intrinsic
func getStaticFieldType(fieldInfo: CPointer<Unit>): CPointer<Unit>

@Intrinsic
func getStaticFieldAnnotations(fieldInfo: CPointer<Unit>, arrayTi: CPointer<Unit>): Any

@Intrinsic
func getInstanceFieldName(fieldInfo: CPointer<Unit>, declaringTypeInfo: CPointer<Unit>): CPointer<UInt8>

@Intrinsic
func getInstanceFieldType(fieldInfo: CPointer<Unit>, declaringTypeInfo: CPointer<Unit>): CPointer<Unit>

@Intrinsic
func getInstanceFieldModifier(fieldInfo: CPointer<Unit>): UInt32

@Intrinsic
func getStaticFieldModifier(fieldInfo: CPointer<Unit>): UInt32

@Intrinsic
func getInstanceFieldAnnotations(fieldInfo: CPointer<Unit>, arrayTi: CPointer<Unit>): Any

@Intrinsic
func getInstanceFieldValue(fieldInfo: CPointer<Unit>, declaringTypeInfo: CPointer<Unit>, instance: Any): Any

@Intrinsic
func setInstanceFieldValue(fieldInfo: CPointer<Unit>, declaringTypeInfo: CPointer<Unit>, instance: Any, value: Any): Unit

@Intrinsic
func getStaticFieldValue(fieldInfo: CPointer<Unit>): Any

@Intrinsic
func setStaticFieldValue(fieldInfo: CPointer<Unit>, value: Any): Unit

// ParameterInfo
@Intrinsic
func getParameterIndex(parameterInfo: CPointer<Unit>): UInt32

@Intrinsic
func getParameterName(parameterInfo: CPointer<Unit>): CPointer<UInt8>

@Intrinsic
func getParameterType(parameterInfo: CPointer<Unit>): CPointer<Unit>

@Intrinsic
func getParameterAnnotations(parameterInfo: CPointer<Unit>, arrayTi: CPointer<Unit>): Any

// ConstructorInfo
@Intrinsic
func applyCJInstanceMethod(methodInfo: CPointer<Unit>, instance: Any, args: Array<Any>): Any

@Intrinsic
func applyCJStaticMethod(methodInfo: CPointer<Unit>, args: Array<Any>, thisType: CPointer<Unit>): Any

@Intrinsic
func applyCJGenericInstanceMethod(methodInfo: CPointer<Unit>, instance: Any, genericTypeArgs: Array<CPointer<Unit>>,
    args: Array<Any>): Any

@Intrinsic
func applyCJGenericStaticMethod(methodInfo: CPointer<Unit>, genericTypeArgs: Array<CPointer<Unit>>, args: Array<Any>,
    thisType: CPointer<Unit>): Any

// for dynamic load
// success return 0, fail return -1
@Intrinsic
func getRelatedPackageInfo(packageInfo: CPointer<Unit>): CPointer<Unit>

@Intrinsic
func getPackageName(packageInfo: CPointer<Unit>): CPointer<UInt8>

@Intrinsic
func getPackageNumOfTypeInfos(packageInfo: CPointer<Unit>): UInt32

@Intrinsic
func getPackageTypeInfo(packageInfo: CPointer<Unit>, index: UInt32): CPointer<Unit>

@Intrinsic
func getPackageNumOfGlobalMethodInfos(packageInfo: CPointer<Unit>): UInt32

@Intrinsic
func getPackageGlobalMethodInfo(packageInfo: CPointer<Unit>, index: UInt32): CPointer<Unit>

@Intrinsic
func getPackageNumOfGlobalFieldInfos(packageInfo: CPointer<Unit>): UInt32

@Intrinsic
func getPackageGlobalFieldInfo(packageInfo: CPointer<Unit>, index: UInt32): CPointer<Unit>

@Intrinsic
func loadPackage(path: CPointer<UInt8>): CPointer<Unit>

@Intrinsic
func getPackageByQualifiedName(qualifiedName: CPointer<UInt8>): CPointer<Unit>

@Intrinsic
func getPackageVersion(packageInfo: CPointer<Unit>): CPointer<UInt8>

@Intrinsic
func getSubPackages(packageInfo: CPointer<Unit>, arrayTi: CPointer<Unit>): Any

// TupleTypeInfo
@Intrinsic
func getNumOfFieldTypes(ti: CPointer<Unit>): UInt32 /* return tuple elements count */

@Intrinsic
func getFieldTypes(ti: CPointer<Unit>): CPointer<Unit> /* return pointer to array of TypeInfo */

@Intrinsic
func newAndInitEnumTupleObject(ti: CPointer<Unit>, args: Array<Any>): Object /* create and init object of given TypeInfo, for TupleTypeInfo and EnumTypeInfo */

@Intrinsic
func getAssociatedValues(tupleObj: Any, arrayTi: CPointer<Unit>): Any /* return array of associated values*/

// FunctionTypeInfo
@Intrinsic
func getNumOfFunctionSignatureTypes(funcTi: CPointer<Unit>): UInt32 /* return function signature types count */

@Intrinsic
func getFunctionSignatureTypes(funcTi: CPointer<Unit>): CPointer<Unit> /* return pointer to array of function signature TypeInfo */

// EnumTypeInfo and EnumConstructorInfo
@Intrinsic
func getNumOfEnumConstructorInfos(enumTi: CPointer<Unit>): UInt32 /* return number of enum constructors */

@Intrinsic
func getEnumConstructorInfo(enumTi: CPointer<Unit>, index: UInt32): CPointer<Unit> /* return pointer to enum constructor info at index */

@Intrinsic
func getEnumConstructorName(enumCtorInfo: CPointer<Unit>): CPointer<UInt8> /* return enum constructor name */

@Intrinsic
func getEnumConstructorInfoFromAny(instance: Any): CPointer<Unit> /* return enum constructor info from enum instance */
