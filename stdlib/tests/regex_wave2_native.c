/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

/* Link the regex FFI object with PCRE2 and the GNU --wrap symbols below. */
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

typedef struct RegexHandle RegexHandle;

typedef struct {
    RegexHandle* re;
    int errorCode;
    PCRE2_SIZE errorOffset;
} CompileResult;

void CJ_REGEX_Compile(const unsigned char*, size_t, uint32_t, CompileResult*);
RegexHandle* CJ_REGEX_TryCompileCached(const unsigned char*, size_t, uint32_t);
pcre2_match_data* CJ_REGEX_CreateMatchData(const RegexHandle*);
int64_t CJ_REGEX_Match(RegexHandle*, const unsigned char*, PCRE2_SIZE, PCRE2_SIZE, pcre2_match_data*);
void CJ_REGEX_FreeCode(RegexHandle*);

static atomic_int contextsCreated;
static atomic_int contextsFreed;
static atomic_int stacksCreated;
static atomic_int stacksFreed;
static atomic_int jitCompiles;
static atomic_int jitMatches;
static atomic_int codesFreed;
static pthread_mutex_t promotionLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t promotionSignal = PTHREAD_COND_INITIALIZER;
static int pausePromotion;
static pcre2_code* promotionTarget;
static _Atomic(const pcre2_code*) lastMatchCode;
static _Thread_local int failNextStackAllocation;
static _Thread_local int failNextJitMatch;
static _Thread_local int stackAttempts;
static _Thread_local int observeInterpreterLimit;
static int interpreterLimited;
static int interpreterWaiting;

pcre2_match_context* __real_pcre2_match_context_create_8(pcre2_general_context*);
void __real_pcre2_match_context_free_8(pcre2_match_context*);
pcre2_jit_stack* __real_pcre2_jit_stack_create_8(PCRE2_SIZE, PCRE2_SIZE, pcre2_general_context*);
void __real_pcre2_jit_stack_free_8(pcre2_jit_stack*);

pcre2_match_context* __wrap_pcre2_match_context_create_8(pcre2_general_context* general)
{
    pcre2_match_context* context = __real_pcre2_match_context_create_8(general);
    if (context != NULL) {
        atomic_fetch_add(&contextsCreated, 1);
    }
    return context;
}

void __wrap_pcre2_match_context_free_8(pcre2_match_context* context)
{
    if (context != NULL) {
        atomic_fetch_add(&contextsFreed, 1);
    }
    __real_pcre2_match_context_free_8(context);
}

pcre2_jit_stack* __wrap_pcre2_jit_stack_create_8(PCRE2_SIZE start, PCRE2_SIZE max, pcre2_general_context* general)
{
    ++stackAttempts;
    if (failNextStackAllocation) {
        failNextStackAllocation = 0;
        return NULL;
    }
    pcre2_jit_stack* stack = __real_pcre2_jit_stack_create_8(start, max, general);
    if (stack != NULL) {
        atomic_fetch_add(&stacksCreated, 1);
    }
    return stack;
}

void __wrap_pcre2_jit_stack_free_8(pcre2_jit_stack* stack)
{
    if (stack != NULL) {
        atomic_fetch_add(&stacksFreed, 1);
    }
    __real_pcre2_jit_stack_free_8(stack);
}

int __real_pcre2_jit_compile_8(pcre2_code*, uint32_t);
int __real_pcre2_match_8(const pcre2_code*, PCRE2_SPTR, PCRE2_SIZE, PCRE2_SIZE, uint32_t,
    pcre2_match_data*, pcre2_match_context*);
void __real_pcre2_code_free_8(pcre2_code*);
int __real_pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);

int __wrap_pthread_cond_wait(pthread_cond_t* condition, pthread_mutex_t* mutex)
{
    if (observeInterpreterLimit && condition != &promotionSignal) {
        pthread_mutex_lock(&promotionLock);
        interpreterWaiting = 1;
        pthread_cond_broadcast(&promotionSignal);
        pthread_mutex_unlock(&promotionLock);
    }
    return __real_pthread_cond_wait(condition, mutex);
}

