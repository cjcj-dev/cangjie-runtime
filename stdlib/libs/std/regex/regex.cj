/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

/**
 * @file The file declares the Regex class.
 */
package std.regex

import std.collection.*

@When[backend == "cjnative"]
@Intrinsic
func blackBox<T>(input: T): T

@FastNative
foreign func CJ_REGEX_TryCompileCached(pattern: CPointer<UInt8>, length: UIntNative, options: UInt32): RegexHandlePtr

@FastNative
foreign func CJ_REGEX_GetCaptureCount(re: RegexHandlePtr): UInt32

foreign func CJ_REGEX_MatchSpan(re: RegexHandlePtr, subject: CPointer<UInt8>, length: UIntNative, offset: UIntNative,
    anchored: Bool, outSpan: CPointer<MatchSpan>): Int64

foreign func CJ_REGEX_MatchGroups(re: RegexHandlePtr, subject: CPointer<UInt8>, length: UIntNative, offset: UIntNative,
    anchored: Bool, outOvector: CPointer<UIntNative>, outPairs: UInt32): Int64

/**
 * Iterator for lazyFindAll() of Regex
 */
class FindIterator <: Iterator<MatchData> {
    var offset: Int64 = 0

    private let regex: Regex
    private let input: String
    private let group: Bool

    init(regex: Regex, input: String, group!: Bool = false) {
        this.regex = regex
        this.input = input
        this.group = group
    }

    public func next(): Option<MatchData> {
        if (offset > input.size) {
            return None
        }
        let result = regex.findFrom(input, offset, group: group)
        if (let Some(md) <- result) {
            offset = regex.nextMatchOffset(input, md.matchPosition())
        }
        return result
    }
}

// PCRE2's default byte tables classify only ASCII letters, digits and '_' as word bytes.
// Restrict the scanner to nonempty, capture-free matches with no mode changes.
@OverflowWrapping
private func wordByte(b: Byte): Bool {
    return (b | 0x20) - b'a' <= 25 || b - b'0' <= 9 || b == b'_'
}

// Keep the scalar word and suffix scans bounded on the single-match path.
private const SHORT_SUBJECT_LIMIT = 64

struct BytePattern {
    // An empty prefix denotes a word run. Literal prefixes optionally end in a
    // repeated word byte (zero means absent) or a single non-newline byte.
    private BytePattern(let prefix: String, let repeatByte: Byte, let dot: Bool) {}

    static func parse(pattern: String, options: UInt32, re: RegexHandlePtr): ?BytePattern {
        if (options != REGEX_NORMAL || pattern.isEmpty()) {
            return None
        }
        if (pattern == #"\w+"#) {
            return BytePattern("", 0, false)
        }
        var length = pattern.size
        var repeatByte = 0u8
        let dot = pattern[length - 1] == b'.'
        if (dot) {
            if (!unsafe { CJ_REGEX_UsesLF(re) }) {
                return None
            }
            length--
        } else if (length >= 2 && pattern[length - 1] == b'*') {
            length -= 2
            repeatByte = pattern[length]
            if (!wordByte(repeatByte)) {
                return None
            }
        }
        // Bound the amount of work per candidate on near-matching prefixes.
        if (length == 0 || length > 16) {
            return None
        }
        for (i in 0..length) {
            if (!wordByte(pattern[i])) {
                return None
            }
        }
        return BytePattern(pattern[..length], repeatByte, dot)
    }

    // For a single search, use String's substring probe to skip near misses
    // without testing every byte of the prefix at every candidate.
    func first(input: String): ?Position {
        if (prefix.isEmpty()) {
            return next(input, 0)
        }
        let start = input.indexOf(prefix) ?? return None
        if (dot || repeatByte != 0) {
            return next(input, start)
        }
        return Position(start, start + prefix.size)
    }

