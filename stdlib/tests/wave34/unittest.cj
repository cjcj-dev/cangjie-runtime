/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.unittest

import std.unittest.common.*

main(): Int64 {
    runCase("custom result variant and wire fields") {
        let text = PrettyText()
        text.append("custom message")
        let decoded = CheckResult.deserialize(CustomCheckResult(Assert, text).serializeInternal())
        let fields = decoded.serializeInternal().asStruct()
        decoded is CustomCheckResult && fields.tryGet("diffMessage").isNone() &&
            PrettyText.deserialize(fields.get("custom")).toString() == text.toString()
    }
    failures
}
