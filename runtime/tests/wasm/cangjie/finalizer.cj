// ~init() of compiled classes on wasm32. Objects are dropped inside callees, so stale stack words cannot hold them all.
import std.runtime.*

class Counters {
    static var plain = 0
    static var badField = 0
    static var revived = 0
    static var allocated = 0
    static var throwing = 0
    static var generic = 0
    static var genericSum = 0
}

class Payload {
    let value: Int64
    init(value: Int64) { this.value = value }
}

class Plain {
    let payload: Payload
    init(value: Int64) { payload = Payload(value) }
    ~init() {
        Counters.plain++
        if (payload.value < 1000 || payload.value >= 2000) { Counters.badField++ }
    }
}

var saved: ?Link = None

class Link {
    var owner: ?Phoenix = None
}

// `this` cannot escape from ~init(), but a field that refers back to the object can.
class Phoenix {
    let payload: Payload
    let link = Link()
    init(value: Int64) { payload = Payload(value) }
    ~init() {
        Counters.revived++
        saved = link
    }
}

class Allocating {
    let id: Int64
    init(id: Int64) { this.id = id }
    ~init() {
        var text = ""
        for (i in 0..20) { text += "${id}-${i};" }
        gc(heavy: true)
        if (text.startsWith("${id}-0;") && text.endsWith("${id}-19;")) { Counters.allocated++ }
    }
}

class Throwing {
    let id: Int64
    init(id: Int64) { this.id = id }
    ~init() {
        Counters.throwing++
        if (id % 2 == 0) { throw Exception("finalizer ${id}") }
    }
}

class Generic<T> where T <: ToString {
    let value: T
    init(value: T) { this.value = value }
    ~init() {
        Counters.generic++
        Counters.genericSum += value.toString().size
    }
}

@Frozen
func dropPlain(n: Int64): Unit { for (i in 0..n) { Plain(1000 + i) } }
@Frozen
func dropPhoenix(): Unit {
    let phoenix = Phoenix(7)
    phoenix.link.owner = phoenix
}
@Frozen
func dropAllocating(n: Int64): Unit { for (i in 0..n) { Allocating(i) } }
@Frozen
func dropThrowing(n: Int64): Unit { for (i in 0..n) { Throwing(i) } }
func dropGeneric<T>(value: T, n: Int64): Unit where T <: ToString { for (_ in 0..n) { Generic<T>(value) } }

func scrub(depth: Int64): Int64 { if (depth == 0) { 0 } else { scrub(depth - 1) + depth } }

func collect(): Unit {
    scrub(200)
    for (_ in 0..3) { gc(heavy: true) }
}

var failures = 0

func check(name: String, ok: Bool, detail: String): Unit {
    println("${if (ok) { "PASS" } else { "FAIL" }} ${name} ${detail}")
    if (!ok) { failures++ }
}

main(): Int64 {
    let kept = Plain(1500)
    dropPlain(100)
    collect()
    check("basic", Counters.plain >= 95 && Counters.plain <= 100 && Counters.badField == 0, "ran=${Counters.plain}")

    for (_ in 0..5) { dropPhoenix() }
    collect()
    let first = Counters.revived
    let value = saved?.owner?.payload.value ?? -1
    saved = None
    collect()
    collect()
    check("resurrection", first >= 1 && value == 7 && Counters.revived <= 5, "first=${first} value=${value} total=${Counters.revived}")

    dropAllocating(20)
    collect()
    check("nested", Counters.allocated >= 15 && Counters.allocated <= 20, "ran=${Counters.allocated}")

    dropThrowing(20)
    collect()
    check("throwing", Counters.throwing >= 15 && Counters.throwing <= 20, "ran=${Counters.throwing}")
    let caught = try { throw Exception("mutator") } catch (e: Exception) { e.message }
    check("mutator exception", caught == "mutator", caught)

    dropGeneric<Int64>(12345, 20)
    dropGeneric<String>("abc", 20)
    collect()
    check("generic", Counters.generic >= 30 && Counters.generic <= 40 && Counters.genericSum > Counters.generic * 3,
        "ran=${Counters.generic} sum=${Counters.genericSum}")

    check("reachable object", kept.payload.value == 1500 && Counters.plain <= 100, "ran=${Counters.plain}")
    println("FINALIZER_E2E_FAILS=${failures}")
    return failures
}
