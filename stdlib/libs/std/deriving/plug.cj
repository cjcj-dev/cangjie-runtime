/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */
macro package std.deriving

// Keep the builtins package (and its static registrations) in the macro's dependency graph.
import std.deriving.builtins.deriveExcludeMacroName

const DeriveExcludeName = deriveExcludeMacroName
