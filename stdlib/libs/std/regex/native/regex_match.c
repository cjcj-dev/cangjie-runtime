/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <limits.h>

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

typedef struct {
    pcre2_code* re;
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
} MatchContext;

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
    state->stack = pcre2_jit_stack_create(32 * 1024, 512 * 1024, NULL);
    if (state->stack != NULL) {
        pcre2_jit_stack_assign(state->context, NULL, state->stack);
    }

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

extern void CJ_REGEX_Compile(const unsigned char* pattern, uint32_t options, CompileResult* result)
{
    result->errorCode = INT_MIN;
    result->errorOffset = 0;
    result->re = pcre2_compile(pattern, PCRE2_ZERO_TERMINATED, options, &result->errorCode,
        &result->errorOffset, NULL);
    if (result->re == NULL) {
        return;
    }

    uint32_t limit;
    // Users can request interpreter resource limits in the pattern. JIT ignores the depth and
    // heap limits and accounts for the match limit differently.
    if (pcre2_pattern_info(result->re, PCRE2_INFO_DEPTHLIMIT, &limit) != 0 &&
        pcre2_pattern_info(result->re, PCRE2_INFO_HEAPLIMIT, &limit) != 0 &&
        pcre2_pattern_info(result->re, PCRE2_INFO_MATCHLIMIT, &limit) != 0) {
        // JIT is optional. pcre2_match uses the interpreter if no JIT code was generated.
        (void)pcre2_jit_compile(result->re, PCRE2_JIT_COMPLETE);
    }
}

extern pcre2_match_data* CJ_REGEX_CreateMatchData(const pcre2_code* re)
{
    return pcre2_match_data_create_from_pattern(re, NULL);
}

static int Match(const MatchContext* state, const pcre2_code* re, const unsigned char* subject,
    PCRE2_SIZE length, PCRE2_SIZE offset, pcre2_match_data* matchData)
{
    // Keep PCRE2's offset and UTF validation. Use a valid pointer for empty managed strings.
    if (length == 0) {
        subject = (const unsigned char*)"";
    }
    uint32_t options = state->stack == NULL ? PCRE2_NO_JIT : 0;
    int rc = pcre2_match(re, subject, length, offset, options, matchData, state->context);
    if (options == 0 && (rc == PCRE2_ERROR_JIT_STACKLIMIT || rc == PCRE2_ERROR_MATCHLIMIT)) {
        PCRE2_SIZE jitSize = 0;
        if (pcre2_pattern_info(re, PCRE2_INFO_JITSIZE, &jitSize) == 0 && jitSize > 0) {
            return pcre2_match(re, subject, length, offset, PCRE2_NO_JIT, matchData, state->context);
        }
    }
    return rc;
}

extern int64_t CJ_REGEX_Match(const pcre2_code* re, const unsigned char* subject, PCRE2_SIZE length,
    PCRE2_SIZE offset, pcre2_match_data* matchData)
{
    MatchContext* state = GetMatchContext();
    if (state == NULL) {
        return PCRE2_ERROR_NOMEMORY;
    }
    return Match(state, re, subject, length, offset, matchData);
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
extern int64_t CJ_REGEX_MatchBatch(const pcre2_code* re, const unsigned char* subject, PCRE2_SIZE length,
    PCRE2_SIZE* offset, pcre2_match_data* matchData, int64_t limit, MatchBatch* batch)
{
    MatchContext* state = GetMatchContext();
    if (state == NULL) {
        return PCRE2_ERROR_NOMEMORY;
    }
    int64_t capacity = limit > 0 && limit < CJ_REGEX_BATCH_SIZE ? limit : CJ_REGEX_BATCH_SIZE;
    int64_t count = 0;
    int utf = UsesUtf(re);
    while (count < capacity && *offset != PCRE2_UNSET && *offset <= length) {
        int rc = Match(state, re, subject, length, *offset, matchData);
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

extern NamedTableInfo* CJ_REGEX_GetNameTableInfo(const pcre2_code* re)
{
    NamedTableInfo* info = (NamedTableInfo*)malloc(sizeof(NamedTableInfo));
    if (info == NULL) {
        return info;
    }

    info->nameCount = CJ_REGEX_GetNameCount(re);
    info->nameEntrySize = CJ_REGEX_GetNameEntrySize(re);
    info->nameTable = CJ_REGEX_GetNameTable(re);

    return info;
}

extern void CJ_REGEX_FreeCode(pcre2_code* re)
{
    pcre2_code_free(re);
}

extern void CJ_REGEX_FreeMatchData(pcre2_match_data* md)
{
    pcre2_match_data_free(md);
}

extern int64_t CJ_REGEX_Count(const pcre2_code* re, const unsigned char* subject, const PCRE2_SIZE length,
    const PCRE2_SIZE offset, const PCRE2_SIZE end, pcre2_match_data* matchData)
{
    MatchContext* state = GetMatchContext();
    if (state == NULL) {
        return PCRE2_ERROR_NOMEMORY;
    }

    PCRE2_SIZE startOffset = offset;
    int64_t count = 0;
    int matchResult = 0;
    int utf = UsesUtf(re);
    while (startOffset != PCRE2_UNSET && startOffset <= end &&
        (matchResult = Match(state, re, subject, length, startOffset, matchData)) > 0) {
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