int __wrap_pcre2_jit_compile_8(pcre2_code* code, uint32_t options)
{
    atomic_fetch_add(&jitCompiles, 1);
    pthread_mutex_lock(&promotionLock);
    if (pausePromotion) {
        promotionTarget = code;
        pthread_cond_broadcast(&promotionSignal);
        while (pausePromotion) {
            pthread_cond_wait(&promotionSignal, &promotionLock);
        }
    }
    pthread_mutex_unlock(&promotionLock);
    return __real_pcre2_jit_compile_8(code, options);
}

int __wrap_pcre2_match_8(const pcre2_code* code, PCRE2_SPTR subject, PCRE2_SIZE length,
    PCRE2_SIZE offset, uint32_t options, pcre2_match_data* data, pcre2_match_context* context)
{
    PCRE2_SIZE size = 0;
    if (pcre2_pattern_info(code, PCRE2_INFO_JITSIZE, &size) == 0 && size != 0 && !(options & PCRE2_NO_JIT)) {
        atomic_fetch_add(&jitMatches, 1);
        if (failNextJitMatch) {
            failNextJitMatch = 0;
            return PCRE2_ERROR_JIT_STACKLIMIT;
        }
    }
    atomic_store(&lastMatchCode, code);
    int rc = __real_pcre2_match_8(code, subject, length, offset, options, data, context);
    if (observeInterpreterLimit && size == 0 && rc == PCRE2_ERROR_MATCHLIMIT) {
        pthread_mutex_lock(&promotionLock);
        interpreterLimited = 1;
        pthread_cond_broadcast(&promotionSignal);
        pthread_mutex_unlock(&promotionLock);
    }
    return rc;
}

void __wrap_pcre2_code_free_8(pcre2_code* code)
{
    if (code != NULL) {
        atomic_fetch_add(&codesFreed, 1);
    }
    __real_pcre2_code_free_8(code);
}

static void Check(int condition, const char* message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(1);
    }
}

static void* MatchOnWorker(void* code)
{
    RegexHandle* re = code;
    pcre2_match_data* data = CJ_REGEX_CreateMatchData(re);
    Check(data != NULL, "match data allocation");
    const unsigned char subject[] = { 0xc3, 0xa9, ':', '4', '2' };
    const unsigned char invalid[] = { 0xff };
    for (int i = 0; i < 32; ++i) {
        Check(CJ_REGEX_Match(re, subject, sizeof(subject), 0, data) == 2, "UTF lookbehind and capture");
        const PCRE2_SIZE* vector = pcre2_get_ovector_pointer(data);
        Check(vector[0] == 3 && vector[1] == 5, "capture offsets");
        Check(CJ_REGEX_Match(re, subject, sizeof(subject), 1, data) == PCRE2_ERROR_BADUTFOFFSET,
            "reject offset inside a UTF-8 character");
        Check(CJ_REGEX_Match(re, invalid, sizeof(invalid), 0, data) < PCRE2_ERROR_NOMATCH,
            "reject invalid UTF-8 subject");
    }
    pcre2_match_data_free(data);
    return NULL;
}

static RegexHandle* Compile(const char* pattern, uint32_t options)
{
    CompileResult result;
    CJ_REGEX_Compile((const unsigned char*)pattern, strlen(pattern), options, &result);
    Check(result.re != NULL, "compile into caller storage");
    return result.re;
}

static int64_t MatchAtOffset(RegexHandle* re, const char* subject, size_t length, size_t offset)
{
    pcre2_match_data* data = CJ_REGEX_CreateMatchData(re);
    Check(data != NULL, "match data allocation");
    int64_t rc = CJ_REGEX_Match(re, (const unsigned char*)subject, length, offset, data);
    pcre2_match_data_free(data);
    return rc;
}

