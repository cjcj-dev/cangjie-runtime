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

func release(pcre2md: Pcre2MatchDataPtr) {
    unsafe {
        CJ_REGEX_FreeMatchData(pcre2md)
    }
}

/**
 * Iterator for lazyFindAll() of Regex
 */
class FindIterator <: Iterator<MatchData> {
    var offset: Int64 = 0

    private let regex: Regex
    private let input: String
    private let group: Bool
    private let pcre2md: Pcre2MatchDataPtr

    init(regex: Regex, input: String, group!: Bool = false) {
        this.regex = regex
        this.input = input
        this.pcre2md = regex.createMatchData()
        this.group = group
    }

    ~init() {
        release(pcre2md)
    }

    public func next(): Option<MatchData> {
        if (offset > input.size) {
            return None
        }
        try {
            let result = regex.find(input, pcre2md, offset, group: group)
            if (let Some(md) <- result) {
                offset = regex.nextMatchOffset(input, md.matchPosition())
            }
            return result
        } finally {
            // This iterator owns the native match data borrowed by find.
            let _ = blackBox(this)
        }
    }
}

// PCRE2's default byte tables classify only ASCII letters, digits and '_' as word bytes.
// Restrict the scanner to nonempty, capture-free matches with no mode changes.
@OverflowWrapping
private func wordByte(b: Byte): Bool {
    return (b | 0x20) - b'a' <= 25 || b - b'0' <= 9 || b == b'_'
}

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
    let bytePattern: ?BytePattern

    var pattern: String
    var flags: Array<RegexFlag>

    private var namedGroups: Option<HashMap<String, Int64>> = None

    public init(pattern: String, flags: Array<RegexFlag>) {
        this.pattern = pattern
        this.flags = flags

        let options: UInt32 = RegexFlag.getValue(flags)

        unsafe {
            var result = CompileResult(CPointer<Unit>(), 0, 0)
            let bytes = acquireArrayRawData(pattern.rawData())
            try {
                CJ_REGEX_Compile(bytes.pointer, UIntNative(pattern.size), options, inout result)
            } finally {
                releaseArrayRawData(bytes)
            }
            if (result.re.isNull()) {
                let errorMsgCString = CJ_REGEX_GetErrorMsg(result.errorCode)
                if (errorMsgCString.isNull()) {
                    throw RegexException("Failed to compile pattern '${pattern}' at offset ${result.errorOffset}.")
                }
                try {
                    let errorMsg = errorMsgCString.toString()
                    throw RegexException(
                        "Failed to compile pattern '${pattern}' at offset ${result.errorOffset}: ${errorMsg}.")
                } finally {
                    LibC.free(errorMsgCString)
                }
            }
            this.re = result.re
            this.bytePattern = BytePattern.parse(pattern, options, result.re)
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

    func createMatchData(): Pcre2MatchDataPtr {
        let pcre2md = unsafe { CJ_REGEX_CreateMatchData(this.re) }
        let _ = blackBox(this)
        if (pcre2md.isNull()) {
            throw RegexException("Failed to create match data for pattern '${pattern}'.")
        }
        return pcre2md
    }

    private func matchSubject(input: String, offset: Int64, pcre2md: Pcre2MatchDataPtr): Int64 {
        let length = UIntNative(input.size)
        let start = UIntNative(offset)
        let rc = unsafe {
            let subject = acquireArrayRawData(input.rawData())
            try {
                CJ_REGEX_Match(this.re, subject.pointer, length, start, pcre2md)
            } finally {
                releaseArrayRawData(subject)
                // The compiled pattern is owned by this Regex and borrowed by the native call.
                let _ = blackBox(this)
            }
        }
        throwIfMatchError(rc)
        return rc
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
        let pcre2md = createMatchData()
        try {
            return matchSubject(input, 0, pcre2md) >= 0
        } finally {
            release(pcre2md)
        }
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
        return findFrom(input, 0, group: group)
    }

    func findFrom(input: String, offset: Int64, group!: Bool): Option<MatchData> {
        let pcre2md = createMatchData()
        try {
            return find(input, pcre2md, offset, group: group)
        } finally {
            release(pcre2md)
        }
    }

    func find(input: String, pcre2md: Pcre2MatchDataPtr, offset: Int64, group!: Bool): Option<MatchData> {
        let rc = matchSubject(input, offset, pcre2md)
        if (rc < 0) {
            return None
        }
        let ovector = unsafe { CJ_REGEX_GetOvector(pcre2md) }
        if (group && rc > 1) {
            let positions = Array<Position>(rc, {i => unsafe { Position(ovector.read(2 * i), ovector.read(2 * i + 1)) }})
            return MatchData(input, positions[0], rc, regex: this, positions: positions)
        }
        let position = unsafe { Position(ovector.read(0), ovector.read(1)) }
        return MatchData(input, position, rc, regex: if (group) { Some(this) } else { None })
    }

    func allCount(input: String, begin: Int64, end: Int64): Int64 {
        if (let Some(scanner) <- bytePattern) {
            return scanner.count(input, begin, end)
        }
        let length = UIntNative(input.size)
        let start = UIntNative(begin)
        let stop = UIntNative(end)
        let pcre2md = createMatchData()
        try {
            let count = unsafe {
                let subject = acquireArrayRawData(input.rawData())
                try {
                    CJ_REGEX_Count(this.re, subject.pointer, length, start, stop, pcre2md)
                } finally {
                    releaseArrayRawData(subject)
                    let _ = blackBox(this)
                }
            }
            throwIfMatchError(count)
            return count
        } finally {
            release(pcre2md)
        }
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
        let pcre2md = createMatchData()
        try {
            if (group && unsafe { CJ_REGEX_GetOvectorCount(pcre2md) } > 1) {
                var offset = 0
                let ovector = unsafe { CJ_REGEX_GetOvector(pcre2md) }
                while (offset <= input.size) {
                    let rc = matchSubject(input, offset, pcre2md)
                    if (rc < 0) {
                        break
                    }
                    let positions = Array<Position>(rc,
                        {i => unsafe { Position(ovector.read(2 * i), ovector.read(2 * i + 1)) }})
                    list.add(MatchData(input, positions[0], rc, regex: owner, positions: positions))
                    offset = nextMatchOffset(input, positions[0])
                }
            } else {
                let length = UIntNative(input.size)
                var offset = UIntNative(0)
                var batch = MatchBatch()
                // The native scan returns PCRE2_UNSET at exhaustion.
                while (offset != UIntNative.Max && offset <= length) {
                    let count = unsafe {
                        let subject = acquireArrayRawData(input.rawData())
                        try {
                            CJ_REGEX_MatchBatch(this.re, subject.pointer, length, inout offset, pcre2md, -1, inout batch)
                        } finally {
                            releaseArrayRawData(subject)
                            let _ = blackBox(this)
                        }
                    }
                    throwIfMatchError(count)
                    for (i in 0..count) {
                        let span = batch.spans[i]
                        list.add(MatchData(input, Position(span.start, span.end), Int64(span.matchedPairs), regex: owner))
                    }
                }
            }
            return if (list.size == list.capacity) {
                unsafe { list.getRawArray() }
            } else {
                list.toArray()
            }
        } finally {
            release(pcre2md)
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
     * @throws IndexOutOfBoundsException if index is less than 0 or index is greater than or equal to input.size.
     */
    public func replace(input: String, replacement: String, index: Int64): String {
        if (index < 0 || index >= input.size) {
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
        let pcre2md = createMatchData()
        try {
            let length = UIntNative(input.size)
            var offset = UIntNative(index)
            var batch = MatchBatch()
            var remaining = limit
            var matched = unsafe {
                let subject = acquireArrayRawData(input.rawData())
                try {
                    CJ_REGEX_MatchBatch(this.re, subject.pointer, length, inout offset, pcre2md, remaining, inout batch)
                } finally {
                    releaseArrayRawData(subject)
                    let _ = blackBox(this)
                }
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
                    try {
                        CJ_REGEX_MatchBatch(this.re, subject.pointer, length, inout offset, pcre2md, remaining, inout batch)
                    } finally {
                        releaseArrayRawData(subject)
                        let _ = blackBox(this)
                    }
                }
                throwIfMatchError(matched)
            }
            sb.append(input[previousEnd..])
            return sb.toString()
        } finally {
            release(pcre2md)
        }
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
     * if limit n is greater than zero then it will separate the string at most n times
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
        let pcre2md = createMatchData()
        try {
            let list = ArrayList<String>()
            let ovector = unsafe { CJ_REGEX_GetOvector(pcre2md) }
            var offset = 0
            var previousEnd = 0
            while (offset <= input.size && (limit <= 0 || list.size < limit - 1)) {
                if (matchSubject(input, offset, pcre2md) < 0) {
                    break
                }
                let position = unsafe { Position(ovector.read(0), ovector.read(1)) }
                list.add(input[previousEnd..position.start])
                previousEnd = position.end
                offset = nextMatchOffset(input, position)
            }
            list.add(input[previousEnd..])
            return if (list.size == list.capacity) {
                unsafe { list.getRawArray() }
            } else {
                list.toArray()
            }
        } finally {
            release(pcre2md)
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
