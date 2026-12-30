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
 * This is a class for consoleReader.
 */

package std.console

import std.io.InputStream
import std.sync.*

@C
struct StructureString {
    let buffer: CPointer<UInt8> = CPointer<UInt8>()
    let length: UIntNative = 0
}

foreign func CJ_CONSOLE_Readline(): CPointer<StructureString>

@FastNative
foreign func CJ_CONSOLE_ClearstdInerr(): Unit

@FastNative
foreign func memcpy(dest: CPointer<UInt8>, src: CPointer<UInt8>, count: UIntNative): CPointer<UInt8>

private unsafe func memcpy_s(dest: CPointer<UInt8>, destMax: UIntNative, src: CPointer<UInt8>, count: UIntNative): Int32 {
    if (dest.isNull() || src.isNull()) {
        return 22
    }
    if (count > destMax) {
        return 34
    }
    if (count > 0) {
        memcpy(dest, src, count)
    }
    return 0
}

const defaultCapacity: Int64 = 32

/**
 * This class Provides the ability to read data from console
 */
@Deprecated[message: "This class migrate to the std.env."]
public class ConsoleReader <: InputStream {
    private static let MUTEX: Mutex = Mutex()
    private var buffer: Array<Byte> = Array<Byte>(defaultCapacity, repeat: 0) /* stdin read buffer */
    private var endIndex: Int64 = 0
    private var startIndex: Int64 = 0
    init() {}

    /**
     * Read one char
     * @throws IllegalMemoryException if there are some system errors.
     */
    @OverflowWrapping
    public func read(): ?Rune {
        synchronized(MUTEX) {
            while (startIndex >= endIndex) {
                if (!readFromConsole()) {
                    return Option<Rune>.None
                }
            }
            let (rune, size): (Rune, Int64) = Rune.fromUtf8(buffer[..endIndex], startIndex)
            startIndex += size
            return rune
        }
    }

    /** Read one line */
    public func readln(): ?String {
        if (let Some(ln) <- readUntil({c => c == r'\n'})) {
            return withoutLineEnding(ln)
        }
        return None
    }

    /*
     * Strips a trailing "\r\n" or "\n" without rejecting a leading continuation byte,
     * which String slicing rejects even though invalid bytes pass through unchanged.
     */
    private func withoutLineEnding(line: String): String {
        // not including CR character
        let endingSize = if (line.endsWith("\r\n")) {
            2
        } else if (line.endsWith('\n')) {
            1
        } else {
            0
        }
        if (endingSize == 0) {
            return line
        }
        if (line.size == endingSize) {
            return String.empty
        }
        // 0b10 means the first byte is not a code point boundary.
        if ((line[0] >> 6) != 0b10) {
            return line[..line.size - endingSize]
        }
        return unsafe {
            let bytes = line.rawData()
            String.fromUtf8Unchecked(bytes[..bytes.size - endingSize])
        }
    }

    /** Read all line */
    public func readToEnd(): ?String {
        return readUntil({_ => return false})
    }

    /**
     * Reads until some contents is encountered, or the end of the stream is reached.
     * ch is included in the result
     */
    public func readUntil(ch: Rune): ?String {
        return readUntil({it => it == ch})
    }

    /**
     * Reads until predicate is encountered, or the end of the stream is reached.
     * ch is included in the result
     */
    public func readUntil(predicate: (Rune) -> Bool): ?String {
        let result: StringBuilder = StringBuilder()
        synchronized(MUTEX) {
            while (true) {
                if (startIndex >= endIndex && !readFromConsole()) {
                    break
                }
                let byteOffset = findFirstOf(predicate)
                if (byteOffset >= 0) {
                    unsafe { result.appendFromUtf8Unchecked(buffer[startIndex..byteOffset]) }
                    startIndex = byteOffset
                    break
                }
                unsafe { result.appendFromUtf8Unchecked(buffer[startIndex..endIndex]) }

                startIndex = this.endIndex
            }
        }

        if (result.size == 0) {
            return Option<String>.None
        } else {
            return Some(result.toString())
        }
    }

