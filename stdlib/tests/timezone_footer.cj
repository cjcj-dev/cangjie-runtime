// Exercise the public TZif loader; the historical designation deliberately
// differs from every trailer so falling back cannot accidentally pass.
import std.time.*

func zone(footer: String): TimeZone {
    let header = Array<UInt8>(44, repeat: 0)
    "TZif2".toArray().copyTo(header, 0, 0, 5)
    header[35] = 1 // one transition at Unix zero
    header[39] = 1 // one ttinfo record, offset +1800
    header[43] = 4 // "OLD" plus NUL
    let info: Array<UInt8> = [0, 0, 7, 8, 0, 0, b'O', b'L', b'D', 0]
    let v1 = header.concat(Array<UInt8>(5, repeat: 0)).concat(info)
    let v2 = header.concat(Array<UInt8>(9, repeat: 0)).concat(info)
    let bytes = v1.concat(v2).concat(("\n" + footer + "\n").toArray())
    TimeZone.loadFromTZData("Fixture", bytes)
}

func check(z: TimeZone, epoch: Int64, seconds: Int64): Unit {
    let actual = DateTime.ofEpoch(second: epoch, nanosecond: 0).inTimeZone(z).zoneOffset.toSeconds()
    if (actual != seconds) { throw Exception("epoch=${epoch}: got ${actual}, expected ${seconds}") }
}

main(): Unit {
    let fixed = zone("FIX-2")
    check(fixed, -1, 1800)
    check(fixed, 0, 7200)
    check(fixed, 1735689600, 7200)
    check(zone(""), 1735689600, 1800)
    check(zone("BAD25"), 1735689600, 1800)
    let north = zone("EST5EDT,M3.2.0,M11.1.0")
    let south = zone("AEST-10AEDT,M10.1.0,M4.1.0/3")
    let winter = spawn {
        check(north, 1735689599, -18000)
        check(north, 1735689600, -18000)
        check(south, 1735689599, 39600)
        check(south, 1735689600, 39600)
    }
    let summer = spawn {
        check(north, 1719792000, -14400)
        check(south, 1719792000, 36000)
        check(north, 1710053999, -18000)
        check(north, 1710054000, -14400)
    }
    winter.get()
    summer.get()
}
