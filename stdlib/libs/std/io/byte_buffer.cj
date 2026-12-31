/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.io

/**
 * A ByteBuffer obtains a Byte Array to operate the Byte as Stream.
 * ByteBuffer is meant for writing and reading byte streams.
 */
public class ByteBuffer <: IOStream & Seekable {
    var myData: Array<Byte>
    var start: Int64
    var _length: Int64

    private static const DEFAULT_CAPACITY: Int64 = 32

    /**
     * Creates a byte stream of the default capacity.
     */
    public init() {
        this(DEFAULT_CAPACITY)
    }
    @When[local_mode_api == "on"]
    public exclave init(this @local!) {
        this(DEFAULT_CAPACITY)
    }

    /**
     * Constructors
     *
     * @params capacity - Capacity of the ByteBuffer.
     *
     * @throws IllegalArgumentException - If `capcacity` less than 0.
     */
    public init(capacity: Int64) {
        if (capacity < 0) {
            throw IllegalArgumentException("Invalid argument 'capacity': expected a non-negative value, got '${capacity}'.")
        }
        this.myData = Array<Byte>(capacity, repeat: 0)
        this.start = 0
        this._length = 0
    }
    @When[local_mode_api == "on"]
    public exclave init(this @local!, capacity: Int64) {
        if (capacity < 0) {
            throwLocalByteBufferCapacity(capacity)
        }
        this.myData = Array<Byte>(capacity, repeat: 0)
        this.start = 0
        this._length = 0
    }

    public init(source: Array<Byte>) {
        this.myData = source
        this.start = 0
        this._length = source.size
    }

    private init(bytes: Array<Byte>, start: Int64, length: Int64) {
        this.myData = bytes
        this.start = start
        this._length = length
    }

    /**
     * Returns the capacity of the ByteBuffer.
     */
    public prop capacity: Int64 {
        get() {
            return myData.size
        }
    }

    /**
     * Returns a copy of the ByteBuffer.
     */
    public func clone(): ByteBuffer {
        let itemDats = myData.clone()
        return ByteBuffer(itemDats, start, _length)
    }

    /**
     * Clears data from the ByteBuffer.
     */
    public func clear(): Unit {
        for (i in 0..(start + _length)) {
            myData[i] = 0
        }
        start = 0
        _length = 0
    }

    /**
     * Returns a reference to the original Array, any modification changes the original Array.
     */
    public func bytes(): Array<Byte> {
        if (_length <= 0) {
            return Array<Byte>()
        }
        return myData.slice(start, _length)
    }

    /**
     * Read the data to the buffer.
     *
     * @params buffer - Will read the data to the buffer.
     *
     * @returns Number of bytes read, or 0 at or past EOF even for an empty buffer.
     * @throws IllegalArgumentException if the buffer is empty and data remains.
     */
    public func read(buffer: Array<Byte>): Int64 {
        if (_length <= 0) {
            return 0
        }
        let bufSize = buffer.size
        if (bufSize == 0) {
            throw IllegalArgumentException("Invalid argument 'buffer': buffer size is 0.")
        }
        let len = if (_length > bufSize) {
            bufSize
        } else {
            _length
        }
        myData.copyTo(buffer, start, 0, len)
        start += len
        _length -= len
        return len
    }
    @When[local_mode_api == "on"]
    public exclave func read(this @local!, buffer: Array<Byte> @local!): Int64 {
        if (_length <= 0) {
            return 0
        }
        let bufSize = buffer.size
        if (bufSize == 0) {
            throwEmptyLocalByteBufferRead()
        }
        let len = if (_length > bufSize) {
            bufSize
        } else {
            _length
        }
        copyLocalByteBufferRange(myData, buffer, start, 0, len)
        start += len
        _length -= len
        return len
    }

    /**
     * Read a byte from the buffer.
     *
     * @returns The next byte, or None at or past EOF.
     */
    @Frozen
    public func readByte(): ?Byte {
        if (_length <= 0) {
            return None
        }
        let byteValue = myData[start]
        start++
        _length--
        return byteValue
    }

    /**
     * Write data from the `buffer` to the ByteBuffer.
     *
     * @params buffer - The data buffer.
     */
    public func write(buffer: Array<Byte>): Unit {
        writeRange(buffer, 0, buffer.size)
    }

    @OverflowWrapping
    func writeRange(buffer: Array<Byte>, offset: Int64, count: Int64): Unit {
        if (count == 0) { return }
        let length = if (_length >= 0) { _length } else { 0 }
        let pos = start + length
        if (count > myData.size - pos) { reserve(count) }
        buffer.copyTo(myData, offset, pos, count)
        _length = length + count
    }

    @When[local_mode_api == "on"]
    public exclave func write(this @local!, buffer: Array<Byte>): Unit {
        writeLocal(buffer)
    }
    @When[local_mode_api == "on"]
    public exclave func write(this @local!, buffer: Array<Byte> @local!): Unit {
        writeLocal(buffer)
    }

    @When[local_mode_api == "on"]
    @OverflowWrapping
    private exclave func writeLocal(this @local!, buffer: Array<Byte> @local?): Unit {
        let bufSize = buffer.size
        if (bufSize == 0) { return }
        reserve(bufSize)
        let length = if (_length >= 0) { _length } else { 0 }
        copyLocalByteBufferRange(buffer, myData, 0, start + length, bufSize)
        _length = length + bufSize
    }

    /**
     * Write a byte to the ByteBuffer.
     *
     * @params v - The byte to write.
     */
    @Frozen
    @OverflowWrapping
    public func writeByte(v: Byte): Unit {
        let length = if (_length >= 0) { _length } else { 0 }
        let pos = start + length
        if (pos >= myData.size) {
            reserve(1)
        }
        myData[pos] = v
        _length = length + 1
    }