    @OverflowWrapping
    func next(input: String, offset: Int64): ?Position {
        if (prefix.isEmpty()) {
            var start = offset
            while (start < input.size && !wordByte(input[start])) {
                start++
            }
            if (start >= input.size) {
                return None
            }
            var end = start + 1
            while (end < input.size && wordByte(input[end])) {
                end++
            }
            return Position(start, end)
        }
        var cursor = offset
        while (cursor < input.size) {
            let start = input.indexOf(prefix[0], cursor) ?? return None
            var end = start + 1
            var i = 1
            while (i < prefix.size && end < input.size && input[end] == prefix[i]) {
                i++
                end++
            }
            if (i != prefix.size || (dot && (end == input.size || input[end] == b'\n'))) {
                cursor = start + 1
                continue
            }
            if (dot) {
                end++
            } else if (repeatByte != 0) {
                while (end < input.size && input[end] == repeatByte) {
                    end++
                }
            }
            return Position(start, end)
        }
        return None
    }

    @OverflowWrapping
    func count(input: String, begin: Int64, end: Int64): Int64 {
        var cursor = begin
        var count = 0
        // PCRE2's count loop applies the inclusive limit to the search cursor.
        if (prefix.size == 1 && !dot && repeatByte != prefix[0] && end == input.size) {
            // A different repeated byte cannot swallow the start of another match.
            if (begin == 0 && input.size >= 1024) {
                return input.count(prefix)
            }
            while (let Some(start) <- input.indexOf(prefix[0], cursor)) {
                count++
                cursor = start + 1
            }
            return count
        }
        while (cursor <= end) {
            let pos = next(input, cursor) ?? break
            if (pos.end > end) {
                break
            }
            count++
            cursor = pos.end
        }
        return count
    }

    func findAll(input: String, owner: ?Regex): Array<MatchData> {
        // Keep sparse results on the stack so the common case scans the subject once.
        var spans = VArray<Position, $8>({_: Int64 => Position.empty})
        var used = 0
        var cursor = 0
        while (used < spans.size) {
            let pos = next(input, cursor) ?? break
            spans[used] = pos
            used++
            cursor = pos.end
        }
        if (used == 0) {
            return Array<MatchData>()
        }
        let size = if (used < spans.size) { used } else { used + count(input, cursor, input.size) }
        let result = Array<MatchData>(size, repeat: MatchData(input, spans[0], 1, regex: owner))
        for (i in 1..used) {
            result[i] = MatchData(input, spans[i], 1, regex: owner)
        }
        for (i in used..size) {
            let pos = next(input, cursor).getOrThrow()
            cursor = pos.end
            result[i] = MatchData(input, pos, 1, regex: owner)
        }
        return result
    }
}

/**
 * Regular Expression.
 * Description: Used to retrieve and replace text that conforms to a certain pattern.
 */
public class Regex {
    // A reference to the native compiled pattern and its lazy JIT state.
    let re: RegexHandlePtr
    // Includes the whole match. PCRE2's return code omits trailing unmatched groups.
    private let pairCount: Int64
    let bytePattern: ?BytePattern

    var pattern: String
    var flags: Array<RegexFlag>

    private var namedGroups: Option<HashMap<String, Int64>> = None

    public init(pattern: String, flags: Array<RegexFlag>) {
        this.pattern = pattern
        this.flags = flags

        let options: UInt32 = RegexFlag.getValue(flags)

        unsafe {
            let patternLen = UIntNative(pattern.size)
            let bytes = acquireArrayRawData(pattern.rawData())
            var compiled = CJ_REGEX_TryCompileCached(bytes.pointer, patternLen, options)
            var errorCode: Int32 = 0
            var errorOffset: UIntNative = 0
            if (compiled.isNull()) {
                var result = CompileResult(CPointer<Unit>(), 0, 0)
                CJ_REGEX_Compile(bytes.pointer, patternLen, options, inout result)
                compiled = result.re
                errorCode = result.errorCode
                errorOffset = result.errorOffset
            }
            releaseArrayRawData(bytes)
            if (compiled.isNull()) {
                let errorMsgCString = CJ_REGEX_GetErrorMsg(errorCode)
                if (errorMsgCString.isNull()) {
                    throw RegexException("Failed to compile pattern '${pattern}' at offset ${errorOffset}.")
                }
                try {
                    let errorMsg = errorMsgCString.toString()
                    throw RegexException(
                        "Failed to compile pattern '${pattern}' at offset ${errorOffset}: ${errorMsg}.")
                } finally {
                    LibC.free(errorMsgCString)
                }
            }
            this.re = compiled
            this.pairCount = Int64(CJ_REGEX_GetCaptureCount(compiled)) + 1
            this.bytePattern = BytePattern.parse(pattern, options, compiled)
        }
    }

