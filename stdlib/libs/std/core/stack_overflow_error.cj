/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.core

public class StackOverflowError <: Error {
    private let NotFolded: UInt64 = 0
    private let TopFolded: UInt64 = 1
    private let BottomFolded: UInt64 = 2
    private var FoldedFlag: UInt64 = NotFolded

    private func getIsFolded() {
        let size = arraySize(pcArray)
        if (size % 3 == 1) {
            FoldedFlag = arrayGet(pcArray, size - 1)
        }
    }

    init() {
        super()
        getIsFolded()
    }
    init(message: String) {
        super(message)
        getIsFolded()
    }
    protected override func getClassName(): String {
        return "StackOverflowError"
    }

    public override func printStackTrace(): Unit {
        eprintln("An exception has occurred:")
        eprintln(toString())
        traceElementArray = getStackTrace()
        if (traceElementArray.size == 0) {
            // All frames were filtered out as invalid; there is nothing left to print.
            return
        }
        if (FoldedFlag == TopFolded) {
            eprintln("\t ... Some frames are not displayed ...")
        }
        for (i in 0..traceElementArray.size) {
            let frame = traceElementArray[i]
            let packageDelimiter = if (frame.declaringClass.isEmpty()) { "" } else { "." }
            // The first frame of a stack overflow has no reliable line number.
            if (i == 0) {
                eprintln("\t at ${frame.declaringClass}${packageDelimiter}${frame.methodName}(${frame.fileName})")
            } else {
                eprintln(
                    "\t at ${frame.declaringClass}${packageDelimiter}${frame.methodName}(${frame.fileName}:${frame.lineNumber})"
                )
            }
        }
        if (FoldedFlag == BottomFolded) {
            eprintln("\t ... Some frames are not displayed ...")
        }
    }
}