static int64_t MatchOnce(RegexHandle* re, const char* subject, size_t length)
{
    return MatchAtOffset(re, subject, length, 0);
}

static void* JoinCompileCache(void* code)
{
    RegexHandle* re = Compile("(?<=:)([0-9]+)", PCRE2_UTF);
    Check(re == code, "concurrent constructors share the same compiled handle");
    Check(MatchOnce(re, ":42", 3) == 2, "cache hit matches during another thread's promotion");
    CJ_REGEX_FreeCode(re);
    return NULL;
}

static void CheckConcurrentPromotion(RegexHandle* re)
{
    Check(atomic_load(&jitCompiles) == 0, "constructor does not compile JIT code");
    Check(MatchOnce(re, ":42", 3) == 2, "first short subject matches");
    Check(atomic_load(&jitCompiles) == 0, "first short subject uses interpreter");
    Check(atomic_load(&stacksCreated) == 0, "interpreter does not allocate a JIT stack");
    const pcre2_code* interpreter = atomic_load(&lastMatchCode);
    pausePromotion = 1;

    pthread_t promoter;
    Check(pthread_create(&promoter, NULL, MatchOnWorker, re) == 0, "start promoting worker");
    pthread_mutex_lock(&promotionLock);
    while (promotionTarget == NULL) {
        pthread_cond_wait(&promotionSignal, &promotionLock);
    }
    Check(promotionTarget != interpreter, "JIT compiler has a private code copy");
    pthread_mutex_unlock(&promotionLock);

    pthread_t reader;
    Check(pthread_create(&reader, NULL, JoinCompileCache, re) == 0, "start concurrent cache reader");
    Check(pthread_join(reader, NULL) == 0, "reader completes while compilation is paused");
    Check(atomic_load(&lastMatchCode) == interpreter, "in-flight promotion leaves interpreter available");
    pthread_mutex_lock(&promotionLock);
    pausePromotion = 0;
    pthread_cond_broadcast(&promotionSignal);
    pthread_mutex_unlock(&promotionLock);
    Check(pthread_join(promoter, NULL) == 0, "join promoting worker");
    Check(atomic_load(&jitCompiles) == 1, "second short match promotes exactly once");
    Check(atomic_load(&jitMatches) > 0, "published JIT copy matches");
}

static void CheckOneShotAndFallback(void)
{
    enum { ONE_SHOTS = 2048 };
    int initialCompiles = atomic_load(&jitCompiles);
    int initialFrees = atomic_load(&codesFreed);
    char pattern[320];
    memset(pattern, 'x', sizeof(pattern));
    memcpy(pattern, "^a(?#", 5);
    memcpy(pattern + sizeof(pattern) - 2, ")", 2);
    for (int i = 0; i < ONE_SHOTS; ++i) {
        // A unique comment makes each pattern different and the length bypasses the constructor cache.
        char sequence[8];
        snprintf(sequence, sizeof(sequence), "%04d", i);
        memcpy(pattern + 5, sequence, 4);
        RegexHandle* oneShot = Compile(pattern, 0);
        Check(MatchOnce(oneShot, "a", 1) == 1, "one-shot pattern matches");
        CJ_REGEX_FreeCode(oneShot);
    }
    Check(atomic_load(&jitCompiles) == initialCompiles, "one-shot short subjects generate zero JIT code");
    Check(atomic_load(&codesFreed) == initialFrees + ONE_SHOTS, "every uncached one-shot code is freed");

    RegexHandle* longFirst = Compile("^a", 0);
    char subject[512];
    memset(subject, 'a', sizeof(subject));
    Check(MatchOnce(longFirst, subject, sizeof(subject)) == 1, "long first subject matches");
    Check(atomic_load(&jitCompiles) == initialCompiles + 1, "long first subject promotes immediately");
    CJ_REGEX_FreeCode(longFirst);

    RegexHandle* fallback = Compile("(*UTF)\\C", 0);
    Check(MatchOnce(fallback, subject, sizeof(subject)) == 1, "unsupported JIT pattern matches by interpreter");
    Check(MatchOnce(fallback, subject, sizeof(subject)) == 1, "unsupported JIT pattern still matches on reuse");
    Check(atomic_load(&jitCompiles) == initialCompiles + 2, "unsupported JIT compilation is attempted once");
    CJ_REGEX_FreeCode(fallback);
}