    @Deprecated[message: "Use member funtion `public Regex(let pattern: String, flags: Array<RegexFlag>)` instead."]
    public init(pattern: String, option: RegexOption) {
        this(pattern, option.toFlags())
    }

    ~init() {
        unsafe {
            CJ_REGEX_FreeCode(this.re)
        }
    }

    @Deprecated[message: "`Matcher` has been marked as deprecated."]
    public func matcher(input: String): Matcher {
        return Matcher(this, input)
    }

    private func throwIfMatchError(result: Int64): Unit {
        if (result == PCRE2_ERROR_NOMEMORY) {
            throw RegexException("Failed to create match context for pattern '${pattern}'.")
        }
        if (result == PCRE2_ERROR_MATCHLIMIT) {
            throw RegexException("Match limit exceeded for pattern '${pattern}'.")
        }
        if (result == PCRE2_ERROR_RECURSIONLIMIT) {
            throw RegexException("Recursion limit exceeded for pattern '${pattern}'.")
        }
    }

    /**
     * Attempts to check whether input matches the pattern.
     * @param input The character sequence to be matched.
     * @return Bool indicates the check result
     */
    public func matches(input: String): Bool {
        if (input.size <= SHORT_SUBJECT_LIMIT && let Some(scanner) <- bytePattern) {
            return scanner.first(input).isSome()
        }
        let length = UIntNative(input.size)
        let rc = unsafe {
            let subject = acquireArrayRawData(input.rawData())
            let r = CJ_REGEX_MatchSpan(this.re, subject.pointer, length, 0, false, CPointer<MatchSpan>())
            releaseArrayRawData(subject)
            let _ = blackBox(this)
            r
        }
        throwIfMatchError(rc)
        return rc >= 0
    }

    /**
     * lazy getter of namedGroups, which only depending on the compiled pattern.
     * So this method can be invoked as soon as `Regex` is initialized.
     * return Map<String, Int64> indicates the mapping from group name to group index
     */
    public func getNamedGroups(): Map<String, Int64> {
        if (let Some(map) <- namedGroups) {
            return map
        }
        try {
            unsafe {
                let nameTableInfoCPointer: CPointer<NameTableInfo> = CJ_REGEX_GetNameTableInfo(this.re)
                if (nameTableInfoCPointer.isNull()) {
                    throw RegexException("Failed to get name table info for pattern '${pattern}'.")
                }
                let nameTableInfo = nameTableInfoCPointer.read()
                LibC.free(nameTableInfoCPointer)
                let nameCount = Int64(nameTableInfo.nameCount)
                let nameEntrySize = Int64(nameTableInfo.nameEntrySize)
                // nameTable cannot be `free()` because it's not created by `malloc()`
                let nameTable = nameTableInfo.nameTable
                let map = HashMap<String, Int64>(nameCount)
                if (nameTable.isNull()) {
                    return map
                }
                var entryIndex = 0
                for (_ in 0..nameCount) {
                    let high = Int64(nameTable.read(entryIndex + 0))
                    let low = Int64(nameTable.read(entryIndex + 1))
                    let index = (high << 8) | low
                    let nameRawData = Array<UInt8>(nameEntrySize - 2, repeat: 0)
                    for (i in 2..nameEntrySize) {
                        nameRawData[i - 2] = nameTable.read(entryIndex + i)
                    }
                    let name = String.fromUtf8Unchecked(nameRawData).trimEnd(r'\0')
                    map[name] = index
                    entryIndex += nameEntrySize
                }
                namedGroups = map
                return map
            }
        } finally {
            // The name table is stored inside the compiled pattern.
            let _ = blackBox(this)
        }
    }

    /**
     * find the group index by group name
     */
    func nameToIndex(name: String): Int64 {
        let map = getNamedGroups()
        return map.get(name) ?? throw IllegalArgumentException("Capture group '${name}' not found.")
    }

