// Live-heap checks for the self-hosted Wasm heap; run by run_selfhost_heap_test.sh.
import std.ref.*
import std.runtime.*

class Node {
    let id: Int64
    let payload: Array<Int64>
    var next: ?Node = None
    init(id: Int64) {
        this.id = id
        this.payload = Array<Int64>(8, {i => id * 100 + i})
    }
}

var g_finalized: Int64 = 0
var g_finalizedIds: Int64 = 0
var g_kept: ?Node = None

class Tracked {
    let id: Int64
    init(id: Int64) { this.id = id }
    ~init() {
        // Allocates while the queue drains.
        let scratch = Array<Int64>(16, repeat: id)
        g_finalized += 1
        g_finalizedIds += scratch[0]
    }
}

func check(name: String, ok: Bool): Int64 {
    println("${if (ok) { "ok  " } else { "FAIL" }} ${name}")
    if (ok) { 0 } else { 1 }
}

@Frozen
func buildList(n: Int64): Node {
    let head = Node(0)
    var tail = head
    for (i in 1..n) {
        let node = Node(i)
        tail.next = node
        tail = node
    }
    head
}

func listIntact(head: Node, n: Int64): Bool {
    var cur: ?Node = head
    var seen = 0
    while (let Some(node) <- cur) {
        if (node.id != seen || node.payload.size != 8) { return false }
        for (i in 0..8) {
            if (node.payload[i] != node.id * 100 + i) { return false }
        }
        seen++
        cur = node.next
    }
    seen == n
}

func churn(rounds: Int64): Int64 {
    var sum = 0
    for (i in 0..rounds) {
        let garbage = Array<Int64>(64, {j => i ^ j})
        sum += garbage[63] & 1
    }
    sum
}

const KIND_CLASS: UInt8 = 0x80 // CJW_KIND_CLASS

foreign func cjw_alloc(size: UInt32, align: UInt32): CPointer<UInt64>

// Fills every cell it gets, so a recycled cell is zero only if the heap cleared it.
func recycledCellsAreZero(): Bool {
    // A collection may find a cell through a stack word, so each one gets a valid header: the
    // TypeInfo of a class without reference fields. It is never freed.
    let typeInfo = unsafe { LibC.malloc<UInt8>(count: 64) }
    for (i in 0..64) { unsafe { typeInfo.write(i, 0) } }
    unsafe { typeInfo.write(4, KIND_CLASS) }
    let header = UInt64(typeInfo.toUIntNative())
    for (words in 2..=12) {
        for (_ in 0..60000) {
            let cell = unsafe { cjw_alloc(UInt32(words * 8), 8) }
            for (i in 0..words) {
                if (unsafe { cell.read(i) } != 0) { return false }
            }
            unsafe { cell.write(0, header) }
            for (i in 1..words) { unsafe { cell.write(i, UInt64.Max) } }
        }
    }
    true
}

func makeTracked(n: Int64): Unit {
    for (i in 1..=n) { let _ = blackBox(Tracked(i)) }
}

func makeDeadWeak(): WeakRef<Node> {
    WeakRef<Node>(Node(77), CleanupPolicy.EAGER)
}

// Overwrites stack words that may still name dead objects.
func clobber(depth: Int64): Int64 {
    let a = Array<Int64>(4, {i => i + depth})
    if (depth == 0) { a[0] } else { clobber(depth - 1) + a[1] }
}

func primitiveArrays(): Bool {
    let a8 = Array<UInt8>(1000, {i => UInt8(i % 251)})
    let a16 = Array<UInt16>(1000, {i => UInt16(i)})
    let a32 = Array<Int32>(1000, {i => Int32(i) - 500})
    let a64 = Array<Int64>(1000, {i => i * i})
    let big = Array<Int64>(100000, {i => i})
    let _ = churn(2000)
    gc(heavy: true)
    let _ = churn(2000)
    for (i in 0..1000) {
        if (a8[i] != UInt8(i % 251) || a16[i] != UInt16(i) || a32[i] != Int32(i) - 500 || a64[i] != i * i) {
            return false
        }
    }
    for (i in 0..100000) { if (big[i] != i) { return false } }
    true
}

func refArrays(): Bool {
    let nodes = Array<Node>(500, {i => Node(i)})
    let names = Array<String>(500, {i => "node-${i}"})
    gc(heavy: true)
    let _ = churn(5000)
    for (i in 0..500) {
        if (nodes[i].id != i || nodes[i].payload[7] != i * 100 + 7 || names[i] != "node-${i}") { return false }
    }
    true
}

main(): Int64 {
    var failed = 0
    let list = buildList(3000)
    g_kept = Node(4242)
    let live = Node(55)
    let weakLive = WeakRef<Node>(live, CleanupPolicy.EAGER)
    let weakDead = makeDeadWeak()
    makeTracked(100)
    let _ = clobber(50)

    let before = getGCCount()
    gc(heavy: true)
    let _ = churn(20000)
    gc(heavy: true)
    failed += check("collections ran", getGCCount() >= before + 2)
    failed += check("garbage was freed and its cells are cleared", getGCFreedSize() > 0 && recycledCellsAreZero())
    failed += check("linked objects survive", listIntact(list, 3000))
    failed += check("static root survives", match (g_kept) { case Some(n) => n.id == 4242 && n.payload[1] == 424201 case None => false })
    failed += check("live WeakRef keeps its referent", match (weakLive.value) { case Some(n) => n.id == 55 case None => false })
    failed += check("dead WeakRef is cleared", weakDead.value.isNone())
    // The conservative stack ranges may pin a stray object, never most of them.
    failed += check("finalizers ran once each", g_finalized >= 95 && g_finalized <= 100 && g_finalizedIds <= 5050)
    failed += check("primitive arrays survive", primitiveArrays())
    failed += check("reference arrays survive", refArrays())

    // 64 rounds * 4 MiB only fits because dead arrays are reused.
    let used = getUsedHeapSize()
    for (i in 0..64) {
        let block = Array<Int64>(524288, repeat: i)
        if (block[524287] != i) { failed += 1 }
    }
    gc(heavy: true)
    failed += check("large garbage is reused", getUsedHeapSize() < used + 64 * 1024 * 1024)
    failed += check("caught exception survives collection", try {
        let _ = churn(10)
        throw Exception("boom")
    } catch (e: Exception) {
        gc(heavy: true)
        let _ = churn(5000)
        e.message == "boom"
    })
    failed += check("list still intact", listIntact(list, 3000) && live.id == 55)
    println("selfhost heap: ${failed} failed")
    failed
}
