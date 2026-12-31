/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */
protected package std.deriving.impl

import std.deriving.api.*
import std.ast.*
import std.collection.*

func settingsForEnum(
    inputOptions: InputOptions,
    enumDecl: EnumDecl,
    logger: Logger
): SettingsOutput {
    let allCases = enumDecl.allCases()
    let allProperties = enumDecl.allProperties()

    let includedSet = inputOptions.included |> collectHashSet

    let includedProperties = allProperties |> filter { p: PropDecl =>
        includedSet.contains(Identifier(p.identifier))
    } |> collectArray

    let attributes = includedProperties |>
        map { p: PropDecl => TargetNamedAttribute.PropertyAttribute(p) }

    let namedAttributes = if (inputOptions.ordering.isEmpty()) {
        attributes |> collectArray
    } else {
        let byName = attributes |> associateBy<TargetNamedAttribute> { attr => attr.identifier }
        applyFieldsOrder(byName, inputOptions.ordering, includedSet, inputOptions.excluded |> collectHashSet)
    }

    let settings = DerivingSettings(
        mapInterfaceSettings(enumDecl.generics(), inputOptions.origin, logger),
        [],
        allCases,
        inputOptions.ordering,
        includedProperties
    )

    let target = DerivingTarget(
        inputOptions.decl,
        namedAttributes,
        allCases,
        settings
    )

    return SettingsOutput(settings, target)
}
