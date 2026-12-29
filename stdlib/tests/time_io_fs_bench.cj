// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

// Each row reports the operation, total timed nanoseconds, iteration count,
// and a checksum including the untimed 10% warmup.
// Run with paths to a 1 MiB file, an 8 MiB file, and an empty file.
import std.time.*
import std.io.*
import std.fs.*

private func measure(name: String, n: Int64, action: () -> Int64) {
    var sum = 0
    for (_ in 0..(n / 10)) { sum += action() }
    let start = MonoTime.now()
    for (_ in 0..n) { sum += action() }
    let elapsed = (MonoTime.now() - start).toNanoseconds()
    println("${name} ${elapsed} ${n} ${sum}")
}

main(args: Array<String>) {
    let dt = DateTime.ofUTC(year: 2024, month: 2, dayOfMonth: 29, hour: 18, minute: 3, second: 7,
        nanosecond: 123456789).inTimeZone(TimeZone("CST", Duration.hour * 8))
    let n = 60000
    measure("RFC1123", n, { => dt.format(DateTimeFormat.RFC1123).size })
    measure("ISO8601", n, { => dt.format(DateTimeFormat.RFC3339).size })
    measure("log", n, { => dt.format("yyyy-MM-dd HH:mm:ss.SSS").size })
    measure("seconds", n, { => dt.format("yyyy-MM-dd HH:mm:ss").size })
    measure("date", n, { => dt.format("yyyy/MM/dd").size })
    measure("custom", n, { => dt.format("dd MMMM yyyy, hh:mm:ss.S a OO").size })
    measure("toString", n, { => dt.toString().size })
    measure("parse", n, { => DateTime.parse("2024-02-29T18:03:07.123456789Z").nanosecond })
    measure("parseCustom", n, { => DateTime.parse("29 Feb 2024 18:03:07", "dd MMM yyyy HH:mm:ss").second })
    measure("now", n * 20, { => DateTime.now().nanosecond })
    measure("nowOffset", n * 15, { => DateTime.now().zoneOffset.toSeconds() })
    measure("fixedOffset", n * 25, { => dt.zoneOffset.toSeconds() })
    let line = "2024-02-29 12:34:56 [INFO] request processed in 12 milliseconds\r\n"
    let data = (line * 4096).toArray()
    let reader = StringReader(ByteBuffer(data))
    measure("readln", 300000, { =>
        if (let Some(s) <- reader.readln()) { return s.size }
        reader.seek(Begin(0))
        reader.readln().getOrThrow().size
    })
    measure("readToEnd", 250, { =>
        let r = StringReader(ByteBuffer(data))
        r.readln()
        r.readToEnd().size
    })
    let bytes = Array<Byte>(64, repeat: 65)
    let dest = Array<Byte>(64, repeat: 0)
    let buf = ByteBuffer(64)
    measure("byteBuffer", 1500000, { =>
        buf.setLength(0)
        buf.write(bytes)
        buf.read(dest)
    })
    let small = BufferedInputStream(ByteBuffer(data), bytes.size)
    measure("bufferedRead64", 1500000, { =>
        if (small.read(dest) == 0) { small.seek(Begin(0)) }
        Int64(dest[0])
    })
    let source = ByteBuffer(data)
    let input = BufferedInputStream(source)
    let chunk = Array<Byte>(4096, repeat: 0)
    measure("bufferedRead", 300000, { =>
        if (input.read(chunk) == 0) { input.seek(Begin(0)) }
        Int64(chunk[0])
    })
    let bulk = ByteBuffer(4096)
    let block = Array<Byte>(4096, repeat: 0)
    measure("byteBuffer4K", 400000, { =>
        bulk.setLength(0)
        bulk.write(chunk)
        bulk.read(block)
    })
    let sink = ByteBuffer(4096 * 256)
    let output = BufferedOutputStream(sink)
    measure("bufferedWrite", 200000, { =>
        if (sink.length >= 4096 * 256) { sink.setLength(0) }
        output.write(chunk)
        sink.length
    })
    measure("bufferedSmall", 1000000, { =>
        if (sink.length >= 4096 * 256) { sink.setLength(0) }
        output.write(bytes)
        sink.length
    })
    output.flush()
    let writer = StringWriter(sink)
    measure("writer", 500000, { =>
        if (sink.length >= 4096 * 256) { sink.setLength(0) }
        writer.writeln("hello, world")
        sink.length
    })
    measure("file", 120, { => File.readFrom(args[0]).size })
    measure("file8M", 30, { => File.readFrom(args[1]).size })
    measure("emptyFile", 6000, { => File.readFrom(args[2]).size })
    let path = Path("/var/tmp//path/./folder/../longer/file.tar.gz")
    measure("normalize", 250000, { => path.normalize().toString().size })
    measure("join", 400000, { => path.join("other/file.txt").toString().size })
    measure("properties", 400000, { =>
        path.parent.toString().size + path.fileName.size + path.extensionName.size
    })
}