    public func setLength(length: Int64): Unit {
        if (length < 0) {
            throw IllegalArgumentException("Invalid argument 'length': expected a non-negative value, got '${length}'.")
        }

        let size = myData.size

        if (length > size) {
            grow(length)
        } else {
            if (length == 0) {
                myData.fill(0)
            } else {
                myData[length..size].fill(0)
            }
        }
        if (start > length) {
            start = length
        }

        _length = length - start
    }

    /**
     * Increases the capacity to ensure that it can hold at least the number of elements specified by the
     * `additional` argument.
     *
     * Growth adds `additional` to the current capacity, or to the cursor after a seek past EOF.
     * @params additional - The desired additional capacity.
     *
     * @throws IllegalArgumentException - If `additional` is less than 0.
     * @throws OverflowException if the requested capacity exceeds Int64.Max.
     */
    public func reserve(additional: Int64): Unit {
        if (additional < 0) {
            throw IllegalArgumentException("Invalid argument 'additional': expected a non-negative value, got '${additional}'.")
        }

        if (_length >= 0 && myData.size - start - _length >= additional) {
            return
        }

        if (_length < 0 && myData.size - start >= additional) {
            return
        }

        let growSize = if (_length >= 0) {
            checkGrowSize(myData.size, additional)
        } else {
            checkGrowSize(this.start, additional)
        }

        grow(growSize)
    }
    @When[local_mode_api == "on"]
    public exclave func reserve(this @local!, additional: Int64): Unit {
        if (additional < 0) {
            throwNegativeLocalByteBufferReserve()
        }

        if (_length >= 0 && myData.size - start - _length >= additional) {
            return
        }

        if (_length < 0 && myData.size - start >= additional) {
            return
        }

        let growSize = if (_length >= 0) {
            checkGrowSize(myData.size, additional)
        } else {
            checkGrowSize(this.start, additional)
        }

        grow(growSize)
    }

    /**
     * Seek to an offset, in bytes, in a stream.
     * The specified location cannot be before the data header in the stream.
     * The specified location can be beyond the end of the file.
     *
     * @params sp - Start position of the offset and size of the offset.
     *
     * @return the number of bytes in the stream from the beginning of the data to the cursor position.
     *
     * @throws IOException - The specified position is before the data header in the stream.
     */
    public func seek(sp: SeekPosition): Int64 {
        let pos: Int64 = match (sp) {
            case Current(offset) => this.start + offset
            case Begin(offset) => offset
            case End(offset) => this.start + this._length + offset
        }

        if (pos < 0) {
            throw IOException("Failed to seek: position '${pos}' is before the beginning of the stream.")
        }

        this._length += this.start - pos
        this.start = pos

        this.start
    }
    @When[local_mode_api == "on"]
    public func seek(this @local!, sp: SeekPosition): Int64 {
        let pos: Int64 = match (sp) {
            case Current(offset) => this.start + offset
            case Begin(offset) => offset
            case End(offset) => this.start + this._length + offset
        }

        if (pos < 0) {
            throw IOException("Can't move the position before the beginning of the stream.")
        }

        this._length += this.start - pos
        this.start = pos

        this.start
    }

    private func grow(minCapacity: Int64): Unit {
        let newCapacity = nextByteBufferCapacity(myData.size, minCapacity)
        let itemData = Array<Byte>(newCapacity, repeat: 0)
        myData.copyTo(itemData, 0, 0, start + _length)
        myData = itemData
    }
    @When[local_mode_api == "on"]
    private exclave func grow(this @local!, minCapacity: Int64): Unit {
        let newCapacity = nextByteBufferCapacity(myData.size, minCapacity)
        let itemData = Array<Byte>(newCapacity, repeat: 0) @local!
        copyLocalByteBufferRange(myData, itemData, 0, 0, start + _length)
        myData = itemData
    }
}

// Only the optional 1.5x growth may saturate. The requested capacity is checked separately.
private func nextByteBufferCapacity(capacity: Int64, minimum: Int64): Int64 {
    let extra = capacity >> 1
    if (capacity > Int64.Max - extra) {
        return Int64.Max
    }
    let grown = capacity + extra
    return if (grown < minimum) { minimum } else { grown }
}

@OverflowWrapping
private func checkGrowSize(oldSize: Int64, additional: Int64): Int64 {
    if (oldSize > Int64.Max - additional) {
        throwByteBufferCapacityOverflow()
    }
    return oldSize + additional
}

private func throwByteBufferCapacityOverflow(): Nothing {
    throw OverflowException("Capacity overflow: the maximum value cannot exceed 'Int64 max'.")
}

@When[local_mode_api == "on"]
private func copyLocalByteBufferRange(
    source: Array<Byte> @local?, destination: Array<Byte> @local?, sourceOffset: Int64, destinationOffset: Int64,
    count: Int64
): Unit {
    // Share the local Array.copyTo specialization and its bounds errors.
    source.copyTo(destination, sourceOffset, destinationOffset, count)
}

@When[local_mode_api == "on"]
private func throwLocalByteBufferCapacity(capacity: Int64): Nothing {
    throw IllegalArgumentException("The capacity must be greater than or equal to 0: ${capacity}.")
}

@When[local_mode_api == "on"]
private func throwEmptyLocalByteBufferRead(): Nothing {
    throw IllegalArgumentException("The buffer is empty.")
}

@When[local_mode_api == "on"]
private func throwNegativeLocalByteBufferReserve(): Nothing {
    throw IllegalArgumentException("The additional must be greater than or equal to 0.")
}