static void CheckCacheEviction(void)
{
    // These two keys occupy distinct global slots with the same low four bits.
    RegexHandle* first = Compile("a", 0);
    RegexHandle* second = Compile("q", 0);
    RegexHandle* hit = CJ_REGEX_TryCompileCached((const unsigned char*)"a", 1, 0);
    Check(hit == first, "thread-local probe retains both hot slots");
    Check(CJ_REGEX_TryCompileCached((const unsigned char*)"a", 1, PCRE2_CASELESS) == NULL,
        "last-key probe distinguishes flags");
    Check(CJ_REGEX_TryCompileCached((const unsigned char*)"a\0(", 3, 0) == NULL,
        "embedded NUL goes through the CString-compatible compile path");
    CJ_REGEX_FreeCode(hit);
    CJ_REGEX_FreeCode(first);
    CJ_REGEX_FreeCode(second);

    // These keys collide under the direct-mapped cache hash.
    RegexHandle* old = Compile("a", 0);
    RegexHandle* different = Compile("!", 0);
    RegexHandle* fresh = Compile("a", 0);
    Check(old != fresh, "constructor cache replaces colliding keys");
    Check(MatchOnce(old, "a", 1) == 1 && MatchOnce(old, "!", 1) == PCRE2_ERROR_NOMATCH,
        "live handles keep their compiled code after eviction");
    Check(MatchOnce(different, "!", 1) == 1, "colliding handles preserve their own patterns");
    CJ_REGEX_FreeCode(old);
    CJ_REGEX_FreeCode(different);
    CJ_REGEX_FreeCode(fresh);

    RegexHandle* exact = Compile("^b$", 0);
    RegexHandle* caseless = Compile("^b$", PCRE2_CASELESS);
    Check(MatchOnce(exact, "B", 1) == PCRE2_ERROR_NOMATCH && MatchOnce(caseless, "B", 1) == 1,
        "constructor cache distinguishes compile options");
    CJ_REGEX_FreeCode(exact);
    CJ_REGEX_FreeCode(caseless);
}

