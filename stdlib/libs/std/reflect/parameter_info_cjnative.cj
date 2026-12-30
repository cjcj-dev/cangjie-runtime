/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.reflect

import std.sync.AtomicOptionReference

/**
 * Contains the reflective information about parameters.
 */
public class ParameterInfo <: Equatable<ParameterInfo> & Hashable & ToString {
    let _info: CPointer<Unit>
    private let _index = AtomicOptionReference<ReflectBox<Int64>>(None)
    private let _name = AtomicOptionReference<ReflectName>(None)
    private let _typeInfo = AtomicOptionReference<TypeInfo>(None)
    private let _annotations = AtomicOptionReference<ReflectArray<Annotation>>(None)

    init(cp: CPointer<Unit>) {
        _info = cp
    }

    /**
     * Returns the index of parameter.
     */
    public prop index: Int64 {
        get() {
            getOrPublishBox(_index) {
                Int64(getParameterIndex(_info))
            }
        }
    }

    /**
     * Returns the name of parameter.
     */
    public prop name: String {
        get() {
            getOrPublish(_name) {
                let pointer = getParameterName(_info)
                if (pointer.isNull()) {
                    throw InfoNotFoundException("Failed to get parameter name.")
                }
                ReflectName(CString(pointer).toString())
            }.value
        }
    }

    /**
     * Returns the return type of parameter.
     */
    public prop typeInfo: TypeInfo {
        get() {
            if (let Some(cached) <- _typeInfo.load()) {
                return cached
            }
            return publish(_typeInfo, TypeInfo.getOrCreate(getParameterType(_info)))
        }
    }

    /**
     * Returns the collection of annotations of parameter.
     */
    public prop annotations: Collection<Annotation> {
        get() {
            getOrPublish(_annotations) {
                let infos = match (getParameterAnnotations(_info, TypeInfo.of<Array<Object>>()._info)) {
                    case arr: Array<Annotation> => arr
                    case _ => Array<Annotation>()
                }
                ReflectArray(infos)
            }.view
        }
    }

    /**
     * Searches the parameter's annotation by incoming name.
     */
    public func findAnnotation<T>(): ?T where T <: Annotation {
        findAnnotation<T>(annotations)
    }

    public func findAllAnnotations<T>(): Array<T> where T <: Annotation {
        findAllAnnotations<T>(annotations)
    }

    public func getAllAnnotations(): Array<Annotation> {
        annotations.toArray()
    }

    public operator func ==(other: ParameterInfo): Bool {
        this._info == other._info
    }

    public operator func !=(other: ParameterInfo): Bool {
        !(this == other)
    }

    public func hashCode(): Int64 {
        this._info.toUIntNative().hashCode()
    }

    public func toString(): String {
        typeInfo.toString()
    }
}