    /**
     * Attempts to find the first match of the input sequence from the beginning.
     * @param input The the input sequence.
     * @param group Whether enable capture group or not. Disabled by default.
     * @return Option<MatchData> indicates the match.
     */
    public func find(input: String, group!: Bool = false): Option<MatchData> {
        if (input.size <= SHORT_SUBJECT_LIMIT && let Some(scanner) <- bytePattern) {
            let pos = scanner.first(input) ?? return None
            return MatchData(input, pos, 1, regex: if (group) { Some(this) } else { None })
        }
        return findAt(input, 0, group, false)
    }

    func findFrom(input: String, offset: Int64, group!: Bool): Option<MatchData> {
        return findAt(input, offset, group, false)
    }

    func findFromAnchored(input: String, offset: Int64, group!: Bool): Option<MatchData> {
        return findAt(input, offset, group, true)
    }

    func findAt(input: String, offset: Int64, group: Bool, anchored: Bool): Option<MatchData> {
        let length = UIntNative(input.size)
        let start = UIntNative(offset)
        if (!group) {
            var span = MatchSpan(0, 0, 0)
            let rc = unsafe {
                let subject = acquireArrayRawData(input.rawData())
                let r = CJ_REGEX_MatchSpan(this.re, subject.pointer, length, start, anchored, inout span)
                releaseArrayRawData(subject)
                let _ = blackBox(this)
                r
            }
            throwIfMatchError(rc)
            if (rc < 0) {
                return None
            }
            return MatchData(input, Position(span.start, span.end), pairCount, regex: None)
        }
        return findGroups(input, length, start, anchored)
    }

    private func findGroups(input: String, length: UIntNative, start: UIntNative, anchored: Bool): Option<MatchData> {
        var ovec = VArray<UIntNative, $128>({_: Int64 => 0})
        let rc = unsafe {
            let subject = acquireArrayRawData(input.rawData())
            let r = CJ_REGEX_MatchGroups(this.re, subject.pointer, length, start, anchored, inout ovec, 64u32)
            releaseArrayRawData(subject)
            let _ = blackBox(this)
            r
        }
        throwIfMatchError(rc)
        if (rc < 0) {
            return None
        }
        if (pairCount == 1) {
            return MatchData(input, Position(ovec[0], ovec[1]), pairCount, regex: Some(this))
        }
        if (rc <= 64) {
            let positions = Array<Position>(pairCount, repeat: Position(-1, -1))
            for (i in 0..rc) {
                positions[i] = Position(ovec[2 * i], ovec[2 * i + 1])
            }
            return MatchData(input, positions[0], pairCount, regex: Some(this), positions: positions)
        }
        let heapOvec = Array<UIntNative>(2 * rc, repeat: 0)
        let rc2 = unsafe {
            let subject = acquireArrayRawData(input.rawData())
            let outRaw = acquireArrayRawData(heapOvec)
            let r = CJ_REGEX_MatchGroups(this.re, subject.pointer, length, start, anchored, outRaw.pointer, UInt32(rc))
            releaseArrayRawData(outRaw)
            releaseArrayRawData(subject)
            let _ = blackBox(this)
            r
        }
        throwIfMatchError(rc2)
        if (rc2 < 0) {
            return None
        }
        let positions = Array<Position>(pairCount, repeat: Position(-1, -1))
        for (i in 0..rc2) {
            positions[i] = Position(heapOvec[2 * i], heapOvec[2 * i + 1])
        }
        return MatchData(input, positions[0], pairCount, regex: Some(this), positions: positions)
    }

    func allCount(input: String, begin: Int64, end: Int64): Int64 {
        if (let Some(scanner) <- bytePattern) {
            return scanner.count(input, begin, end)
        }
        let length = UIntNative(input.size)
        let start = UIntNative(begin)
        let stop = UIntNative(end)
        let count = unsafe {
            let subject = acquireArrayRawData(input.rawData())
            let c = CJ_REGEX_Count(this.re, subject.pointer, length, start, stop, CPointer<Unit>())
            releaseArrayRawData(subject)
            let _ = blackBox(this)
            c
        }
        throwIfMatchError(count)
        return count
    }

