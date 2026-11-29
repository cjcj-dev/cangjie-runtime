/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.reflect

import std.collection.*

/**
 * Contains reflective information about interfaces.
 */
public class InterfaceTypeInfo <: TypeInfo {
    var _sealedSubtypes: Option<Collection<TypeInfo>> = None

    init(cp: CPointer<Unit>) {
        super(cp)
    }

    public redef static func get(qualifiedName: String): InterfaceTypeInfo {
        match (TypeInfo.get(qualifiedName)) {
            case typ: InterfaceTypeInfo => return typ
            case _ => throw IllegalTypeException("Type '${qualifiedName}' is not an interface type.")
        }
    }

    public redef static func of(a: Any): InterfaceTypeInfo {
        match (TypeInfo.of(a)) {
            case typ: InterfaceTypeInfo => return typ
            case _ => throw IllegalTypeException("Parameter 'a' is not an interface type.")
        }
    }

    public redef static func of<T>(): InterfaceTypeInfo {
        match (TypeInfo.of<T>()) {
            case typ: InterfaceTypeInfo => return typ
            case _ => throw IllegalTypeException("Generic type 'T' is not an interface type.")
        }
    }

    /**
     * Returns the collection of sealed subtypes of type info.
     */
    public prop sealedSubtypes: Collection<TypeInfo> {
        get() {
            match (_sealedSubtypes) {
                case Some(res) => res
                case None =>
                    let res = if (!isSealed()) {
                        Array<TypeInfo>()
                    } else {
                        findSubtypeFromPackage<TypeInfo>(this)
                    }
                    _sealedSubtypes = res
                    res
            }
        }
    }

    public func isSealed(): Bool {
        containsModifier(modifiers, ModifierInfo.Sealed)
    }
}

func findSubtypeFromPackage<T>(curType: TypeInfo): Array<T> where T <: TypeInfo {
    let qualifiedName = curType.qualifiedName
    // since primitive type is not sealed, if qualifiedName doesn`t contain r'.',
    // it must be type in std.core
    let curPackage = match (qualifiedName.lastIndexOf(b'.')) {
        case Some(v) => qualifiedName[..v]
        case None => "std.core"
    }

    try {
        let info = PackageInfo.get(curPackage)
        let subtypes = getSubtypes<T>(curType, info.typeInfos)
        subtypes.add(all: getSubtypes<T>(curType, info.noPublicInfos))
        subtypes.toArray()
    } catch (_: InfoNotFoundException | ReflectException) {
        Array<T>()
    }
}

private func getSubtypes<T>(curType: TypeInfo, typeInfos: Collection<TypeInfo>): ArrayList<T> where T <: TypeInfo {
    let subtypes = ArrayList<T>()
    for (ti in typeInfos) {
        if (ti.name == "Nothing") {
            continue
        }

        if (ti.isSubtypeOf(curType)) {
            subtypes.add((ti as T).getOrThrow())
        }
    }
    subtypes
}
