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
    public var name: String
    public init(tag: Int64, name: String) {
        super(tag)
        this.name = name
    }
    public override func greet(): String { "dog:" + name + ":" + tag.toString() }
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

main(): Int64 {
    // 1. Hello
    println("E2E_1_HELLO: OK")

    // 2. TypeInfo / Reflection (exercises CJ_MCC_GetObjClass, GetTypeForAny, GetTypeName,
    //    IsClass, IsInterface, IsStruct, IsPrimitive, IsEnum, IsTuple, IsFunction,
    //    GetSuperTypeInfo, GetTypeArgs)
    let dog: Any = Dog(42, "rex")
    let dogTi = TypeInfo.of(dog)
    let animalTi = TypeInfo.of<Animal>()
    let pointTi = TypeInfo.of<Point>()
    let intTi = TypeInfo.of<Int64>()
    let boxTi = TypeInfo.of<Box<Int64>>()
    let greeterTi = TypeInfo.of<Greeter>()
    if (!(dogTi is ClassTypeInfo)) { println("FAIL: dog not ClassTypeInfo"); return 1 }
    let dogClass = (dogTi as ClassTypeInfo).getOrThrow()
    let superTi = dogClass.superClass.getOrThrow()
    if (superTi != animalTi) { println("FAIL: superClass mismatch"); return 2 }
    if (!(pointTi is StructTypeInfo)) { println("FAIL: point not StructTypeInfo"); return 3 }
    if (!(intTi is PrimitiveTypeInfo)) { println("FAIL: int not PrimitiveTypeInfo"); return 4 }
    if (!(greeterTi is InterfaceTypeInfo)) { println("FAIL: greeter not InterfaceTypeInfo"); return 5 }
    if (!dogTi.name.contains("Dog") || !boxTi.name.contains("Box")) {
        println("FAIL: type name mismatch: " + dogTi.name + " / " + boxTi.name)
        return 6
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
        checksum += d.tag
    }
    gc(heavy: true)
    for (d in retained) {
        checksum += d.tag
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

    // 5. Exception throw/catch + stack trace
    var caught = false
    var traceLen: Int64 = 0
    try {
        let _ = throwDepth(5)
    } catch (e: CustomErr) {
        caught = (e.message == "boom-depth-0")
        traceLen = e.getStackTrace().size
    }
    if (!caught || traceLen < 5) {
        println("FAIL: eh caught=" + caught.toString() + " traceLen=" + traceLen.toString())
        return 9
    }
    println("E2E_5_EH: OK (traceFrames=" + traceLen.toString() + ")")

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
