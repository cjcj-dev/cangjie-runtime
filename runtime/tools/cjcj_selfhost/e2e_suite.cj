import std.reflect.*
import std.runtime.*
import std.sync.*
import std.collection.*

interface Greeter {
    func greet(): String
}

open class Animal <: Greeter {
    public var tag: Int64
    public init(tag: Int64) { this.tag = tag }
    public open func greet(): String { "animal:" + tag.toString() }
}

class Dog <: Animal {
    public static var speciesCount: Int64 = 7
    public var name: String
    public init(tag: Int64, name: String) {
        super(tag)
        this.name = name
    }
    public override func greet(): String { "dog:" + name + ":" + tag.toString() }
    public func bark(volume: Int64): Int64 { tag + volume }
    public static func idOf<U>(x: U): U { x }
}

struct Point {
    public var x: Int64
    public var y: Int64
    public init(x: Int64, y: Int64) { this.x = x; this.y = y }
}

enum Color {
    | Red
    | Rgb(Int64, Int64, Int64)
}

class Box<T> {
    public var v: T
    public init(v: T) { this.v = v }
}

class CustomErr <: Exception {
    public init(msg: String) { super(msg) }
}

func throwDepth(n: Int64): Int64 {
    if (n <= 0) {
        throw CustomErr("boom-depth-0")
    }
    return throwDepth(n - 1) + 1
}

// Mutable indirect slot so `-O2` cannot inline/unroll the recursion into `main` and turn the
// throw into a local jump: every throw must cross real frames via the runtime LSDA scan.
var g_thrower: (Int64) -> Int64 = throwDepth

