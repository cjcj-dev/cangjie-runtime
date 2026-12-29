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
 * This is a library for File.
 */
package std.fs

import std.io.*

// JDK io_util.c readBytes/writeBytes: the blocking read/write runs on a native
// buffer and only the bounded copy holds the array raw data. A thread blocked in
// I/O inside acquireArrayRawData would hold a ZJNICritical region, so a GC pause
// would wait on it and every later acquirer would wait on the pause.
@FastNative
foreign func memcpy(dest: CPointer<UInt8>, src: CPointer<UInt8>, count: UIntNative): CPointer<UInt8>

private unsafe func copyNativeBytes(dest: CPointer<Byte>, src: CPointer<Byte>, count: Int64): Int32 {
    if (count <= 0) {
        return 0
    }
    if (dest.isNull() || src.isNull()) {
        return 22
    }
    memcpy(dest, src, UIntNative(count))
    return 0
}

const SEEK_SET: Int32 = 0 /* Seek from beginning of file.  */
const SEEK_CUR: Int32 = 1 /* Seek from current position.  */
const SEEK_END: Int32 = 2 /* Seek from end of file.  */

const READ_ONLY: Int32 = 0
const WRITE_ONLY: Int32 = 1
const APPEND: Int32 = 2
const READ_WRITE: Int32 = 3

public enum OpenMode <: ToString & Equatable<OpenMode> {
    | Read      // O_RDONLY
    | Write     // O_WRONLY | O_CREAT | O_TRUNC
    | Append    // O_WRONLY | O_CREAT | O_APPEND
    | ReadWrite // O_RDWR | O_CREAT

    public operator func ==(other: OpenMode): Bool {
        return match ((this, other)) {
            case (Read, Read)           => true
            case (Write, Write)         => true
            case (Append, Append)       => true
            case (ReadWrite, ReadWrite) => true
            case _                      => false
        }
    }

    public operator func !=(other: OpenMode): Bool {
        return !(this == other)
    }

    public func toString(): String {
        return match (this) {
            case Read      => "Read"
            case Write     => "Write"
            case Append    => "Append"
            case ReadWrite => "ReadWrite"
        }
    }
}

// FD numbers are indexes into the FD table.
// Unix/Linux use the Int type for handle, while Windows use HANDLE type.
// HANDLE is typedef'd void *, which is really just a 32-bit index, only for more opaque.
public struct FileDescriptor {
    var _fileHandle: IntNative = InvalidHandle

    public prop fileHandle: IntNative {
        get() {
            _fileHandle
        }
    }

    @When[local_mode_api == "on"]
    public prop fileHandle: IntNative @local? {
        get() {
            _fileHandle
        }
    }
}

@When[local_mode_api == "on"]
extend FileDescriptor <: Copyable {}

public class File <: Resource & IOStream & Seekable {
    private var _fileInfo: FileInfo
    private var _openMode: OpenMode
    var _fileDescriptor: FileDescriptor
    private var _canRead: Bool = true
    private var _canWrite: Bool = true
    private var _canSeek: Bool = true

    @When[local_mode_api == "on"]
    ~init(this @local?) {
        if (isHandleValid(_fileDescriptor._fileHandle)) {
            unsafe { CJ_FS_CloseFile(_fileDescriptor._fileHandle) }
            _fileDescriptor._fileHandle = InvalidHandle
        }
    }

    @When[local_mode_api != "on"]
    ~init() {
        if (isHandleValid(_fileDescriptor._fileHandle)) {
            unsafe { CJ_FS_CloseFile(_fileDescriptor._fileHandle) }
            _fileDescriptor._fileHandle = InvalidHandle
        }
    }

    /**
     * Constructors
     *
     * @param path - The file path.
     * @param mode - The open mode.
     *
     * @throws IllegalArgumentException - If path is empty or path contains null character.
     * @throws FSException - If the file does not exist while operation is open,
     * the file already exists while operation is create,
     * the parent directory of the file does not exist,
     * or other reasons caused fail to open file.
     */
    public init(path: String, mode: OpenMode) {
        PathValidator.throwIfEmptyOrContainsNullByte("path", path, true)

        let filePath: Path = Path(path)
        // Because `filePath` may not exist before `openFile` is executed, `FileInfo` does not check whether the path exists.
        _fileDescriptor = FileDescriptor()
        _fileInfo = FileInfo(filePath, false)
        _openMode = mode
        let (ok, fsInfoErrMsg) = openFile()
        if (!ok) {
            let parent = filePath.parent
            if (!parent.isEmpty() && !exists(parent)) {
                throw FSException("Cannot open file: parent directory '${parent}' does not exist.")
            }
            if (_openMode == Read && !exists(_fileInfo.path)) {
                throw FSException("Cannot open file '${_fileInfo.path}': file does not exist or permission denied.")
            }
            var errMsg = "Failed to open file '${_fileInfo.path}'."
            if (fsInfoErrMsg != "") {
                errMsg += " ${fsInfoErrMsg}."
            }
            throw FSException(errMsg)
        }
    }