static const char limitPattern[] = "^(?:(a|aa)+b|a+)$";
static const char limitSubject[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

static void CheckLimitRecovery(void)
{
    RegexHandle* control = Compile("(*NO_JIT)^(?:(a|aa)+b|a+)$", 0);
    Check(MatchOnce(control, limitSubject, strlen(limitSubject)) == PCRE2_ERROR_MATCHLIMIT,
        "interpreter-only control reaches the default match limit");
    CJ_REGEX_FreeCode(control);

    RegexHandle* re = Compile(limitPattern, 0);
    int64_t cold = MatchOnce(re, limitSubject, strlen(limitSubject));
    int64_t warm = MatchOnce(re, limitSubject, strlen(limitSubject));
    Check(cold == warm && warm == 1, "cold and warm calls agree when only the interpreter reaches its limit");

    const char bothLimited[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    RegexHandle* limited = Compile("^(?:(a|aa)+b|a+)$(?#both limited)", 0);
    Check(MatchOnce(limited, bothLimited, strlen(bothLimited)) == PCRE2_ERROR_MATCHLIMIT,
        "preserve the match limit when neither engine completes");
    int initialJitMatches = atomic_load(&jitMatches);
    Check(MatchOnce(limited, bothLimited, strlen(bothLimited)) == PCRE2_ERROR_MATCHLIMIT &&
        atomic_load(&jitMatches) == initialJitMatches + 1, "warm match limit does not retry JIT twice");
    CJ_REGEX_FreeCode(limited);

    char padded[512];
    size_t offset = sizeof(padded) - strlen(limitSubject);
    memset(padded, 'x', offset);
    memcpy(padded + offset, limitSubject, strlen(limitSubject));
    RegexHandle* longFirst = Compile("\\G(?:(a|aa)+b|a+)$", 0);
    Check(MatchAtOffset(longFirst, padded, sizeof(padded), offset) == cold,
        "long first call agrees at the same matching position");
    CJ_REGEX_FreeCode(longFirst);

    initialJitMatches = atomic_load(&jitMatches);
    failNextJitMatch = 1;
    Check(MatchOnce(re, "aa", 2) == 1 && atomic_load(&jitMatches) == initialJitMatches + 1,
        "JIT stack limit falls back to the interpreter once");
    CJ_REGEX_FreeCode(re);
    puts("PASS: cold, warm, long-subject and both-engine limits, plus JIT stack fallback");
}

static void* PromoteOnLongSubject(void* code)
{
    char subject[512];
    memset(subject, 'a', sizeof(subject));
    subject[0] = 'b';
    Check(MatchOnce(code, subject, sizeof(subject)) == PCRE2_ERROR_NOMATCH, "long promotion control does not match");
    return NULL;
}

static void* MatchDuringPromotion(void* code)
{
    observeInterpreterLimit = 1;
    Check(MatchOnce(code, limitSubject, strlen(limitSubject)) == 1, "in-flight promotion recovers the match limit");
    return NULL;
}

static void CheckConcurrentLimitRecovery(void)
{
    RegexHandle* re = Compile("^(?:(a|aa)+b|a+)$(?#concurrent)", 0);
    pausePromotion = 1;
    promotionTarget = NULL;
    pthread_t promoter;
    pthread_t reader;
    Check(pthread_create(&promoter, NULL, PromoteOnLongSubject, re) == 0, "start long first call");
    pthread_mutex_lock(&promotionLock);
    while (promotionTarget == NULL) {
        pthread_cond_wait(&promotionSignal, &promotionLock);
    }
    Check(pthread_create(&reader, NULL, MatchDuringPromotion, re) == 0, "start reader during promotion");
    while (!interpreterWaiting) {
        pthread_cond_wait(&promotionSignal, &promotionLock);
    }
    Check(interpreterLimited, "reader starts waiting after its interpreter reaches the limit");
    pausePromotion = 0;
    pthread_cond_broadcast(&promotionSignal);
    pthread_mutex_unlock(&promotionLock);
    Check(pthread_join(promoter, NULL) == 0, "join long first call");
    Check(pthread_join(reader, NULL) == 0, "join reader after promotion");
    CJ_REGEX_FreeCode(re);
    puts("PASS: interpreter reaches its limit during in-flight JIT compilation");
}

static void* MatchAfterStackAllocationFailure(void* code)
{
    int initialJitMatches = atomic_load(&jitMatches);
    failNextStackAllocation = 1;
    Check(MatchOnce(code, "a", 1) == 1 && stackAttempts == 1 && atomic_load(&jitMatches) == initialJitMatches,
        "failed stack allocation permits an interpreter match");
    Check(MatchOnce(code, "a", 1) == 1, "later match succeeds on the same thread");
    Check(stackAttempts == 2 && atomic_load(&jitMatches) == initialJitMatches + 1,
        "later match retries the JIT stack allocation on the same thread");
    Check(MatchOnce(code, "a", 1) == 1 && stackAttempts == 2, "successful allocation is reused");
    return NULL;
}

static void CheckStackAllocationRetry(void)
{
    RegexHandle* re = Compile("^a(?#stack retry)", 0);
    Check(MatchOnce(re, "a", 1) == 1 && MatchOnce(re, "a", 1) == 1, "prepare JIT code for stack retry test");
    pthread_t worker;
    Check(pthread_create(&worker, NULL, MatchAfterStackAllocationFailure, re) == 0, "start stack retry worker");
    Check(pthread_join(worker, NULL) == 0, "join stack retry worker");
    CJ_REGEX_FreeCode(re);
    puts("PASS: a failed stack allocation is retried and the new stack is reused");
}

static void CheckCacheCompileResult(void)
{
    const unsigned char pattern[] = "cache status";
    CompileResult miss, hit, error;
    CJ_REGEX_Compile(pattern, sizeof(pattern) - 1, 0, &miss);
    Check(miss.re != NULL && miss.errorOffset == 0, "uncached success has no error offset");
    CJ_REGEX_Compile(pattern, sizeof(pattern) - 1, 0, &hit);
    Check(hit.re == miss.re, "second compile is a cache hit");
    Check(hit.errorCode == miss.errorCode && hit.errorOffset == miss.errorOffset,
        "cached success preserves the uncached error status");
    Check(hit.errorCode == 0, "compilation success has zero FFI status");
    CJ_REGEX_Compile((const unsigned char*)"(", 1, 0, &error);
    Check(error.re == NULL && error.errorCode == PCRE2_ERROR_MISSING_CLOSING_PARENTHESIS && error.errorOffset == 1,
        "invalid pattern retains its diagnostic");
    CJ_REGEX_FreeCode(hit.re);
    CJ_REGEX_FreeCode(miss.re);
    puts("PASS: compile cache hit, cache miss and invalid-pattern status");
}

int main(int argc, char** argv)
{
    enum { WORKERS = 16 };
    uint32_t jit = 0;
    Check(pcre2_config(PCRE2_CONFIG_JIT, &jit) == 0 && jit == 1, "PCRE2 JIT backend available");
    if (argc > 1 && strcmp(argv[1], "cleanup-only") != 0) {
        if (strcmp(argv[1], "limits") == 0) {
            CheckLimitRecovery();
        } else if (strcmp(argv[1], "concurrent-limits") == 0) {
            CheckConcurrentLimitRecovery();
        } else if (strcmp(argv[1], "stack-retry") == 0) {
            CheckStackAllocationRetry();
        } else if (strcmp(argv[1], "cache-status") == 0) {
            CheckCacheCompileResult();
        } else {
            Check(0, "unknown test case");
        }
        return 0;
    }
    RegexHandle* re = Compile("(?<=:)([0-9]+)", PCRE2_UTF);
    if (argc == 1) {
        CheckConcurrentPromotion(re);
        CheckOneShotAndFallback();
        CheckCacheEviction();
        CheckLimitRecovery();
        CheckConcurrentLimitRecovery();
        CheckStackAllocationRetry();
        CheckCacheCompileResult();
    } else {
        Check(MatchOnce(re, ":42", 3) == 2 && MatchOnce(re, ":42", 3) == 2, "warm up shared pattern");
    }

    int initialContexts = atomic_load(&contextsCreated);
    int initialStacks = atomic_load(&stacksCreated);
    int initialContextFrees = atomic_load(&contextsFreed);
    int initialStackFrees = atomic_load(&stacksFreed);
    pthread_t threads[WORKERS];
    for (int i = 0; i < WORKERS; ++i) {
        Check(pthread_create(&threads[i], NULL, MatchOnWorker, re) == 0, "start worker");
    }
    for (int i = 0; i < WORKERS; ++i) {
        Check(pthread_join(threads[i], NULL) == 0, "join worker");
    }
    Check(atomic_load(&contextsCreated) == WORKERS + initialContexts, "one context per participating thread");
    Check(atomic_load(&stacksCreated) == WORKERS + initialStacks, "one stack per participating thread");
    Check(atomic_load(&contextsFreed) == WORKERS + initialContextFrees, "every worker context freed at thread exit");
    Check(atomic_load(&stacksFreed) == WORKERS + initialStackFrees, "every worker stack freed at thread exit");
    CJ_REGEX_FreeCode(re);
    printf("PASS: PCRE2_CONFIG_JIT=%u, %d worker contexts and JIT stacks freed at thread exit\n", jit, WORKERS);
    return 0;
}
