/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */
package std.reflect

import std.collection.ReadOnlyList
import std.collection.ArrayList
import std.sync.AtomicOptionReference

/**
 * Reflective information about function types.
 */
@When[env != "ohos"]
public class FunctionTypeInfo <: TypeInfo {
    private let _parameters = AtomicOptionReference<ArrayList<TypeInfo>>(None)
    private let _returnType = AtomicOptionReference<TypeInfo>(None)
    private let _signatureTypes = AtomicOptionReference<ArrayList<TypeInfo>>(None)

    init(cp: CPointer<Unit>) {
        super(cp)
    }

    /**
     * Returns the parameter types of this function type.
     *
     * @return parameter type list in declaration order.
     */
    public prop parameters: ReadOnlyList<TypeInfo> {
        get() {
            getOrPublish(_parameters) {
                let signatureTypes = getSignatureTypes()
                let nums = signatureTypes.size - 1 // first type is return type, rest are parameter types
                if (nums <= 0) {
                    ArrayList<TypeInfo>()
                } else {
                    ArrayList<TypeInfo>(nums) {
                        idx => signatureTypes[idx + 1]
                    }
                }
            }
        }
    }

    /**
     * Returns the return type of this function type.
     *
     * @throws InfoNotFoundException if signature metadata is missing.
     */
    public prop returnType: TypeInfo {
        get() {
            getOrPublish(_returnType) {
                let signatureTypes = getSignatureTypes()
                if (signatureTypes.size == 0) {
                    throw InfoNotFoundException("Failed to get function return type: signature types are empty for '${qualifiedName}'.")
                }
                signatureTypes[0]
            }
        }
    }

    private func getSignatureTypes(): ReadOnlyList<TypeInfo> {
        getOrPublish(_signatureTypes) {
            let total: Int64 = Int64(getNumOfFunctionSignatureTypes(_info))
            if (total <= 0) {
                ArrayList<TypeInfo>()
            } else {
                let arr = getFunctionSignatureTypes(_info)
                if (arr.isNull()) {
                    ArrayList<TypeInfo>()
                } else {
                    ArrayList<TypeInfo>(total) {
                        idx =>
                            let slot = unsafe { CPointer<Byte>(arr) + 8 * idx } // TypeInfo pointer occupies 8 bytes
                            let ti = unsafe { CPointer<CPointer<Unit>>(slot).read() }
                            TypeInfo.getOrCreate(ti)
                    }
                }
            }
        }
    }

    /**
     * Returns function type info for the runtime type of the given instance.
     *
     * @param instance function instance to inspect.
     * @return function type info for the instance type.
     * @throws IllegalTypeException if the instance is not a function type.
     */
    public static redef func of(instance: Any): FunctionTypeInfo {
        match (TypeInfo.of(instance)) {
            case ti: FunctionTypeInfo => ti
            case other => throw IllegalTypeException(
                "Expected a function type instance, but got '${other.qualifiedName}'.")
        }
    }

    /**
     * Returns function type info for the generic type T.
     *
     * @return function type info for T.
     * @throws IllegalTypeException if T is not a function type.
     */
    public static redef func of<T>(): FunctionTypeInfo {
        match (TypeInfo.of<T>()) {
            case ti: FunctionTypeInfo => ti
            case other => throw IllegalTypeException(
                "Expected function type for 'T', but got '${other.qualifiedName}'.")
        }
    }

    /**
     * Applies a function instance with the given arguments.
     *
     * @param instance function instance to invoke.
     * @param args argument values.
     * @return the return value of the function.
     * @throws IllegalTypeException if instance type or argument types mismatch.
     * @throws IllegalArgumentException if argument count mismatches.
     */
    public func apply(instance: Any, args: Array<Any>): Any {
        let instanceType: FunctionTypeInfo = FunctionTypeInfo.of(instance)
        if (instanceType != this) {
            throw IllegalTypeException("Expected function type '${this}', but got '${instanceType}'.")
        }
        checkArgsSize(parameters, args.size)
        let snapshot = snapshotArgs(args)
        checkArgsSizeAndType(parameters, snapshot)
        applyCJInstanceMethod(CPointer<Unit>(), instance, snapshot)
    }
}