    @When[local_mode_api == "on"]
    public exclave init(this @local!, path: String @local!, mode: OpenMode @local!) {
        PathValidator.throwIfEmptyOrContainsNullByte("path", path, true)

        let filePath: Path @local! = Path(path) @local!
        _fileDescriptor = FileDescriptor()
        _fileInfo = FileInfo(filePath, false)
        _openMode = mode
        let (ok, fsInfoErrMsg) = openFile()
        if (!ok) {
            let parent = filePath.parent
            if (!parent.isEmpty() && !exists(parent)) {
                throw FSException("Cannot open file: parent directory '${parent}' does not exist.")
            }
            if (_openMode == Read && !exists(_fileInfo.path)) {
                throw FSException("Cannot open file '${_fileInfo.path}': file does not exist or permission denied.")
            }
            var errMsg = "Failed to open file '${_fileInfo.path}'."
            if (fsInfoErrMsg != "") {
                errMsg += " ${fsInfoErrMsg}."
            }
            throw FSException(errMsg)
        }
    }

    /**
     * Constructors
     *
     * @param path - The file path.
     * @param mode - The open mode.
     *
     * @throws IllegalArgumentException - If path is empty or contains null character.
     * @throws FSException - If the file does not exist while operation is open,
     * the file already exists while operation is create,
     * the parent directory of the file does not exist,
     * or other reasons caused fail to open file.
     */
    public init(path: Path, mode: OpenMode) {
        this(path.toString(), mode)
    }

    private init(path: String, mode: OpenMode, fd: FileHandle) {
        if (!isHandleValid(fd)) {
            throw FSException("Invalid file handle: ${fd}.")
        }
        let filePath: Path = Path(path)
        _fileDescriptor = FileDescriptor()
        _fileInfo = FileInfo(filePath, false)
        _openMode = mode
        fileHandle = fd
    }

    public prop info: FileInfo {
        get() {
            _fileInfo
        }
    }

    public prop fileDescriptor: FileDescriptor {
        get() {
            _fileDescriptor
        }
    }

    mut prop fileHandle: FileHandle {
        get() {
            _fileDescriptor._fileHandle
        }
        set(v) {
            _fileDescriptor._fileHandle = v
        }
    }
    @When[local_mode_api == "on"]
    mut prop fileHandle: FileHandle @local! {
        get() {
            exclave { _fileDescriptor._fileHandle }
        }
        set(v) {
            exclave { _fileDescriptor._fileHandle = v }
        }
    }

    public prop length: Int64 {
        get() {
            getsize()
        }
    }

    @When[local_mode_api == "on"]
    public prop length: Int64 @local! {
        get() {
            getsize()
        }
    }

    public func setLength(length: Int64): Unit {
        if (length < 0) {
            throw IllegalArgumentException("Invalid argument 'length': ${length}.")
        }
        checkCanTruncate()

        unsafe {
            let resultPtr = CJ_FS_Truncate(_fileDescriptor.fileHandle, length)
            if (resultPtr.isNull()) {
                throw FSException("Failed to truncate file '${_fileInfo.path}': native function returned null.")
            }
            let result = resultPtr.read()
            if (result.rtnCode == 0 && result.msg.isNull()) {
                return
            }
            LibC.free(resultPtr)

            try {
                if (result.rtnCode != 0) {
                    throw FSException("Failed to truncate file '${_fileInfo.path}': ${result.msg}.")
                }
            } finally {
                LibC.free(result.msg) // it's safe to free(NULL)
            }
        }
    }

