// Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.reporttest

import std.collection.HashMap
import std.unittest.common.*
import std.unittest.diff.*

func checkDiff<T>(left: AssertPrintable<T>, right: T, expectDelta: Bool) {
    let text = PrettyText()
    left.pprintForAssertion(text, right, "left", "right", 1)
    if (left.hasNestedDiff || !text.toString().contains("left") || text.toString().contains("delta") != expectDelta) {
        throw Exception(text.toString())
    }
}

main(): Int64 {
    checkDiff<Float16>(1.0f16, 2.0, true)
    checkDiff<Float32>(1.0f32, 2.0, true)
    checkDiff<Float64>(1.0, 2.0, true)
    checkDiff<Float64>(Float64.NaN, 2.0, false)
    let baseline = HashMap<String, Float64>()
    baseline["missing"] = Float64.NaN
    baseline["finite"] = 1.25
    baseline["positive"] = Float64.Inf
    baseline["negative"] = -Float64.Inf
    let json = baseline.serializeInternal().toJson().toJsonString()
    if (!json.contains("\"NaN\"")) { return 1 }
    let model = DataModel.fromJson(JsonValue.fromStr(json))
    let result = HashMap<String, Float64>.deserialize(model)
    if (result.size != 4 || !result["missing"].isNaN() || result["finite"] != 1.25 ||
        result["positive"] != Float64.Inf || result["negative"] != -Float64.Inf) { return 2 }
    let tag = DataModel.fromJson(JsonValue.fromStr("\"NaN\""))
    if (String.deserialize(tag) != "NaN" || !Float16.deserialize(tag).isNaN() || !Float32.deserialize(tag).isNaN()) {
        return 3
    }
    try {
        Float64.deserialize(DataModelString("not a number"))
        return 4
    } catch (_: DataModelException) {}
    println(json)
    return 0
}