    /**
     * Find all matches of the input sequence from the beginning.
     * @param input The the input sequence.
     * @param group Whether enable capture group or not. Disabled by default.
     * @return Array<MatchData> indicates the matches.
     */
    public func findAll(input: String, group!: Bool = false): Array<MatchData> {
        let owner: ?Regex = if (group) { Some(this) } else { None }
        if (let Some(scanner) <- bytePattern) {
            return scanner.findAll(input, owner)
        }
        let list = ArrayList<MatchData>()
        if (group && pairCount > 1) {
            var offset = 0
            while (offset <= input.size) {
                let md = findAt(input, offset, true, false) ?? break
                list.add(md)
                offset = nextMatchOffset(input, md.matchPosition())
            }
        } else {
            let length = UIntNative(input.size)
            var offset = UIntNative(0)
            var batch = MatchBatch()
            // The native scan returns PCRE2_UNSET at exhaustion.
            while (offset != UIntNative.Max && offset <= length) {
                let count = unsafe {
                    let subject = acquireArrayRawData(input.rawData())
                    let c = CJ_REGEX_MatchBatch(this.re, subject.pointer, length, inout offset, CPointer<Unit>(), -1, inout batch)
                    releaseArrayRawData(subject)
                    let _ = blackBox(this)
                    c
                }
                throwIfMatchError(count)
                for (i in 0..count) {
                    let span = batch.spans[i]
                    list.add(MatchData(input, Position(span.start, span.end), pairCount, regex: owner))
                }
            }
        }
        return if (list.size == list.capacity) {
            unsafe { list.getRawArray() }
        } else {
            list.toArray()
        }
    }

    /**
     * Get an iterator for finding all matches of the input sequence from the beginning.
     * @param input The the input sequence.
     * @param group Whether enable capture group or not. Disabled by default.
     * @return Iterator<MatchData> indicates the iterator.
     */
    public func lazyFindAll(input: String, group!: Bool = false): Iterator<MatchData> {
        return FindIterator(this, input, group: group)
    }

    /**
     * Replaces the first subsequence of the input sequence that matches the
     * pattern with the given replacement string from the beginning.
     *
     * @param input The the input sequence.
     * @param replacement The character sequence to be replaced.
     * @return The character that has been replaced.
     */
    public func replace(input: String, replacement: String): String {
        return replace(input, replacement, 0)
    }

    /**
     * Replaces the first subsequence of the input sequence that matches the
     * pattern with the given replacement string from index.
     *
     * @param input The the input sequence.
     * @param replacement The character sequence to be replaced.
     * @param index The the input sequence that matches from index.
     * @return The character that has been replaced.
     *
     * @throws IndexOutOfBoundsException if index is outside the input. Index 0 is also valid for empty input.
     */
    public func replace(input: String, replacement: String, index: Int64): String {
        if (index < 0 || (index != 0 && index >= input.size)) {
            throw IndexOutOfBoundsException("Index out of bounds: index is ${index}, but size is ${input.size}.")
        }

        return replaceFrom(input, replacement, index, 1)
    }

    /**
     * Replaces all subsequence of the input sequence that matches the
     * pattern with the given replacement string from the beginning.
     *
     * @param input The the input sequence.
     * @param replacement The character sequence to be replaced.
     * @return The character that has been replaced.
     */
    public func replaceAll(input: String, replacement: String): String {
        replaceAll(input, replacement, -1)
    }

    /**
     * Replaces all subsequence of the input sequence that matches the
     * pattern with the given replacement string from the beginning.
     *
     * if `limit` is greater than zero then it will replace the string at most `limit` times
     * if `limit` is non-positive, it will replace the string as many times as possible
     * if `limit` is zero, return the string
     *
     * @param input The the input sequence.
     * @param replacement The character sequence to be replaced.
     * @param limit The replacement limit.
     * @return The character that has been replaced.
     */
    public func replaceAll(input: String, replacement: String, limit: Int64): String {
        if (limit == 0) {
            return input
        }

        return replaceFrom(input, replacement, 0, limit)
    }

