/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include <stdio.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <limits.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#define PCRE2_STATIC

#ifndef PCRE2_CODE_UNIT_WIDTH
#define PCRE2_CODE_UNIT_WIDTH 8
#endif

#include "pcre2.h"

#ifndef ERR_MSG_LEN
#define ERR_MSG_LEN (256)
#endif

#define CJ_REGEX_MATCH_LIMIT (10000000)
#define CJ_REGEX_RECURSION_LIMIT (1000000)
#define CJ_REGEX_BATCH_SIZE (64)
#define CJ_REGEX_JIT_MIN_LENGTH (512)
#define CJ_REGEX_CACHE_SLOTS (64)
#define CJ_REGEX_CACHE_PATTERN_LIMIT (256)
#define CJ_REGEX_CACHE_CODE_LIMIT (4096)

typedef enum {
    JIT_COLD, JIT_WARM, JIT_COMPILING, JIT_READY, JIT_DISABLED
} JitState;

typedef struct RegexHandle {
    pcre2_code* re;
    pcre2_code* jit;
    atomic_uint refs;
    atomic_uchar jitState;
} RegexHandle;

typedef struct {
    RegexHandle* re;
    int errorCode;
    PCRE2_SIZE errorOffset;
} CompileResult;

typedef struct {
    uint32_t nameCount;
    uint32_t nameEntrySize;
    uint8_t* nameTable;
} NamedTableInfo;

typedef struct {
    PCRE2_SIZE start;
    PCRE2_SIZE end;
    PCRE2_SIZE matchedPairs;
} MatchSpan;

typedef struct {
    MatchSpan spans[CJ_REGEX_BATCH_SIZE];
} MatchBatch;

typedef struct {
    pcre2_match_context* context;
    pcre2_jit_stack* stack;
    int stackAttempted;
} MatchContext;

typedef struct {
    RegexHandle* handle;
    uint32_t options;
    size_t length;
    unsigned char pattern[CJ_REGEX_CACHE_PATTERN_LIMIT];
} CacheEntry;

static CacheEntry compileCache[CJ_REGEX_CACHE_SLOTS];

#ifdef _WIN32
static SRWLOCK compileCacheLock = SRWLOCK_INIT;
static void LockCompileCache(void) { AcquireSRWLockExclusive(&compileCacheLock); }
static void UnlockCompileCache(void) { ReleaseSRWLockExclusive(&compileCacheLock); }
#else
static pthread_mutex_t compileCacheLock = PTHREAD_MUTEX_INITIALIZER;
static void LockCompileCache(void) { pthread_mutex_lock(&compileCacheLock); }
static void UnlockCompileCache(void) { pthread_mutex_unlock(&compileCacheLock); }
#endif

static void FreeMatchContext(MatchContext* state)
{
    pcre2_jit_stack_free(state->stack);
    pcre2_match_context_free(state->context);
    free(state);
}

#ifdef _WIN32
static INIT_ONCE matchContextOnce = INIT_ONCE_STATIC_INIT;
static DWORD matchContextKey = FLS_OUT_OF_INDEXES;

static VOID CALLBACK DestroyMatchContext(PVOID data)
{
    FreeMatchContext(data);
}

static BOOL CALLBACK InitMatchContextKey(PINIT_ONCE once, PVOID param, PVOID* context)
{
    (void)once;
    (void)param;
    (void)context;
    matchContextKey = FlsAlloc(DestroyMatchContext);
    return TRUE;
}
#else
static pthread_once_t matchContextOnce = PTHREAD_ONCE_INIT;
static pthread_key_t matchContextKey;
static int matchContextKeyStatus;
// The key owns the allocation. Cache its pointer to avoid pthread_getspecific on every match.
static _Thread_local MatchContext* threadMatchContext;

static void DestroyMatchContext(void* data)
{
    threadMatchContext = NULL;
    FreeMatchContext(data);
}

static void InitMatchContextKey(void)
{
    matchContextKeyStatus = pthread_key_create(&matchContextKey, DestroyMatchContext);
}
#endif

