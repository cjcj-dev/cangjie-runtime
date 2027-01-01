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
 * This is a library for BufferedInputStream class.
 */

package std.io

/**
 * A BufferedInputStream has a built-in buffer to cache the content of the InputStream.
 * BufferedInputStream is meant for cache the InputStream.
 */
public class BufferedInputStream<T> <: InputStream where T <: InputStream {
    var inputStream: T
    let inBuf: Array<Byte>
    var curPos: Int64 = 0
    var availLen: Int64 = 0

    /**
     * Constructor
     *
     * @params input - The InputStream
     */
    public init(input: T) {
        this(input, DEFAULT_BUFFER_CAPACITY)
    }

    /**
     * Constructor
     *
     * @params input - The InputStream
     * @params capacity - Capacity of the buit-in buffer
     *
     * @throws IllegalArgumentException - If `capacity` less than 0.
     */
    public init(input: T, capacity: Int64) {
        if (capacity <= 0) {
            throw IllegalArgumentException("Invalid argument 'capacity': expected a positive value, got '${capacity}'.")
        }
        inputStream = input
        inBuf = Array<Byte>(capacity, repeat: 0)
    }

    public init(input: T, buffer: Array<Byte>) {
        if (buffer.size == 0) {
            throw IllegalArgumentException("Invalid argument 'buffer': buffer size is 0.")
        }
        inputStream = input
        inBuf = buffer
    }

    /**
     * Read the current InputSteam into the buffer.
     *
     * @params buffer - Will read from InputStream to the buffer.
     *
     * @return Number of bytes read, or 0 at cached EOF even for an empty buffer.
     * @throws IllegalArgumentException if the buffer is empty and EOF has not been observed.
     */
    @OverflowWrapping
    public func read(buffer: Array<Byte>): Int64 {
        if (availLen == -1) {
            return 0
        }

        var len = buffer.size
        if (len == 0) {
            throw IllegalArgumentException("Invalid argument 'buffer': buffer size is 0.")
        }

        if (len <= availLen) {
            inBuf.copyTo(buffer, curPos, 0, len)
            curPos += len
            availLen -= len
            return len
        }
        var count = 0
        if (availLen == 0 && len >= inBuf.size) {
            // Pass aligned reads through unchanged. Only slice off a tail
            // when the normal refill must preserve the read-ahead position.
            let whole = if (len == inBuf.size) { len } else { len - len % inBuf.size }
            count = if (whole == len) {
                inputStream.read(buffer)
            } else {
                inputStream.read(buffer.slice(0, whole))
            }
            if (count == len) { return count }
            if (count <= 0) {
                availLen = -1
                return 0
            }
            len -= count
        }
        try {
            while (len > 0) {
                if (availLen == 0) {
                    // Bypass staging for whole buffers. Leave a partial tail to the
                    // usual refill so seekable inputs keep their read-ahead position.
                    if (len >= inBuf.size) {
                        let size = len - len % inBuf.size
                        let n = inputStream.read(buffer.slice(count, size))
                        if (n <= 0) {
                            availLen = -1
                            break
                        }
                        count += n
                        len -= n
                        continue
                    }
                    fillInBuf()
                    if (availLen == -1) {
                        break
                    }
                }

                let copyLen = if (availLen <= len) {
                    availLen
                } else {
                    len
                }

                inBuf.copyTo(buffer, curPos, count, copyLen)
                curPos += copyLen
                availLen -= copyLen
                count += copyLen
                len -= copyLen
            }
        } catch (e: Exception) {
            if (count > 0) {
                return count
            }
            throw e
        }

        count
    }

    @OverflowWrapping
    public func readByte(): ?Byte {
        if (availLen <= 0) {
            if (availLen == -1) {
                return None
            }
            fillInBuf()
            if (availLen == -1) {
                return None
            }
        }

        availLen--
        let readByte = inBuf[curPos]
        curPos++

        readByte
    }

    /**
     * Bind this.inputStream to the new InputStream.
     * Will not change the capacity.
     *
     * @params input - The new InputStream
     */
    public func reset(input: T): Unit {
        inputStream = input
        curPos = 0
        availLen = 0
    }

    func fillInBuf(): Unit {
        let readNum = inputStream.read(inBuf)
        if (readNum > 0) {
            curPos = 0
            availLen = readNum
        } else {
            availLen = -1
        }
    }
}

extend<T> BufferedInputStream<T> <: Resource where T <: Resource {
    /**
     * Close the current stream.
     */
    public func close(): Unit {
        inputStream.close()
    }

    /**
     * Returns whether the current flow is closed.
     *
     * @return true if the current stream has been closed, otherwise returns false.
     */
    public func isClosed(): Bool {
        inputStream.isClosed()
    }
}

extend<T> BufferedInputStream<T> <: Seekable where T <: Seekable {
    /**
     * Seek to an offset, in bytes, in a stream.
     *
     * @params sp - Start position of the offset and size of the offset.
     *
     * @return the number of bytes in the stream from the beginning of the data to the cursor position.
     */
    public func seek(sp: SeekPosition): Int64 {
        let pos = match (sp) {
            case Current(offset) => inputStream.seek(Current(offset - unreadLength()))
            case _ => inputStream.seek(sp)
        }
        curPos = 0
        availLen = 0

        pos
    }

    func unreadLength(): Int64 {
        // availLen is decremented as bytes are consumed, so it already stores the unread length.
        if (availLen > 0) {
            availLen
        } else {
            0
        }
    }

    /**
     * @return the position of the current cursor in the stream.
     */
    public prop position: Int64 {
        get() {
            inputStream.seek(Current(0)) - unreadLength()
        }
    }

    /**
     * @return the number of data bytes from the current cursor position to the end of the file.
     */
    public prop remainLength: Int64 {
        get() {
            let oldPhysicalPos = inputStream.seek(Current(0))
            let oldPos = oldPhysicalPos - unreadLength()
            let length = inputStream.seek(End(0))
            if (length != oldPhysicalPos) {
                inputStream.seek(Begin(oldPhysicalPos))
            }

            length - oldPos
        }
    }

    /**
     * @return the number of bytes from the file header to the file trailer.
     */
    public prop length: Int64 {
        get() {
            let oldPos = inputStream.seek(Current(0))
            let length = inputStream.seek(End(0))
            if (length != oldPos) {
                inputStream.seek(Begin(oldPos))
            }

            length
        }
    }
}