    private func replaceFrom(input: String, replacement: String, index: Int64, limit: Int64): String {
        let length = UIntNative(input.size)
        var offset = UIntNative(index)
        var batch = MatchBatch()
        var remaining = limit
        var matched = unsafe {
            let subject = acquireArrayRawData(input.rawData())
            let m = CJ_REGEX_MatchBatch(this.re, subject.pointer, length, inout offset, CPointer<Unit>(), remaining, inout batch)
            releaseArrayRawData(subject)
            let _ = blackBox(this)
            m
        }
        throwIfMatchError(matched)
        if (matched == 0) {
            return input
        }

        let sb = if (input.isEmpty()) { StringBuilder() } else { StringBuilder(input.size) }
        var previousEnd = 0
        while (matched > 0) {
            for (i in 0..matched) {
                let span = batch.spans[i]
                let start = Int64(span.start)
                sb.append(input[previousEnd..start])
                sb.append(replacement)
                previousEnd = Int64(span.end)
            }
            if (remaining > 0) {
                remaining -= matched
            }
            if (remaining == 0 || offset == UIntNative.Max || offset > length) {
                break
            }
            matched = unsafe {
                let subject = acquireArrayRawData(input.rawData())
                let m = CJ_REGEX_MatchBatch(this.re, subject.pointer, length, inout offset, CPointer<Unit>(), remaining, inout batch)
                releaseArrayRawData(subject)
                let _ = blackBox(this)
                m
            }
            throwIfMatchError(matched)
        }
        sb.append(input[previousEnd..])
        return sb.toString()
    }

    /**
     * Split the input sequence by all subsequence that matches the pattern as the delimiters.
     *
     * @param input The the input sequence.
     * @return The array of strings computed by splitting the input
     * around matches of this pattern
     */
    public func split(input: String): Array<String> {
        return split(input, -1)
    }

    /**
     * Split the input sequence by all subsequence that matches the pattern as the delimiters
     *
     * if limit n is greater than zero then the string will be separated into at most n substrings
     * if limit n is non-positive, it will separate the string as many times as possible
     *
     * @param input The the input sequence.
     * @param limit The limit of split
     * @return The array of strings computed by splitting the input
     * around matches of this pattern
     */
    public func split(input: String, limit: Int64): Array<String> {
        if (limit == 1) {
            return [input]
        }
        let list = ArrayList<String>()
        let length = UIntNative(input.size)
        var offset = UIntNative(0)
        var previousEnd = 0
        var batch = MatchBatch()
        var remaining = if (limit > 0) { limit - 1 } else { -1 }
        while (offset != UIntNative.Max && offset <= length && remaining != 0) {
            let count = unsafe {
                let subject = acquireArrayRawData(input.rawData())
                let c = CJ_REGEX_MatchBatch(this.re, subject.pointer, length, inout offset, CPointer<Unit>(), remaining, inout batch)
                releaseArrayRawData(subject)
                let _ = blackBox(this)
                c
            }
            throwIfMatchError(count)
            if (count == 0) {
                break
            }
            for (i in 0..count) {
                let span = batch.spans[i]
                list.add(input[previousEnd..Int64(span.start)])
                previousEnd = Int64(span.end)
            }
            if (remaining > 0) {
                remaining -= count
            }
        }
        list.add(input[previousEnd..])
        return if (list.size == list.capacity) {
            unsafe { list.getRawArray() }
        } else {
            list.toArray()
        }
    }

    func nextMatchOffset(input: String, position: Position): Int64 {
        // An empty match can occur after the search cursor.
        let end = position.end
        if (position.start != end) {
            return end
        }
        // Inline (*UTF) also enables UTF mode. Only query PCRE2 if the next byte is a continuation.
        let next = end + 1
        if (next < input.size && (input[next] & 0xC0) == 0x80) {
            let utf = unsafe { CJ_REGEX_UsesUtf(re) }
            let _ = blackBox(this)
            if (utf) {
                return nextCodePoint(input, end)
            }
        }
        return next
    }

    public func string(): String {
        return this.pattern
    }
}

func nextCodePoint(input: String, offset: Int64): Int64 {
    var next = offset + 1
    while (next < input.size && (input[next] & 0xC0) == 0x80) {
        next++
    }
    return next
}
