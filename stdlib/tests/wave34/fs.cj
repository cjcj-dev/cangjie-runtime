/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2027. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.fs

foreign func close(fd: Int32): Int32

// This executable owns its standard input. Force open() to reuse descriptor zero.
main(): Int64 {
    runCase("open and close descriptor zero") {
        unsafe { close(0) }
        let file = File("descriptor-zero", OpenMode.Write)
        let valid = file.fileDescriptor.fileHandle == 0 && !file.isClosed()
        file.write("ok".toArray())
        file.close()
        valid && file.isClosed() && unsafe { close(0) == -1 }
    }
    failures
}