    /**
     * Read data from file.
     *
     * @param buffer - Read data from file to the byte array.
     *
     * @return Int64 - Size of the data be read.
     *
     * @throws IllegalArgumentException - If buffer is empty.
     * @throws FSException - If the file to read is not opened,
     *      or the file does not have the read permission
     *      or failed to read file
     */
    public func read(buffer: Array<Byte>): Int64 {
        checkCanRead()
        if (buffer.size == 0) {
            throw IllegalArgumentException("Invalid argument 'buffer': buffer is empty.")
        }
        var readBytes: Int64 = directRead(buffer)
        if (readBytes == 0) {
            return 0
        } else if (readBytes < 0) {
            throw FSException("Failed to read file '${_fileInfo.path}': read ${readBytes} bytes.")
        }
        return readBytes
    }
    @When[local_mode_api == "on"]
    public exclave func read(this @local!, buffer: Array<Byte> @local!): Int64 {
        checkCanRead()
        if (buffer.size == 0) {
            throw IllegalArgumentException("Invalid argument 'buffer': buffer is empty.")
        }
        var readBytes: Int64 = directRead(buffer)
        if (readBytes == 0) {
            return 0
        } else if (readBytes < 0) {
            throw FSException("Failed to read file '${_fileInfo.path}': read ${readBytes} bytes.")
        }
        return readBytes
    }

    /**
     * @throws FSException if system failed to write the file
     * @throws FSException if file is not opened
     * @throws FSException if the file is not allowed to write
     */
    public func write(buffer: Array<Byte>): Unit {
        if (!isHandleValid(fileHandle)) {
            throw FSException("Cannot write to file '${_fileInfo.path}': file is not opened.")
        }
        if (!_canWrite) {
            throw FSException("Cannot write to file '${_fileInfo.path}': file does not have write permission.")
        }
        if (buffer.size == 0) {
            return
        }
        directWrite(buffer)
    }

    public func flush(): Unit {}
    @When[local_mode_api == "on"]
    public func flush(this @local?): Unit {}

    /**
     * @throws FSException if file can not seek
     * @throws FSException if there is error in parameter
     * @throws FSException if unknown errors occurred
     */
    public func seek(sp: SeekPosition): Int64 {
        if (!canSeek()) {
            throw FSException("Cannot seek in file '${_fileInfo.path}': file does not support seeking.")
        }
        var (whence, offset): (Int32, Int64) = match (sp) {
            case Current(cOffset) => (SEEK_CUR, cOffset)
            case Begin(bOffset) => (SEEK_SET, bOffset)
            case End(eOffset) => (SEEK_END, eOffset)
        }
        var val: Int64 = unsafe { CJ_FS_Seek(fileHandle, whence, offset) }
        if (val < 0) {
            throw FSException("Failed to seek in file '${_fileInfo.path}': error code ${0 - val}.")
        }
        return val
    }

    @When[local_mode_api == "on"]
    public func seek(this @local!, sp: SeekPosition): Int64 {
        if (!canSeek()) {
            throw FSException("Cannot seek in file '${_fileInfo.path}': file does not support seeking.")
        }
        var (whence, offset): (Int32, Int64) = match (sp) {
            case Current(cOffset) => (SEEK_CUR, cOffset)
            case Begin(bOffset) => (SEEK_SET, bOffset)
            case End(eOffset) => (SEEK_END, eOffset)
        }
        var val: Int64 = unsafe { CJ_FS_Seek(_fileDescriptor._fileHandle, whence, offset) }
        if (val < 0) {
            throw FSException("Failed to seek in file '${_fileInfo.path}': error code ${0 - val}.")
        }
        return val
    }

    @When[local_mode_api == "on"]
    private func canSeek(this @local?): Bool {
        if (isClosed()) {
            return false
        }
        return _canSeek
    }

    @When[local_mode_api != "on"]
    private func canSeek(): Bool {
        if (isClosed()) {
            return false
        }
        return _canSeek
    }

    public func canRead(): Bool {
        if (isClosed()) {
            return false
        }
        return _canRead
    }

    public func canWrite(): Bool {
        if (isClosed()) {
            return false
        }
        return _canWrite
    }

    /**
     * @throws FSException if system failed to close file
     */
    public func close(): Unit {
        if (!isHandleValid(fileHandle)) {
            return
        }
        flush()

        /* Call the close() in the C Language */
        if (unsafe { CJ_FS_CloseFile(fileHandle) } < 0) {
            throw FSException("Failed to close file '${_fileInfo.path}'.")
        }
        fileHandle = InvalidHandle
    }

    @When[local_mode_api == "on"]
    public exclave func close(this @local!): Unit {
        if (!isHandleValid(fileHandle)) {
            return
        }
        flush()

        /* Call the close() in the C Language */
        if (unsafe { CJ_FS_CloseFile(fileHandle) } < 0) {
            throw FSException("Failed to close file '${_fileInfo.path}'.")
        }
        fileHandle = InvalidHandle
    }