static MatchContext* GetMatchContext(void)
{
#ifdef _WIN32
    if (!InitOnceExecuteOnce(&matchContextOnce, InitMatchContextKey, NULL, NULL) ||
        matchContextKey == FLS_OUT_OF_INDEXES) {
        return NULL;
    }
    MatchContext* cached = FlsGetValue(matchContextKey);
#else
    MatchContext* cached = threadMatchContext;
#endif
    if (cached != NULL) {
        return cached;
    }
#ifndef _WIN32
    if (pthread_once(&matchContextOnce, InitMatchContextKey) != 0 || matchContextKeyStatus != 0) {
        return NULL;
    }
#endif

    MatchContext* state = malloc(sizeof(*state));
    if (state == NULL) {
        return NULL;
    }
    state->context = pcre2_match_context_create(NULL);
    if (state->context == NULL) {
        free(state);
        return NULL;
    }
    pcre2_set_match_limit(state->context, CJ_REGEX_MATCH_LIMIT);
    pcre2_set_recursion_limit(state->context, CJ_REGEX_RECURSION_LIMIT);
    state->stack = NULL;
    state->stackAttempted = 0;

#ifdef _WIN32
    if (!FlsSetValue(matchContextKey, state)) {
#else
    if (pthread_setspecific(matchContextKey, state) != 0) {
#endif
        FreeMatchContext(state);
        return NULL;
    }
#ifndef _WIN32
    threadMatchContext = state;
#endif
    return state;
}

extern void CJ_REGEX_FreeCode(RegexHandle* handle)
{
    if (handle != NULL && atomic_fetch_sub_explicit(&handle->refs, 1, memory_order_acq_rel) == 1) {
        pcre2_code_free(handle->jit);
        pcre2_code_free(handle->re);
        free(handle);
    }
}

static RegexHandle* GetCachedCode(const CacheEntry* entry, const unsigned char* pattern, size_t length,
    uint32_t options)
{
    // Called under the cache lock, which keeps the cache's reference alive until we take our own.
    RegexHandle* handle = entry->handle;
    if (handle != NULL && entry->options == options && entry->length == length &&
        memcmp(entry->pattern, pattern, length) == 0) {
        atomic_fetch_add_explicit(&handle->refs, 1, memory_order_relaxed);
        return handle;
    }
    return NULL;
}

extern void CJ_REGEX_Compile(const unsigned char* pattern, size_t length, uint32_t options, CompileResult* result)
{
    result->errorCode = INT_MIN;
    result->errorOffset = 0;
    result->re = NULL;
    if (length == 0) {
        pattern = (const unsigned char*)"";
    }
    // Preserve the previous CString pattern semantics, including embedded NULs.
    const unsigned char* terminator = memchr(pattern, 0, length);
    if (terminator != NULL) {
        length = (size_t)(terminator - pattern);
    }

    CacheEntry* entry = NULL;
    if (length <= CJ_REGEX_CACHE_PATTERN_LIMIT) {
        uint32_t hash = 2166136261u ^ options;
        for (size_t i = 0; i < length; ++i) {
            hash = (hash ^ pattern[i]) * 16777619u;
        }
        entry = &compileCache[hash % CJ_REGEX_CACHE_SLOTS];
        LockCompileCache();
        result->re = GetCachedCode(entry, pattern, length, options);
        UnlockCompileCache();
        if (result->re != NULL) {
            return;
        }
    }

    pcre2_code* re = pcre2_compile(pattern, length, options, &result->errorCode, &result->errorOffset, NULL);
    if (re == NULL) {
        return;
    }
    RegexHandle* handle = malloc(sizeof(*handle));
    if (handle == NULL) {
        result->errorCode = PCRE2_ERROR_NOMEMORY;
        pcre2_code_free(re);
        return;
    }
    handle->re = re;
    handle->jit = NULL;
    atomic_init(&handle->refs, 1);

    uint32_t limit;
    uint32_t jit = 0;
    // JIT ignores explicit depth and heap limits and accounts for the match limit differently.
    int eligible = pcre2_config(PCRE2_CONFIG_JIT, &jit) == 0 && jit != 0 &&
        pcre2_pattern_info(re, PCRE2_INFO_DEPTHLIMIT, &limit) != 0 &&
        pcre2_pattern_info(re, PCRE2_INFO_HEAPLIMIT, &limit) != 0 &&
        pcre2_pattern_info(re, PCRE2_INFO_MATCHLIMIT, &limit) != 0;
    atomic_init(&handle->jitState, eligible ? JIT_COLD : JIT_DISABLED);
    result->re = handle;

    PCRE2_SIZE codeSize;
    if (entry == NULL || pcre2_pattern_info(re, PCRE2_INFO_SIZE, &codeSize) != 0 ||
        codeSize > CJ_REGEX_CACHE_CODE_LIMIT) {
        return;
    }
    LockCompileCache();
    RegexHandle* cached = GetCachedCode(entry, pattern, length, options);
    RegexHandle* release = handle;
    if (cached != NULL) {
        result->re = cached;
    } else {
        release = entry->handle;
        memcpy(entry->pattern, pattern, length);
        entry->length = length;
        entry->options = options;
        atomic_fetch_add_explicit(&handle->refs, 1, memory_order_relaxed);
        entry->handle = handle;
    }
    UnlockCompileCache();
    CJ_REGEX_FreeCode(release);
}

static pcre2_code* GetJitCode(RegexHandle* handle, PCRE2_SIZE length)
{
    unsigned char state = atomic_load_explicit(&handle->jitState, memory_order_acquire);
    if (state == JIT_COLD && length < CJ_REGEX_JIT_MIN_LENGTH) {
        if (atomic_compare_exchange_strong_explicit(&handle->jitState, &state, JIT_WARM,
            memory_order_acquire, memory_order_acquire)) {
            return NULL;
        }
    }
    if (state == JIT_READY) {
        return handle->jit;
    }
    if (state == JIT_COMPILING || state == JIT_DISABLED ||
        !atomic_compare_exchange_strong_explicit(&handle->jitState, &state, JIT_COMPILING,
            memory_order_relaxed, memory_order_relaxed)) {
        return NULL;
    }

    // PCRE2 mutates its code during JIT compilation. Readers keep using the original
    // while this thread builds a private copy, then acquire the published copy via jitState.
    pcre2_code* copy = pcre2_code_copy(handle->re);
    PCRE2_SIZE size = 0;
    if (copy != NULL && pcre2_jit_compile(copy, PCRE2_JIT_COMPLETE) == 0 &&
        pcre2_pattern_info(copy, PCRE2_INFO_JITSIZE, &size) == 0 && size != 0) {
        handle->jit = copy;
        atomic_store_explicit(&handle->jitState, JIT_READY, memory_order_release);
        return copy;
    }
    pcre2_code_free(copy);
    atomic_store_explicit(&handle->jitState, JIT_DISABLED, memory_order_release);
    return NULL;
}

static const pcre2_code* SelectMatchCode(MatchContext* state, RegexHandle* handle, PCRE2_SIZE length)
{
    pcre2_code* jit = GetJitCode(handle, length);
    if (jit == NULL) {
        return handle->re;
    }
    if (!state->stackAttempted) {
        state->stackAttempted = 1;
        state->stack = pcre2_jit_stack_create(32 * 1024, 512 * 1024, NULL);
        if (state->stack != NULL) {
            pcre2_jit_stack_assign(state->context, NULL, state->stack);
        }
    }
    return state->stack == NULL ? handle->re : jit;
}

extern pcre2_match_data* CJ_REGEX_CreateMatchData(const RegexHandle* handle)
{
    return pcre2_match_data_create_from_pattern(handle->re, NULL);
}

static int Match(const MatchContext* state, const pcre2_code* re, const pcre2_code* interpreter,
    const unsigned char* subject, PCRE2_SIZE length, PCRE2_SIZE offset, pcre2_match_data* matchData)
{
    // Keep PCRE2's offset and UTF validation. Use a valid pointer for empty managed strings.
    if (length == 0) {
        subject = (const unsigned char*)"";
    }
    int rc = pcre2_match(re, subject, length, offset, 0, matchData, state->context);
    if (re != interpreter && (rc == PCRE2_ERROR_JIT_STACKLIMIT || rc == PCRE2_ERROR_MATCHLIMIT)) {
        return pcre2_match(interpreter, subject, length, offset, 0, matchData, state->context);
    }
    return rc;
}

extern int64_t CJ_REGEX_Match(RegexHandle* handle, const unsigned char* subject, PCRE2_SIZE length,
    PCRE2_SIZE offset, pcre2_match_data* matchData)
{
    MatchContext* state = GetMatchContext();
    if (state == NULL) {
        return PCRE2_ERROR_NOMEMORY;
    }
    const pcre2_code* re = SelectMatchCode(state, handle, length);
    return Match(state, re, handle->re, subject, length, offset, matchData);
}
extern PCRE2_SIZE* CJ_REGEX_GetOvector(pcre2_match_data* matchData)
{
    return pcre2_get_ovector_pointer(matchData);
}

extern uint32_t CJ_REGEX_GetOvectorCount(pcre2_match_data* matchData)
{
    return pcre2_get_ovector_count(matchData);
}

static int UsesUtf(const pcre2_code* re)
{
    uint32_t options = 0;
    (void)pcre2_pattern_info(re, PCRE2_INFO_ALLOPTIONS, &options);
    return (options & PCRE2_UTF) != 0;
}

static PCRE2_SIZE AdvanceEmptyMatch(const unsigned char* subject, PCRE2_SIZE length, PCRE2_SIZE offset, int utf)
{
    // Avoid computing length + 1 when the last match is at the end.
    if (offset == length) {
        return PCRE2_UNSET;
    }
    ++offset;
    if (utf) {
        while (offset < length && (subject[offset] & 0xc0) == 0x80) {
            ++offset;
        }
    }
    return offset;
}

// Whole-match consumers can read a batch from caller-owned storage after unpinning the subject.
extern int64_t CJ_REGEX_MatchBatch(RegexHandle* handle, const unsigned char* subject, PCRE2_SIZE length,
    PCRE2_SIZE* offset, pcre2_match_data* matchData, int64_t limit, MatchBatch* batch)
{
    MatchContext* state = GetMatchContext();
    if (state == NULL) {
        return PCRE2_ERROR_NOMEMORY;
    }
    int64_t capacity = limit > 0 && limit < CJ_REGEX_BATCH_SIZE ? limit : CJ_REGEX_BATCH_SIZE;
    int64_t count = 0;
    const pcre2_code* re = SelectMatchCode(state, handle, length);
    int utf = UsesUtf(handle->re);
    while (count < capacity && *offset != PCRE2_UNSET && *offset <= length) {
        int rc = Match(state, re, handle->re, subject, length, *offset, matchData);
        if (rc < 0) {
            if (rc == PCRE2_ERROR_MATCHLIMIT || rc == PCRE2_ERROR_RECURSIONLIMIT || rc == PCRE2_ERROR_NOMEMORY) {
                return rc;
            }
            *offset = PCRE2_UNSET;
            break;
        }
        const PCRE2_SIZE* ovector = pcre2_get_ovector_pointer(matchData);
        batch->spans[count++] = (MatchSpan){ ovector[0], ovector[1], (PCRE2_SIZE)rc };
        *offset = *offset == ovector[1] ? AdvanceEmptyMatch(subject, length, *offset, utf) : ovector[1];
    }
    return count;
}

extern unsigned char* CJ_REGEX_GetErrorMsg(const int errorCode)
{
    unsigned char* msg = (uint8_t*)malloc(ERR_MSG_LEN);
    if (msg == NULL) {
        return msg;
    }
    pcre2_get_error_message(errorCode, msg, ERR_MSG_LEN);
    return msg;
}

static uint32_t CJ_REGEX_GetNameCount(const pcre2_code* re)
{
    uint32_t count;
    (void)pcre2_pattern_info(re, /* the compiled pattern */
        PCRE2_INFO_NAMECOUNT,    /* count of named capture group */
        &count);                 /* where to put the answer */
    return count;
}

static uint32_t CJ_REGEX_GetNameEntrySize(const pcre2_code* re)
{
    uint32_t size;
    (void)pcre2_pattern_info(re,  /* the compiled pattern */
        PCRE2_INFO_NAMEENTRYSIZE, /* size of each entry in the table */
        &size);                   /* where to put the answer */
    return size;
}

static uint8_t* CJ_REGEX_GetNameTable(const pcre2_code* re)
{
    PCRE2_SPTR table;
    (void)pcre2_pattern_info(re, /* the compiled pattern */
        PCRE2_INFO_NAMETABLE,    /* address of the table */
        &table);                 /* where to put the answer */
    return (uint8_t*)table;
}

extern NamedTableInfo* CJ_REGEX_GetNameTableInfo(const RegexHandle* handle)
{
    NamedTableInfo* info = (NamedTableInfo*)malloc(sizeof(NamedTableInfo));
    if (info == NULL) {
        return info;
    }

    const pcre2_code* re = handle->re;
    info->nameCount = CJ_REGEX_GetNameCount(re);
    info->nameEntrySize = CJ_REGEX_GetNameEntrySize(re);
    info->nameTable = CJ_REGEX_GetNameTable(re);

    return info;
}

extern void CJ_REGEX_FreeMatchData(pcre2_match_data* md)
{
    pcre2_match_data_free(md);
}

extern int64_t CJ_REGEX_Count(RegexHandle* handle, const unsigned char* subject, const PCRE2_SIZE length,
    const PCRE2_SIZE offset, const PCRE2_SIZE end, pcre2_match_data* matchData)
{
    MatchContext* state = GetMatchContext();
    if (state == NULL) {
        return PCRE2_ERROR_NOMEMORY;
    }

    PCRE2_SIZE startOffset = offset;
    int64_t count = 0;
    int matchResult = 0;
    const pcre2_code* re = SelectMatchCode(state, handle, length);
    int utf = UsesUtf(handle->re);
    while (startOffset != PCRE2_UNSET && startOffset <= end &&
        (matchResult = Match(state, re, handle->re, subject, length, startOffset, matchData)) > 0) {
        const PCRE2_SIZE* ovector = pcre2_get_ovector_pointer(matchData);
        startOffset = startOffset == ovector[1] ? AdvanceEmptyMatch(subject, length, startOffset, utf) : ovector[1];
        count++;
    }
    if (matchResult == PCRE2_ERROR_MATCHLIMIT || matchResult == PCRE2_ERROR_RECURSIONLIMIT ||
        matchResult == PCRE2_ERROR_NOMEMORY) {
        return matchResult;
    }
    return count;
}
