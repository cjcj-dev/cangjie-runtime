/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

/**
 * @file
 *
 * This file defines some utility functions.
 */

package std.io

let BLOCK_SIZE = 4096

/**
 * SeekPosition  is the position of the cursor in the file.
 */
public enum SeekPosition {
    | Current(Int64) /* < current position. */
    | Begin(Int64) /* < begin position of the file. */
    | End(Int64) /* < end position of the file. */
}

public func readString<T>(from: T): String where T <: InputStream & Seekable {
    let remaining = from.remainLength
    if (remaining <= 0) { return String.empty }
    return try {
        String.fromUtf8(readToEndWithSize(from, remaining))
    } catch (e: IllegalArgumentException) {
        throw ContentFormatException(e.message)
    }
}

public unsafe func readStringUnchecked<T>(from: T): String where T <: InputStream & Seekable {
    let remaining = from.remainLength
    if (remaining <= 0) { return String.empty }
    String.fromUtf8Unchecked(readToEndWithSize(from, remaining))
}

/**
 * Reads all remaining bytes of `from` and returns them as an array.
 *
 * Reading stops when `read` of `from` returns 0, which means the end of the
 * stream has been reached. If `length` of `from` is not positive or exceeds
 * 1 GB, the data is accumulated through a fixed-size buffer instead of a
 * single allocation.
 *
 * Note: this function trusts the return value of `read` of `from`. If `from`
 * violates the read contract (returns a negative value, or a value greater
 * than the number of bytes actually copied), the behavior is undefined:
 * bytes may be lost silently, or an exception may be thrown. See the
 * contract of `InputStream.read`.
 */
public func readToEnd<T>(from: T): Array<Byte> where T <: InputStream & Seekable {
    readToEndWithSize(from, from.length)
}

// File.readFrom has already queried the open descriptor's size.
protected func readToEndWithSize<T>(from: T, sum: Int64): Array<Byte> where T <: InputStream & Seekable {
    const MAX_DIRECT_ALLOC_SIZE: Int64 = 1 << 30  // 1 GB
    if (sum <= 0 || sum > MAX_DIRECT_ALLOC_SIZE) {
        let tempSize: Int64 = BLOCK_SIZE
        let temp: Array<Byte> = Array<Byte>(tempSize, repeat: 0)
        let first = from.read(temp)
        if (first == 0) { return Array<Byte>() }
        let buffer = ByteBuffer(tempSize)
        buffer.writeRange(temp, 0, first)
        while (true) {
            let readLen = from.read(temp)
            if (readLen == 0) { return buffer.bytes() }
            buffer.writeRange(temp, 0, readLen)
        }
    }

    let arr = Array<Byte>(sum, repeat: 0)
    var readSize = from.read(arr)
    while (readSize > 0 && readSize < sum) {
        let len = from.read(arr[readSize..])
        if (len == 0) { break }
        readSize += len
    }
    if (readSize == sum) { arr } else { arr[..readSize] }
}

/**
 * Reads all remaining bytes of `from` and returns them as an array, in local
 * mode. Semantics are the same as `readToEnd`.
 */
@When[local_mode_api == "on"]
public exclave func readToEnd<T>(from: T @local!): Array<Byte> @local! where T <: InputStream & Seekable {
    let sum = from.length
    const MAX_DIRECT_ALLOC_SIZE: Int64 = 1 << 30  // 1 GB
    if (sum <= 0 || sum > MAX_DIRECT_ALLOC_SIZE) {
        let tempSize: Int64 = BLOCK_SIZE
        let temp: Array<Byte> @local! = Array<Byte>(tempSize, repeat: 0)
        var buffer: ByteBuffer @local! = ByteBuffer(tempSize)

        while (true) {
            let readLen = from.read(temp)
            if (readLen == 0) {
                break
            } else if (readLen == tempSize) {
                buffer.write(temp)
            } else {
                buffer.write(temp.slice(0, readLen))
            }
        }

        var res: Array<Byte> @local! = Array<Byte>(buffer.length, repeat: 0)
        buffer.read(res)
        return res
    }

    let arr: Array<Byte> @local! = Array<Byte>(sum, repeat: 0)
    let onceMax = 1 << 30
    var readSize = 0
    var emptySize = arr.size
    while (readSize < sum) {
        let oneSize = if (emptySize > onceMax) {
            onceMax
        } else {
            emptySize
        }

        let len = from.read(arr.slice(readSize, oneSize))
        if (len == 0) {
            break
        }
        readSize += len
        emptySize -= len
    }

    arr.slice(0, readSize)
}

public func copy(from: InputStream, to!: OutputStream): Int64 {
    if (let Some(src) <- (from as ByteBuffer) && let Some(dst) <- (to as ByteBuffer) && !refEq(src, dst)) {
        // Keep the original read boundaries for overlapping views, capacity
        // growth and the source position on a failing write.
        var copied = 0
        while (src._length > 0) {
            let n = if (src._length < BLOCK_SIZE) { src._length } else { BLOCK_SIZE }
            let offset = src.start
            src.start += n
            src._length -= n
            dst.writeRange(src.myData, offset, n)
            copied += n
        }
        return copied
    }
    let tempArr = Array<Byte>(BLOCK_SIZE, repeat: 0)
    var readCount = 0
    while (true) {
        let readRet = from.read(tempArr)
        if (readRet == tempArr.size) {
            to.write(tempArr)
        } else if (readRet > 0) {
            to.write(tempArr.slice(0, readRet))
        } else {
            break
        }
        readCount += readRet
    }

    readCount
}
