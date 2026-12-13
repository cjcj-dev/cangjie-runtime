/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

package std.regex

type RegexHandlePtr = CPointer<Unit>

type Pcre2MatchDataPtr = CPointer<Unit>

type Pcre2OvectorPtr = CPointer<UIntNative>

@C
struct CompileResult {
    CompileResult(let re: RegexHandlePtr, let errorCode: Int32, let errorOffset: UIntNative) {}
}

@C
struct NameTableInfo {
    NameTableInfo(let nameCount: UInt32, let nameEntrySize: UInt32, let nameTable: CPointer<UInt8>) {}
}

@C
struct MatchSpan {
    MatchSpan(let start: UIntNative, let end: UIntNative, let matchedPairs: UIntNative) {}
}

@C
struct MatchBatch {
    var spans = VArray<MatchSpan, $64>({_: Int64 => MatchSpan(0, 0, 0)})
}

foreign func CJ_REGEX_Compile(pattern: CPointer<UInt8>, length: UIntNative, options: UInt32, result: CPointer<CompileResult>): Unit

@FastNative
foreign func CJ_REGEX_CreateMatchData(re: RegexHandlePtr): Pcre2MatchDataPtr

foreign func CJ_REGEX_Match(re: RegexHandlePtr, subject: CPointer<UInt8>, length: UIntNative, offset: UIntNative,
    matchData: Pcre2MatchDataPtr): Int64

@FastNative
foreign func CJ_REGEX_GetOvector(matchData: Pcre2MatchDataPtr): Pcre2OvectorPtr

@FastNative
foreign func CJ_REGEX_GetOvectorCount(matchData: Pcre2MatchDataPtr): UInt32

@FastNative
foreign func CJ_REGEX_UsesLF(re: RegexHandlePtr): Bool

@FastNative
foreign func CJ_REGEX_UsesUtf(re: RegexHandlePtr): Bool

foreign func CJ_REGEX_MatchBatch(re: RegexHandlePtr, subject: CPointer<UInt8>, length: UIntNative,
    offset: CPointer<UIntNative>, matchData: Pcre2MatchDataPtr, limit: Int64, batch: CPointer<MatchBatch>): Int64

@FastNative
foreign func CJ_REGEX_GetErrorMsg(errorCode: Int32): CString

@FastNative
foreign func CJ_REGEX_GetNameTableInfo(re: RegexHandlePtr): CPointer<NameTableInfo>

@FastNative
foreign func CJ_REGEX_FreeCode(re: RegexHandlePtr): Unit

@FastNative
foreign func CJ_REGEX_FreeMatchData(md: Pcre2MatchDataPtr): Unit

foreign func CJ_REGEX_Count(re: RegexHandlePtr, subject: CPointer<UInt8>, length: UIntNative, offset: UIntNative, end: UIntNative,
    matchData: Pcre2MatchDataPtr): Int64

const PCRE2_ERROR_NOMATCH = -1
const PCRE2_ERROR_MATCHLIMIT = -47
const PCRE2_ERROR_NOMEMORY = -48
const PCRE2_ERROR_RECURSIONLIMIT = -53
