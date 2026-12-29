import std.runtime.*

private func check(ok: Bool, message: String) {
    if (!ok) { throw IllegalStateException(message) }
}

main() {
    let source = "!" + "0123456789" * 100 + "?"
    for (n in [0, 1, 2, 3, 4, 5, 8, 9, 16, 17, 32, 33, 64, 65, 999]) {
        let slice = source[1..1 + n]
        for (capacity in [1, 3, n + 3, n + 4, 2048]) {
            let sb = StringBuilder(capacity)
            sb.append("汉")
            let prefix = sb.toString()
            let before = sb.capacity
            sb.append(slice)
            let expected = "汉" + slice
            check(sb.toString() == expected && prefix == "汉", "slice or prefix")
            let grown = if (2 * before > n + 3) { 2 * before } else { n + 3 }
            check(sb.capacity == (if (before >= n + 3) { before } else { grown }), "capacity")
            let snapshot = sb.toString()
            sb.append(snapshot)
            check(snapshot == expected && sb.toString() == expected + expected, "self snapshot")
            sb.append("🙂")
            check(sb.size == 2 * expected.size + 4, "UTF-8 byte size")
        }
    }
    let selfAppend = StringBuilder(3)
    selfAppend.append("abc")
    selfAppend.append(selfAppend)
    check(selfAppend.toString() == "abcabc" && selfAppend.capacity == 6, "growing self append")

    let builder = StringBuilder(1)
    builder.append("x")
    for (_ in 0..16) {
        let snapshot = builder.toString()
        gc(heavy: true)
        builder.append(snapshot)
        check(builder.size == snapshot.size * 2 && builder.toString() == "x" * builder.size, "growth after GC")
    }
    println("PASS StringBuilder sliced strings, boundaries, snapshots and growth")
}