    /*
     * write Array<Byte> from stdIn to arr and return the length
     */
    public func read(arr: Array<Byte>): Int64 {
        let requested = arr.size
        synchronized(MUTEX) {
            while (requested > endIndex - startIndex) {
                if (!readFromConsole()) {
                    return consumeAvailable(arr)
                }
            }
            buffer.copyTo(arr, startIndex, 0, requested)
            startIndex += requested
        }
        return requested
    }

    private func consumeAvailable(arr: Array<Byte>): Int64 {
        let copied = endIndex - startIndex
        buffer.copyTo(arr, startIndex, 0, copied)
        startIndex = 0
        endIndex = 0
        return copied
    }

    private func readFromConsole(): Bool {
        let line: CPointer<StructureString> = unsafe { CJ_CONSOLE_Readline() }
        if (line.isNull()) {
            unsafe { CJ_CONSOLE_ClearstdInerr() }
            return false
        }

        unsafe { appendLineAndRelease(line) }
        return true
    }

    private unsafe func appendLineAndRelease(line: CPointer<StructureString>): Unit {
        let ss = line.read()
        try {
            this.append(ss)
        } finally {
            LibC.free(ss.buffer)
            LibC.free(line)
        }
    }

    // Validate only bytes from the current input. Spare capacity can contain stale
    // continuation bytes from a previous read. Invalid bytes pass through unchanged.
    private func tryDecodeRune(byteOffset: Int64): ?(Rune, Int64) {
        let lead = buffer[byteOffset]
        if (lead < 0x80) {
            return Some((Rune(lead), 1))
        }
        if (lead < 0xc2 || lead > 0xf4) {
            return None
        }
        let length = Rune.utf8Size(buffer, byteOffset)
        if (length > endIndex - byteOffset || !String.checkUtf8Encoding(buffer[byteOffset..byteOffset + length])) {
            return None
        }
        return Some(Rune.fromUtf8(buffer, byteOffset))
    }

    /*
     * @returns utf8 position
     */
    private func findFirstOf(predicate: (Rune) -> Bool): Int64 {
        var byteOffset = startIndex
        while (byteOffset < endIndex) {
            match (tryDecodeRune(byteOffset)) {
                case Some((char, len)) =>
                    byteOffset += len
                    if (predicate(char)) {
                        return byteOffset
                    }
                case None =>
                    // an undecodable byte is one byte; the scan must never throw
                    byteOffset += 1
            }
        }
        return -1
    }

    @OverflowWrapping
    unsafe func append(str: StructureString): Unit {
        var itemLen = Int64(str.length)
        this.reserve(itemLen)
        if (itemLen >= 32) {
            let itemP: CPointerHandle<UInt8> = acquireArrayRawData(this.buffer)
            let rc = memcpy_s(itemP.pointer + this.endIndex, UIntNative(buffer.size - this.endIndex), str.buffer,
                UIntNative(itemLen))
            releaseArrayRawData(itemP)
            if (rc != 0) {
                // never reaches here
                throw IllegalMemoryException("The memcpy_s failed with error code: '${rc}'.")
            }
        } else {
            var i: Int64 = 0
            while (i < itemLen) {
                var c = str.buffer.read(i)
                this.buffer[i + this.endIndex] = c
                i++
            }
        }
        this.endIndex += itemLen
    }

    @OverflowWrapping
    private func reserve(additional: Int64): Unit {
        if (this.buffer.size - this.endIndex >= additional) {
            // if have enough space, do nothing
            return
        } else if (this.buffer.size - (this.endIndex - this.startIndex) >= additional) {
            // if move data to head can make space, move data to head
            this.buffer.copyTo(this.buffer, startIndex, 0, this.endIndex - startIndex)
            this.endIndex -= startIndex
            this.startIndex = 0
            return
        }
        // else malloc new space
        this.grow(this.buffer.size + additional)
    }

    @OverflowWrapping
    private func grow(minCapacity: Int64): Unit {
        let oldCapacity = this.buffer.size
        var newCapacity = oldCapacity + (oldCapacity >> 1)
        if (newCapacity < minCapacity) {
            newCapacity = minCapacity
        }
        var itemData = Array<UInt8>(newCapacity, repeat: 0)
        this.buffer.copyTo(itemData, this.startIndex, 0, this.endIndex - this.startIndex)
        this.buffer = itemData
        this.endIndex = this.endIndex - this.startIndex
        this.startIndex = 0
    }
}
