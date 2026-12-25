// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

/*
 * Classification of every TypeInfo kind std.reflect distinguishes, through the public API only.
 * Each case reports on its own line, so a wrong kind constant or offset names the case it breaks.
 */
package reflectkinds

import std.reflect.*

public interface Shape {}

public open class Base {
    public init() {}
}

public class Derived <: Base & Shape {
    public init() {}
    public func generic<T>(value: T): T {
        value
    }
}

public struct Pair {
    public let left: Int64
    public init(left: Int64) {
        this.left = left
    }
}

public enum Plain {
    Red | Green
}

public enum Payload {
    Text(String) | Empty
}

var failures = 0

func check(name: String, body: () -> Bool): Unit {
    let ok = try {
        body()
    } catch (e: Exception) {
        println("  ${name}: ${e}")
        false
    }
    println("${if (ok) { "PASS" } else { "FAIL" }} ${name}")
    if (!ok) {
        failures++
    }
}

main(): Int64 {
    check("primitive", {=> TypeInfo.of<Int64>() is PrimitiveTypeInfo && TypeInfo.of<Unit>() is PrimitiveTypeInfo})
    check("interface", {=> TypeInfo.of<Shape>() is InterfaceTypeInfo})
    check("class", {=> TypeInfo.of<Derived>() is ClassTypeInfo && TypeInfo.of<Object>() is ClassTypeInfo})
    check("struct", {=> TypeInfo.of<Pair>() is StructTypeInfo})
    check("tuple", {=> TypeInfo.of<(Int64, Bool)>() is TupleTypeInfo})
    check("function", {=> TypeInfo.of<(Int64) -> Bool>() is FunctionTypeInfo})
    check("enum", {=> TypeInfo.of<Plain>() is EnumTypeInfo && TypeInfo.of<Payload>() is EnumTypeInfo})
    check("name", {=> TypeInfo.of<Derived>().qualifiedName == "reflectkinds.Derived"})
    check(
        "super-class",
        {
            => match ((TypeInfo.of<Derived>() as ClassTypeInfo).getOrThrow().superClass) {
                case Some(parent) => parent == TypeInfo.of<Base>()
                case None => false
            }
        }
    )
    check(
        "root-has-no-super",
        {=> (TypeInfo.of<Object>() as ClassTypeInfo).getOrThrow().superClass.isNone()}
    )
    // Values of enum and function type carry a TypeInfo whose super is the declared type.
    check(
        "enum-value",
        {
            =>
            let boxed: Any = Payload.Text("x")
            let info = TypeInfo.of(boxed)
            info == TypeInfo.of<Payload>()
        }
    )
    check(
        "function-value",
        {
            =>
            let f: (Int64) -> Bool = {v => v > 0}
            let boxed: Any = f
            TypeInfo.of(boxed) is FunctionTypeInfo
        }
    )
    check(
        "generic-parameter",
        {
            =>
            var found = false
            for (function in TypeInfo.of<Derived>().instanceFunctions where function.name == "generic") {
                found = function.returnType is GenericTypeInfo
            }
            found
        }
    )
    println("reflect_type_info_kinds failures=${failures}")
    failures
}
