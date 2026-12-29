/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.net

@When[backend == "cjnative" && os != "Linux" && os != "macOS" && os != "iOS" && os != "WASI" && arch != "wasm32"]
import rt_net.*

// Opaque handle. The runtime owns the layout, reference count and storage.
type SocketBufferPtr = CPointer<Unit>

@When[backend == "cjnative" && os != "Linux" && os != "macOS" && os != "iOS" && os != "WASI" && arch != "wasm32"]
struct SocketBuffers {
    @Frozen
    static unsafe func create(handle: Int64, rBufSize: Int32, wBufSize: Int32): SocketBufferPtr {
        let addr = netSocketBufferInit(handle, rBufSize, wBufSize)
        CPointer<Unit>(CPointer<UInt8>() + Int64(addr))
    }

    @Frozen
    static unsafe func read(buffer: SocketBufferPtr, bufOff: UIntNative, readSize: Int32, timeout: Int64,
        flags: Int32): Int32 {
        netSocketBufferRead(UInt64(buffer.toUIntNative()), UInt64(bufOff), readSize, timeout, flags)
    }

    @Frozen
    static unsafe func recvFrom(buffer: SocketBufferPtr, bufOff: UIntNative, readSize: Int32, timeout: Int64,
        source: CPointer<SockAddr>, flags: Int32): Int32 {
        netSocketBufferRecvFrom(UInt64(buffer.toUIntNative()), UInt64(bufOff), readSize, timeout,
            UInt64(source.toUIntNative()), flags)
    }

    @Frozen
    static unsafe func write(buffer: SocketBufferPtr, bufOff: UIntNative, writeSize: Int32, timeout: Int64,
        flags: Int32): Int32 {
        netSocketBufferWrite(UInt64(buffer.toUIntNative()), UInt64(bufOff), writeSize, timeout, flags)
    }

    @Frozen
    static unsafe func sendTo(buffer: SocketBufferPtr, bufOff: UIntNative, writeSize: Int32, timeout: Int64,
        dest: CPointer<SockAddr>, flags: Int32): Int32 {
        netSocketBufferSendto(UInt64(buffer.toUIntNative()), UInt64(bufOff), writeSize, timeout,
            UInt64(dest.toUIntNative()), flags)
    }

    @Frozen
    static unsafe func copyOut(buffer: SocketBufferPtr, arrBuf: CPointer<Byte>, bufLen: Int64,
        copyLen: Int32): Int32 {
        netSocketBufferRCopy(UInt64(buffer.toUIntNative()), UInt64(arrBuf.toUIntNative()), bufLen, copyLen)
    }

    @Frozen
    static unsafe func copyIn(buffer: SocketBufferPtr, arrBuf: CPointer<Byte>, bufLen: Int64,
        copyLen: Int32): Int32 {
        netSocketBufferWCopy(UInt64(buffer.toUIntNative()), UInt64(arrBuf.toUIntNative()), bufLen, copyLen)
    }

    @Frozen
    static unsafe func close(buffer: SocketBufferPtr, handle: Int64): Int32 {
        netSocketBufferClose(UInt64(buffer.toUIntNative()), handle)
    }

    @Frozen
    static unsafe func setHandle(buffer: SocketBufferPtr, newHandle: Int64): Unit {
        let _ = netSocketBufferSetHandle(UInt64(buffer.toUIntNative()), newHandle)
    }
}

@When[backend != "cjnative" || os == "WASI" || arch == "wasm32"]
foreign {
    func CJ_SOCKET_BufferInit(handle: Int64, rBufSize: Int32, wBufSize: Int32): SocketBufferPtr
    func CJ_SOCKET_BufferRead(buffer: SocketBufferPtr, bufOff: UIntNative, readSize: Int32, timeout: Int64,
        flags: Int32): Int32
    func CJ_SOCKET_BufferRecvFrom(buffer: SocketBufferPtr, bufOff: UIntNative, readSize: Int32, timeout: Int64,
        source: CPointer<SockAddr>, flags: Int32): Int32
    func CJ_SOCKET_BufferWrite(buffer: SocketBufferPtr, bufOff: UIntNative, writeSize: Int32, timeout: Int64,
        flags: Int32): Int32
    func CJ_SOCKET_BufferSendto(buffer: SocketBufferPtr, bufOff: UIntNative, writeSize: Int32, timeout: Int64,
        dest: CPointer<SockAddr>, flags: Int32): Int32
    func CJ_SOCKET_BufferRCopy(buffer: SocketBufferPtr, arrBuf: CPointer<Byte>, bufLen: Int64,
        copyLen: Int32): Int32
    func CJ_SOCKET_BufferWCopy(buffer: SocketBufferPtr, arrBuf: CPointer<Byte>, bufLen: Int64,
        copyLen: Int32): Int32
    func CJ_SOCKET_BufferClose(buffer: SocketBufferPtr, handle: Int64): Int32
    func CJ_SOCKET_BufferSetHandle(buffer: SocketBufferPtr, newHandle: Int64): Unit
}

@When[backend != "cjnative" || os == "WASI" || arch == "wasm32"]
struct SocketBuffers {
    static unsafe func create(handle: Int64, rBufSize: Int32, wBufSize: Int32): SocketBufferPtr {
        CJ_SOCKET_BufferInit(handle, rBufSize, wBufSize)
    }

    static unsafe func read(buffer: SocketBufferPtr, bufOff: UIntNative, readSize: Int32, timeout: Int64,
        flags: Int32): Int32 {
        CJ_SOCKET_BufferRead(buffer, bufOff, readSize, timeout, flags)
    }

    static unsafe func recvFrom(buffer: SocketBufferPtr, bufOff: UIntNative, readSize: Int32, timeout: Int64,
        source: CPointer<SockAddr>, flags: Int32): Int32 {
        CJ_SOCKET_BufferRecvFrom(buffer, bufOff, readSize, timeout, source, flags)
    }

    static unsafe func write(buffer: SocketBufferPtr, bufOff: UIntNative, writeSize: Int32, timeout: Int64,
        flags: Int32): Int32 {
        CJ_SOCKET_BufferWrite(buffer, bufOff, writeSize, timeout, flags)
    }

    static unsafe func sendTo(buffer: SocketBufferPtr, bufOff: UIntNative, writeSize: Int32, timeout: Int64,
        dest: CPointer<SockAddr>, flags: Int32): Int32 {
        CJ_SOCKET_BufferSendto(buffer, bufOff, writeSize, timeout, dest, flags)
    }

    static unsafe func copyOut(buffer: SocketBufferPtr, arrBuf: CPointer<Byte>, bufLen: Int64,
        copyLen: Int32): Int32 {
        CJ_SOCKET_BufferRCopy(buffer, arrBuf, bufLen, copyLen)
    }

    static unsafe func copyIn(buffer: SocketBufferPtr, arrBuf: CPointer<Byte>, bufLen: Int64,
        copyLen: Int32): Int32 {
        CJ_SOCKET_BufferWCopy(buffer, arrBuf, bufLen, copyLen)
    }

    static unsafe func close(buffer: SocketBufferPtr, handle: Int64): Int32 {
        CJ_SOCKET_BufferClose(buffer, handle)
    }

    static unsafe func setHandle(buffer: SocketBufferPtr, newHandle: Int64): Unit {
        CJ_SOCKET_BufferSetHandle(buffer, newHandle)
    }
}