    public func isClosed(): Bool {
        return !isHandleValid(fileHandle)
    }
    @When[local_mode_api == "on"]
    public func isClosed(this @local?): Bool {
        return !isHandleValid(_fileDescriptor._fileHandle)
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     */
    public static func create(path: Path): File {
        return create(path.toString())
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     */
    public static func create(path: String): File {
        if (exists(path)) {
            throw FSException("Cannot create file: '${path}' already exists.")
        }
        return File(path, Write)
    }

    /**
     * @throws FSException if failed to create the temporary file or directoryPath is invalid.
     * @throws IllegalArgumentException while path contains null character or path is empty.
     */
    public static func createTemp(directoryPath: String): File {
        return createTemp(Path(directoryPath))
    }

    /**
     * @throws FSException if failed to create the temporary file or directoryPath is invalid.
     * @throws IllegalArgumentException while path contains null character or path is empty.
     */
    public static func createTemp(directoryPath: Path): File {
        var utf8View = unsafe { canonicalize(directoryPath).toString().rawData() }

        // Append r'/' + "tmpfile" + Six random characters and r'\0'
        var appendStrUtf8View = TMP_FILE
        var tempArrSize = utf8View.size + appendStrUtf8View.size
        var tempArr = Array<Byte>(tempArrSize, repeat: 0)
        utf8View.copyTo(tempArr, 0, 0, utf8View.size)
        appendStrUtf8View.copyTo(tempArr, 0, utf8View.size, appendStrUtf8View.size)
        var ret: FileHandle = InvalidHandle
        unsafe {
            var arrPtr: CPointerHandle<Byte> = acquireArrayRawData(tempArr)
            ret = CJ_FS_CreateTempFile(arrPtr.pointer)
            releaseArrayRawData(arrPtr)
            if (!isHandleValid(ret)) {
                throw FSException("Failed to create temporary file.")
            }
        }
        var tempPath = String.fromUtf8(tempArr.slice(0, tempArrSize - 1))
        return File(tempPath, ReadWrite, ret)
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     */
    @When[os == "Windows"]
    static func copy(sourcePath: String, destinationPath: String, overwrite: Bool): Unit {
        if (overwrite) {
            callNativeFunc(sourcePath, destinationPath, CJ_FS_CopyREF,
                "Failed to copy file from '${sourcePath}' to '${destinationPath}'")
            return
        }

        // Windows keeps the stream implementation of File(sourcePath, Read) /
        // File(destinationPath, Write): CopyFileW would preserve the source
        // modification time and propagate the read-only attribute, which the
        // documented copy contract excludes for the default (overwrite:false)
        // path.
        try (srcFile = File(sourcePath, Read), dstFile = File(destinationPath, Write)) {
            copy(srcFile, to: dstFile)
        }
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     */
    @When[os != "Windows"]
    static func copy(sourcePath: String, destinationPath: String, overwrite: Bool): Unit {
        if (overwrite) {
            callNativeFunc(sourcePath, destinationPath, CJ_FS_CopyREF,
                "Failed to copy file from '${sourcePath}' to '${destinationPath}'")
            return
        }

        // The stream path shares the permission semantics with CopyREF: the
        // destination is created atomically (O_EXCL: an existing destination
        // fails the copy) with the source permissions minus the set-id bits,
        // instead of DEFFILEMODE, so an owner-only source no longer yields a
        // group/other-readable copy.
        callNativeFunc(sourcePath, destinationPath, CJ_FS_CopySTREAM,
            "Failed to copy file from '${sourcePath}' to '${destinationPath}'")
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     */
    public static func readFrom(path: Path): Array<Byte> {
        File.readFrom(path.toString())
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     * @throws FSException if file read failed
     * @throws FSException if system failed to close file
     */
    public static func readFrom(path: String): Array<Byte> {
        var file = File(path, Read)
        try {
            // Bound native staging for large files. Keep the blocking read
            // outside acquireArrayRawData, as in directRead.
            let size = file.length
            if (size > READ_CHUNK && size <= (1 << 30)) {
                return file.readLargeFile(size)
            }
            return readToEndWithSize(file, size)
        } finally {
            file.close()
        }
    }

    private static const READ_CHUNK: Int64 = 128 * 1024

    private func readLargeFile(size: Int64): Array<Byte> {
        let data = Array<Byte>(size, repeat: 0)
        var pos = 0
        unsafe {
            let native = LibC.malloc<Byte>(count: READ_CHUNK)
            if (native.isNull()) {
                throw FSException("Failed to allocate a native buffer of ${READ_CHUNK} bytes for file '${_fileInfo.path}'.")
            }
            try {
                while (pos < size) {
                    let n = CJ_FS_FileRead(fileHandle, native, UIntNative(min(size - pos, READ_CHUNK)))
                    if (n < 0) {
                        throw FSException("Failed to read file '${_fileInfo.path}': read ${n} bytes.")
                    }
                    if (n == 0) { break }
                    let dest = acquireArrayRawData(data)
                    memcpy(dest.pointer + pos, native, UIntNative(n))
                    releaseArrayRawData(dest)
                    pos += n
                }
            } finally {
                LibC.free(native)
            }
        }
        return data[..pos]
    }

    @When[local_mode_api == "on"]
    public static exclave func readFrom(path: String @local!): Array<Byte> @local! {
        var file = File(path, Read) @local!
        try {
            readToEnd(file)
        } finally {
            file.close()
        }
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     * @throws FSException if system failed to close file.
     */
    public static func writeTo(path: Path, buffer: Array<Byte>): Unit {
        writeTo(path.toString(), buffer)
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     * @throws FSException if system failed to close file.
     */
    public static func writeTo(path: String, buffer: Array<Byte>): Unit {
        writeTo(path, buffer, Write)
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     * @throws FSException if system failed to close file
     */
    public static func appendTo(path: Path, buffer: Array<Byte>): Unit {
        appendTo(path.toString(), buffer)
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     * @throws FSException if system failed to close file
     */
    public static func appendTo(path: String, buffer: Array<Byte>): Unit {
        writeTo(path, buffer, OpenMode.Append)
    }

    /**
     * @throws FSException while path is empty.
     * @throws IllegalArgumentException while path contains null character.
     * @throws FSException if system failed to close file
     */
    private static func writeTo(path: String, buffer: Array<Byte>, mode: OpenMode): Unit {
        var file = File(path, mode)
        try {
            file.write(buffer)
        } finally {
            file.close()
        }
    }

    /*
     * private functions
     */

    /**
     * Open file according to options.
     *
     * @throws FSException if check parameter is invalid or failed to get offset
     * @throws FSException if failed to open file
     * @throws FSException if file does not exist when operation is open
     * @throws FSException if file already exists when operation is create
     * @throws FSException if path is invalid
     */
    @When[local_mode_api == "on"]
    private func openFile(this @local?): (Bool, String) {
        let (r, w, s, openMode): (Bool, Bool, Bool, Int32) = match (_openMode) {
            case Read            => (true, false, true, READ_ONLY)
            case Write           => (false, true, true, WRITE_ONLY)
            case OpenMode.Append => (false, true, false, APPEND)
            case ReadWrite       => (true, true, true, READ_WRITE)
        }
        _canRead = r
        _canWrite = w
        _canSeek = s
        var fsInfo = FsInfo()
        var fsInfoErrMsg = ""

        let pathStr = _fileInfo.path.toString()
        unsafe {
            let cPath = LibC.mallocCString(pathStr)
            let errCode = CJ_FS_OpenFileInto(cPath, openMode, inout fsInfo)
            LibC.free(cPath)
            _fileDescriptor._fileHandle = fsInfo.fd
            if (errCode == 0 && isHandleValid(_fileDescriptor._fileHandle)) {
                return (true, "")
            }
            if (!fsInfo.msg.isNull()) {
                try {
                    fsInfoErrMsg = fsInfo.msg.toString()
                } finally {
                    LibC.free(fsInfo.msg)
                }
            }
        }
        return (false, fsInfoErrMsg)
    }

    @When[local_mode_api != "on"]
    private func openFile(): (Bool, String) {
        let (r, w, s, openMode): (Bool, Bool, Bool, Int32) = match (_openMode) {
            case Read            => (true, false, true, READ_ONLY)
            case Write           => (false, true, true, WRITE_ONLY)
            case OpenMode.Append => (false, true, false, APPEND)
            case ReadWrite       => (true, true, true, READ_WRITE)
        }
        _canRead = r
        _canWrite = w
        _canSeek = s
        var fsInfo = FsInfo()
        var fsInfoErrMsg = ""

        let pathStr = _fileInfo.path.toString()
        unsafe {
            let cPath = LibC.mallocCString(pathStr)
            let errCode = CJ_FS_OpenFileInto(cPath, openMode, inout fsInfo)
            LibC.free(cPath)
            _fileDescriptor._fileHandle = fsInfo.fd
            if (errCode == 0 && isHandleValid(_fileDescriptor._fileHandle)) {
                return (true, "")
            }
            if (!fsInfo.msg.isNull()) {
                try {
                    fsInfoErrMsg = fsInfo.msg.toString()
                } finally {
                    LibC.free(fsInfo.msg)
                }
            }
        }
        return (false, fsInfoErrMsg)
    }

    @When[local_mode_api == "on"]
    private func getsize(this @local?): Int64 {
        if (!isHandleValid(_fileDescriptor._fileHandle)) {
            return -1
        }
        unsafe {
            return CJ_FS_GetFileSize(_fileDescriptor._fileHandle)
        }
    }

    @When[local_mode_api != "on"]
    private func getsize(): Int64 {
        if (!isHandleValid(_fileDescriptor._fileHandle)) {
            return -1
        }
        unsafe {
            return CJ_FS_GetFileSize(_fileDescriptor._fileHandle)
        }
    }

    /**
     * @throws FSException if the file to read is not opened
     * @throws FSException if the file does not have the read permission
     */
    @When[local_mode_api == "on"]
    private func checkCanRead(this @local?): Unit {
        if (!isHandleValid(_fileDescriptor._fileHandle)) {
            throw FSException("Cannot read file '${_fileInfo.path}': file is not opened.")
        }
        if (!_canRead) {
            throw FSException("Cannot read file '${_fileInfo.path}': file does not have read permission.")
        }
    }

    private func checkCanRead(): Unit {
        if (!isHandleValid(_fileDescriptor._fileHandle)) {
            throw FSException("Cannot read file '${_fileInfo.path}': file is not opened.")
        }
        if (!_canRead) {
            throw FSException("Cannot read file '${_fileInfo.path}': file does not have read permission.")
        }
    }

    /**
     * @throws FSException if the file to truncate is not opened
     * @throws FSException if the file does not have the write permission
     */
    @When[local_mode_api == "on"]
    private func checkCanTruncate(this @local?): Unit {
        if (!isHandleValid(_fileDescriptor._fileHandle)) {
            throw FSException("Cannot truncate file '${_fileInfo.path}': file is not opened.")
        }
        match (_openMode) {
            case Write | ReadWrite => ()
            case _ => throw FSException("Cannot truncate file '${_fileInfo.path}': file does not have write permission.")
        }
    }

    @When[local_mode_api != "on"]
    private func checkCanTruncate(): Unit {
        if (!isHandleValid(_fileDescriptor._fileHandle)) {
            throw FSException("Cannot truncate file '${_fileInfo.path}': file is not opened.")
        }
        match (_openMode) {
            case Write | ReadWrite => ()
            case _ => throw FSException("Cannot truncate file '${_fileInfo.path}': file does not have write permission.")
        }
    }

    /**
     * Read from the file directly and write into buffer.
     *
     * @param buffer - Read to the buffer from the file
     *
     * @return Length successfully written into the array buffer
     * @since 0.17.4
     */
    @When[local_mode_api == "on"]
    private func directReadStack512(this @local?, buffer: Array<Byte> @local?, bufSize: Int64): Int64 {
        unsafe {
            var stackBuf: VArray<Byte, $512> = VArray<Byte, $512>(repeat: 0u8)
            let readSize: Int64 = CJ_FS_FileRead(_fileDescriptor._fileHandle, inout stackBuf, UIntNative(bufSize))
            if (readSize > 0) {
                let bufPtr: CPointerHandle<Byte> @local? = acquireArrayRawData(buffer)
                let _ = memcpy(bufPtr.pointer, inout stackBuf, UIntNative(readSize))
                releaseArrayRawData(bufPtr)
            }
            return readSize
        }
    }

    @When[local_mode_api == "on"]
    private func directReadStack2048(this @local?, buffer: Array<Byte> @local?, bufSize: Int64): Int64 {
        unsafe {
            var stackBuf: VArray<Byte, $2048> = VArray<Byte, $2048>(repeat: 0u8)
            let readSize: Int64 = CJ_FS_FileRead(_fileDescriptor._fileHandle, inout stackBuf, UIntNative(bufSize))
            if (readSize > 0) {
                let bufPtr: CPointerHandle<Byte> @local? = acquireArrayRawData(buffer)
                let _ = memcpy(bufPtr.pointer, inout stackBuf, UIntNative(readSize))
                releaseArrayRawData(bufPtr)
            }
            return readSize
        }
    }

    @When[local_mode_api == "on"]
    private func directReadStack8192(this @local?, buffer: Array<Byte> @local?, bufSize: Int64): Int64 {
        unsafe {
            var stackBuf: VArray<Byte, $8192> = VArray<Byte, $8192>(repeat: 0u8)
            let readSize: Int64 = CJ_FS_FileRead(_fileDescriptor._fileHandle, inout stackBuf, UIntNative(bufSize))
            if (readSize > 0) {
                let bufPtr: CPointerHandle<Byte> @local? = acquireArrayRawData(buffer)
                let _ = memcpy(bufPtr.pointer, inout stackBuf, UIntNative(readSize))
                releaseArrayRawData(bufPtr)
            }
            return readSize
        }
    }

    @When[local_mode_api == "on"]
    private func directRead(this @local?, buffer: Array<Byte> @local?): Int64 {
        let bufSize: Int64 = buffer.size
        if (bufSize <= 512) {
            return directReadStack512(buffer, bufSize)
        }
        if (bufSize <= 2048) {
            return directReadStack2048(buffer, bufSize)
        }
        if (bufSize <= 8192) {
            return directReadStack8192(buffer, bufSize)
        }
        unsafe {
            let native: CPointer<Byte> = LibC.malloc<Byte>(count: bufSize)
            if (native.isNull()) {
                throw FSException("Failed to allocate a native buffer of ${bufSize} bytes for file '${_fileInfo.path}'.")
            }
            let readSize: Int64 = CJ_FS_FileRead(_fileDescriptor._fileHandle, native, UIntNative(bufSize))
            var rc: Int32 = 0
            if (readSize > 0) {
                let bufPtr: CPointerHandle<Byte> @local? = acquireArrayRawData(buffer)
                rc = copyNativeBytes(bufPtr.pointer, native, readSize)
                releaseArrayRawData(bufPtr)
            }
            LibC.free(native)
            if (rc != 0) {
                throw FSException("Failed to read from file '${_fileInfo.path}': copy failed with error code '${rc}'.")
            }
            return readSize
        }
    }

    private func directReadStack512(buffer: Array<Byte>, bufSize: Int64): Int64 {
        unsafe {
            var stackBuf: VArray<Byte, $512> = VArray<Byte, $512>(repeat: 0u8)
            let readSize: Int64 = CJ_FS_FileRead(fileHandle, inout stackBuf, UIntNative(bufSize))
            if (readSize > 0) {
                let bufPtr: CPointerHandle<Byte> = acquireArrayRawData(buffer)
                let _ = memcpy(bufPtr.pointer, inout stackBuf, UIntNative(readSize))
                releaseArrayRawData(bufPtr)
            }
            return readSize
        }
    }

    private func directReadStack2048(buffer: Array<Byte>, bufSize: Int64): Int64 {
        unsafe {
            var stackBuf: VArray<Byte, $2048> = VArray<Byte, $2048>(repeat: 0u8)
            let readSize: Int64 = CJ_FS_FileRead(fileHandle, inout stackBuf, UIntNative(bufSize))
            if (readSize > 0) {
                let bufPtr: CPointerHandle<Byte> = acquireArrayRawData(buffer)
                let _ = memcpy(bufPtr.pointer, inout stackBuf, UIntNative(readSize))
                releaseArrayRawData(bufPtr)
            }
            return readSize
        }
    }

    private func directReadStack8192(buffer: Array<Byte>, bufSize: Int64): Int64 {
        unsafe {
            var stackBuf: VArray<Byte, $8192> = VArray<Byte, $8192>(repeat: 0u8)
            let readSize: Int64 = CJ_FS_FileRead(fileHandle, inout stackBuf, UIntNative(bufSize))
            if (readSize > 0) {
                let bufPtr: CPointerHandle<Byte> = acquireArrayRawData(buffer)
                let _ = memcpy(bufPtr.pointer, inout stackBuf, UIntNative(readSize))
                releaseArrayRawData(bufPtr)
            }
            return readSize
        }
    }

    private func directRead(buffer: Array<Byte>): Int64 {
        let bufSize: Int64 = buffer.size
        if (bufSize <= 512) {
            return directReadStack512(buffer, bufSize)
        }
        if (bufSize <= 2048) {
            return directReadStack2048(buffer, bufSize)
        }
        if (bufSize <= 8192) {
            return directReadStack8192(buffer, bufSize)
        }
        unsafe {
            let native: CPointer<Byte> = LibC.malloc<Byte>(count: bufSize)
            if (native.isNull()) {
                throw FSException("Failed to allocate a native buffer of ${bufSize} bytes for file '${_fileInfo.path}'.")
            }
            let readSize: Int64 = CJ_FS_FileRead(fileHandle, native, UIntNative(bufSize))
            var rc: Int32 = 0
            if (readSize > 0) {
                let bufPtr: CPointerHandle<Byte> = acquireArrayRawData(buffer)
                rc = copyNativeBytes(bufPtr.pointer, native, readSize)
                releaseArrayRawData(bufPtr)
            }
            LibC.free(native)
            if (rc != 0) {
                throw FSException("Failed to read from file '${_fileInfo.path}': copy failed with error code '${rc}'.")
            }
            return readSize
        }
    }

    private func directWriteStack512(buffer: Array<Byte>, bufSize: Int64): Unit {
        unsafe {
            var stackBuf: VArray<Byte, $512> = VArray<Byte, $512>(repeat: 0u8)
            let bufPtr: CPointerHandle<Byte> = acquireArrayRawData(buffer)
            if (bufSize > 0) {
                let _ = memcpy(inout stackBuf, bufPtr.pointer, UIntNative(bufSize))
            }
            releaseArrayRawData(bufPtr)
            if (!CJ_FS_FileWrite(fileHandle, inout stackBuf, UIntNative(bufSize))) {
                throw FSException("Failed to write to file '${_fileInfo.path}'.")
            }
        }
    }

    private func directWriteStack2048(buffer: Array<Byte>, bufSize: Int64): Unit {
        unsafe {
            var stackBuf: VArray<Byte, $2048> = VArray<Byte, $2048>(repeat: 0u8)
            let bufPtr: CPointerHandle<Byte> = acquireArrayRawData(buffer)
            if (bufSize > 0) {
                let _ = memcpy(inout stackBuf, bufPtr.pointer, UIntNative(bufSize))
            }
            releaseArrayRawData(bufPtr)
            if (!CJ_FS_FileWrite(fileHandle, inout stackBuf, UIntNative(bufSize))) {
                throw FSException("Failed to write to file '${_fileInfo.path}'.")
            }
        }
    }

    private func directWriteStack8192(buffer: Array<Byte>, bufSize: Int64): Unit {
        unsafe {
            var stackBuf: VArray<Byte, $8192> = VArray<Byte, $8192>(repeat: 0u8)
            let bufPtr: CPointerHandle<Byte> = acquireArrayRawData(buffer)
            if (bufSize > 0) {
                let _ = memcpy(inout stackBuf, bufPtr.pointer, UIntNative(bufSize))
            }
            releaseArrayRawData(bufPtr)
            if (!CJ_FS_FileWrite(fileHandle, inout stackBuf, UIntNative(bufSize))) {
                throw FSException("Failed to write to file '${_fileInfo.path}'.")
            }
        }
    }

    /**
     * Write the array to the file and return the bytes successfully written into the file.
     *
     * @param buffer – The buffer will be written to the file
     *
     * @since 0.17.4
     *
     * @throws FSException if system failed to write the file
     */
    private func directWrite(buffer: Array<Byte>): Unit {
        let bufSize: Int64 = buffer.size
        if (bufSize <= 512) {
            directWriteStack512(buffer, bufSize)
            return
        }
        if (bufSize <= 2048) {
            directWriteStack2048(buffer, bufSize)
            return
        }
        if (bufSize <= 8192) {
            directWriteStack8192(buffer, bufSize)
            return
        }
        unsafe {
            let native: CPointer<Byte> = LibC.malloc<Byte>(count: bufSize)
            if (native.isNull()) {
                throw FSException("Failed to allocate a native buffer of ${bufSize} bytes for file '${_fileInfo.path}'.")
            }
            let bufPtr: CPointerHandle<Byte> = acquireArrayRawData(buffer)
            let rc = copyNativeBytes(native, bufPtr.pointer, bufSize)
            releaseArrayRawData(bufPtr)
            if (rc != 0) {
                LibC.free(native)
                throw FSException("Failed to write to file '${_fileInfo.path}': copy failed with error code '${rc}'.")
            }
            let writeSuccess: Bool = CJ_FS_FileWrite(fileHandle, native, UIntNative(bufSize))
            LibC.free(native)
            if (!writeSuccess) {
                throw FSException("Failed to write to file '${_fileInfo.path}'.")
            }
        }
    }
}