main(): Int64 {
    // 1. Hello
    println("E2E_1_HELLO: OK")

    // 2. TypeInfo & Full Metadata Table Reflection (exercises rt_obj + rt_loader CJ_MCC_* cutover:
    //    GetObjClass, GetTypeForAny, GetTypeName, IsClass, IsInterface, IsStruct, IsPrimitive,
    //    IsEnum, IsTuple, IsFunction, GetSuperTypeInfo, GetTypeArgs, Get{NumOf,}FunctionSignatureTypes,
    //    GetTypeInfoModifier, Get{NumOf,}InstanceFieldInfos, GetInstanceField{Name,Type,Modifier},
    //    Get{NumOf,}StaticFieldInfos, GetStaticField{Name,Type,Modifier},
    //    Get{NumOf,}InstanceMethodInfos, Get{NumOf,}StaticMethodInfos,
    //    GetMethod{Name,Modifier}, MethodEntryPointIsNull, GetNumOfActualParameters,
    //    GetParameter{Name,Index,Type}, Get{NumOf,}GenericParameters)
    let dog: Any = Dog(42, "rex")
    let dogTi = TypeInfo.of(dog)
    let animalTi = TypeInfo.of<Animal>()
    let pointTi = TypeInfo.of<Point>()
    let intTi = TypeInfo.of<Int64>()
    let boxTi = TypeInfo.of<Box<Int64>>()
    let greeterTi = TypeInfo.of<Greeter>()
    let fnSample: (Int64) -> String = { v: Int64 => v.toString() }
    let fnTi = TypeInfo.of(fnSample)
    if (!(dogTi is ClassTypeInfo)) { println("FAIL: dog not ClassTypeInfo"); return 1 }
    let dogClass = (dogTi as ClassTypeInfo).getOrThrow()
    let superTi = dogClass.superClass.getOrThrow()
    if (superTi != animalTi) { println("FAIL: superClass mismatch"); return 2 }
    if (!(pointTi is StructTypeInfo)) { println("FAIL: point not StructTypeInfo"); return 3 }
    if (!(intTi is PrimitiveTypeInfo)) { println("FAIL: int not PrimitiveTypeInfo"); return 4 }
    if (!(greeterTi is InterfaceTypeInfo)) { println("FAIL: greeter not InterfaceTypeInfo"); return 5 }
    if (!dogTi.name.contains("Dog") || !boxTi.name.contains("Box") || !(fnTi is FunctionTypeInfo)) {
        println("FAIL: type name/fn mismatch: " + dogTi.name + " / " + boxTi.name)
        return 6
    }
    let fnClass = (fnTi as FunctionTypeInfo).getOrThrow()
    if (fnClass.parameters.size != 1 || fnClass.parameters[0] != intTi) {
        println("FAIL: FunctionTypeInfo signature mismatch")
        return 11
    }
    let _ = dogClass.modifiers
    var sawNameField = false
    for (iv in dogClass.instanceVariables) {
        if (iv.name == "name") {
            sawNameField = true
        }
    }
    var sawStaticField = false
    for (sv in dogClass.staticVariables) {
        if (sv.name == "speciesCount" && sv.typeInfo == intTi) {
            sawStaticField = true
        }
    }
    var sawBarkMethod = false
    for (im in dogClass.instanceFunctions) {
        if (im.name == "bark" && im.parameters.size == 1 && im.parameters[0].typeInfo == intTi) {
            sawBarkMethod = true
        }
    }
    var sawGenericStatic = false
    for (sm in dogClass.staticFunctions) {
        if (sm.name == "idOf" && sm.genericParams.size == 1) {
            sawGenericStatic = true
        }
    }
    if (!sawNameField || !sawStaticField || !sawBarkMethod || !sawGenericStatic) {
        println("FAIL: reflect table mismatch field=${sawNameField} sfield=${sawStaticField} method=${sawBarkMethod} gstat=${sawGenericStatic}")
        return 12
    }
    println("E2E_2_REFLECT: OK (" + dogTi.name + " <: " + superTi.name + ", " + pointTi.name + ", " + intTi.name + ", " + boxTi.name + ")")

    // 3. Allocation + ZGC young & old cycles + compaction
    let gcBefore = getGCCount()
    let retained = ArrayList<Dog>()
    var checksum: Int64 = 0
    for (i in 0..20000) {
        let d = Dog(i, "d" + (i % 64).toString())
        if (i % 50 == 0) {
            retained.add(d)
        }
        checksum += d.tag + Dog.idOf<Int64>(0) + Dog.speciesCount - 7
    }
    gc(heavy: true)
    for (d in retained) {
        checksum += d.bark(0)
    }
    let gcAfter = getGCCount()
    if (gcAfter <= gcBefore || retained.size != 400) {
        println("FAIL: GC or retained mismatch")
        return 7
    }
    println("E2E_3_GC: OK (gcDelta=" + (gcAfter - gcBefore).toString() + ", retained=" + retained.size.toString() + ", sum=" + checksum.toString() + ")")

    // 4. Multi-threaded spawn + Mutex + Future
    let mtx = Mutex()
    let shared = Box<Int64>(0)
    let futures = ArrayList<Future<Int64>>()
    for (t in 0..8) {
        let tid = t
        futures.add(spawn {
            var localSum: Int64 = 0
            for (k in 0..500) {
                let d = Dog(tid * 1000 + k, "t")
                localSum += d.tag
                synchronized(mtx) {
                    shared.v += 1
                }
            }
            return localSum
        })
    }
    var totalFromFutures: Int64 = 0
    for (f in futures) {
        totalFromFutures += f.get()
    }
    if (shared.v != 4000) {
        println("FAIL: mutex shared=" + shared.v.toString())
        return 8
    }
    println("E2E_4_THREADS: OK (shared=" + shared.v.toString() + ", futuresSum=" + totalFromFutures.toString() + ")")

    // 5. Exception throw/catch + finally cleanup + MFuncDesc/StackMap stack-trace decoding
    var caught = false
    var finallyRan = false
    var traceLen: Int64 = 0
    var sawThrowDepthFrame = false
    try {
        try {
            let _ = g_thrower(5)
        } finally {
            finallyRan = true
        }
    } catch (e: CustomErr) {
        caught = (e.message == "boom-depth-0")
        let trace = e.getStackTrace()
        traceLen = trace.size
        for (elem in trace) {
            if (elem.methodName.contains("throwDepth") &&
                elem.fileName.contains("e2e_suite.cj") &&
                elem.lineNumber > 0) {
                sawThrowDepthFrame = true
            }
        }
    }
    if (!caught || !finallyRan || traceLen < 5 || !sawThrowDepthFrame) {
        println("FAIL: eh caught=" + caught.toString() + " finally=" + finallyRan.toString() +
            " traceLen=" + traceLen.toString() + " frameDecoded=" + sawThrowDepthFrame.toString())
        return 9
    }
    println("E2E_5_EH: OK (traceFrames=" + traceLen.toString() + ", decoded=throwDepth@e2e_suite.cj)")

    // 6. Enum + Tuple + Closure/Function checks
    let c: Color = Color.Rgb(10, 20, 30)
    let tup = (1, "two", 3.0)
    let fnVal: (Int64) -> Int64 = { x: Int64 => x * 2 }
    let cVal = match (c) {
        case Red => 0
        case Rgb(r, g, b) => r + g + b
    }
    if (cVal != 60 || tup[0] != 1 || fnVal(21) != 42) {
        println("FAIL: enum/tuple/fn")
        return 10
    }
    println("E2E_6_TYPES: OK")
    return 0
}
