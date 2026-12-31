// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.

package std.crypto.digest

import std.io.ByteBuffer

class CountingDigest <: Digest {
    var count: UInt8 = 0
    public prop size: Int64 { get() { 1 } }
    public prop blockSize: Int64 { get() { 2 } }
    public prop algorithm: String { get() { "counter" } }
    public func write(buffer: Array<Byte>): Unit { count += UInt8(buffer.size) }
    public func finish(to!: Array<Byte>): Unit { to[0] = count }
    public func reset(): Unit { count = 0 }
}

main() {
    let counter = CountingDigest()
    for (bytes in [Array<Byte>(), Array<Byte>(5, repeat: 2)]) {
        counter.write([1])
        let fromStream = digest(counter, ByteBuffer(bytes))
        if (fromStream[0] != UInt8(bytes.size) || counter.count != 0) {
            throw Exception("Stream digest included previous input or retained state")
        }
        counter.write([1])
        let fromArray = digest(counter, bytes)
        if (fromArray[0] != fromStream[0] || counter.count != 0) {
            throw Exception("Array and stream digests disagree")
        }
    }
}
