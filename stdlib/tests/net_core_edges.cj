// Regression tests for sliced UTF-8, byte scans, decimal formatting and IP literals.
import std.net.*
import std.unicode.*

func check(ok: Bool, label: String) {
    if (!ok) { throw IllegalStateException(label) }
}

func checkUtf8() {
    let invalid: Array<Array<Byte>> = [
        [0x80], [0xff], [0xc0, 0x80], [0xc1, 0xbf], [0xc2], [0xc2, 0x20],
        [0xe0, 0x9f, 0xbf], [0xed, 0xa0, 0x80], [0xed, 0xbf, 0xbf], [0xe2, 0x82],
        [0xe2, 0x80, 0x41], [0xf0, 0x8f, 0xbf, 0xbf], [0xf0, 0x90, 0x80],
        [0xf0, 0x90, 0x80, 0x7f], [0xf4, 0x90, 0x80, 0x80], [0xf5, 0x80, 0x80, 0x80]
    ]
    for (n in 0..66) {
        let prefix = "a" * n
        let text = prefix + "\0é中😀" + prefix + "\u{10ffff}"
        let data = ("!" + text + "!").toArray()[1..text.size + 1]
        check(String.checkUtf8Encoding(data), "valid encoding")
        let result = String.fromUtf8(data)
        data[0] = b'?'
        check(result == text, "snapshot")
        for (bad in invalid) {
            let bytes = Array<Byte>(n + bad.size + 2, repeat: b'x')
            bad.copyTo(bytes, 0, n + 1, bad.size)
            let slice = bytes[1..bytes.size - 1]
            check(!String.checkUtf8Encoding(slice), "invalid encoding")
            try {
                String.fromUtf8(slice)
                throw IllegalStateException("accepted invalid UTF-8")
            } catch (_: IllegalArgumentException) {}
        }
    }
}

func checkStrings() {
    for (n in 0..130) {
        let source = ("!" + "aB,cD," * 22 + "!")[1..n + 1]
        let sb = StringBuilder(1)
        sb.append("x")
        sb.append(source)
        sb.append(source)
        check(sb.toString() == "x" + source + source, "append slice")
        let lower = ("ab,cd," * 22)[0..n]
        let upper = ("AB,CD," * 22)[0..n]
        check(source.toAsciiLower() == lower && source.toLower() == lower, "lower")
        check(source.toAsciiUpper() == upper && source.toUpper() == upper, "upper")
        let padding = "0" * n
        check((padding + "AéB").toAsciiLower() == padding + "aéb", "late lower")
        check((padding + "aéb").toAsciiUpper() == padding + "AéB", "late upper")
        check(source.replace(",", "/") == ("aB/cD/" * 22)[0..n], "replace")
        if (n > 0) {
            let parts = source.split(",")
            check(parts.size == n / 3 + 1, "split")
            for (i in 0..parts.size) {
                check(parts[i] == source[i * 3..min(i * 3 + 2, n)], "split field")
            }
        }
    }
    for (n in 1..66) {
        let commas = "," * n
        check(commas.split(",").size == n + 1, "empty fields")
        check(commas.split(",", 3).size == min(n + 1, 3), "limited split")
        check(commas.replace(",", "!") == "!" * n, "adjacent matches")
    }
    check("ßéΣ".toUpper() == "SSÉΣ" && "éΣ".toLower() == "éς", "Unicode mapping")
    check("中文aÄbc".toAsciiUpper() == "中文AÄBC", "ASCII mixed")
    check("你好 déjà vu".toLower() == "你好 déjà vu", "unchanged Unicode")
    let sb = StringBuilder(1)
    sb.append(Int64.Min)
    sb.append(UInt64.Max)
    sb.append(Int32.Min)
    sb.append(UInt32.Max)
    check(sb.toString() == "-922337203685477580818446744073709551615-21474836484294967295", "integers")
}

func checkAddresses() {
    for ((input, output) in [
        ("0.0.0.0", "0.0.0.0"), ("255.255.255.255", "255.255.255.255"), ("10.1.99.100", "10.1.99.100"),
        ("::", "::"), ("0::1", "::1"), ("1::", "1::"), ("1:0:0:2:0:0:3:4", "1::2:0:0:3:4"),
        ("1:0:2:3:4:5:6:7", "1:0:2:3:4:5:6:7"), ("fe80::ABC%42", "fe80::abc%42"),
        ("::FFFF:192.0.2.1%1", "::ffff:192.0.2.1%1"), ("::192.0.2.1", "::c000:201"),
        ("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff%4294967295", "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff%4294967295")
    ]) {
        let address = IPAddress.parse(("!" + input)[1..])
        check(address.toString() == output, input)
        check(address == IPAddress.parse(output), "round trip")
    }
    for (bad in ["", "1.2.3", "256.1.2.3", "1..2.3.4", "10.01.1.2", "1.2.3.4.", "1.2.3.四",
        ":", ":::", "1::2::3", "1:2:3:4:5:6:7:", "::g", "12345::", "::1%4294967296",
        "1:2:3:4:5:6:7:8:9", "1:2:3:4:5:6:7::8", "::ffff:192.168.00.1", "1:2:3:4:5:192.0.2.1"]) {
        check(IPAddress.tryParse(bad).isNone(), bad)
        try {
            IPAddress.parse(bad)
            throw IllegalStateException(bad)
        } catch (_: IllegalFormatException) {}
    }
}

main() {
    checkUtf8()
    checkStrings()
    checkAddresses()
    println("PASS net_core_edges")
}
