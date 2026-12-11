/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 */

/* Link the regex FFI object with PCRE2 and the four GNU --wrap symbols below. */
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

typedef struct {
    pcre2_code* re;
    int errorCode;
    PCRE2_SIZE errorOffset;
} CompileResult;

void CJ_REGEX_Compile(const unsigned char*, uint32_t, CompileResult*);
int64_t CJ_REGEX_Match(const pcre2_code*, const unsigned char*, PCRE2_SIZE, PCRE2_SIZE, pcre2_match_data*);

static atomic_int contextsCreated;
static atomic_int contextsFreed;
static atomic_int stacksCreated;
static atomic_int stacksFreed;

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

static void Check(int condition, const char* message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(1);
    }
}

static void* MatchOnWorker(void* code)
{
    pcre2_code* re = code;
    pcre2_match_data* data = pcre2_match_data_create_from_pattern(re, NULL);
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

int main(int argc, char** argv)
{
    enum { WORKERS = 16 };
    int cleanupOnly = argc > 1;

    uint32_t jit = 0;
    Check(pcre2_config(PCRE2_CONFIG_JIT, &jit) == 0 && jit == 1, "PCRE2 JIT backend available");
    CompileResult result;
    CJ_REGEX_Compile((const unsigned char*)"(?<=:)([0-9]+)", PCRE2_UTF, &result);
    Check(result.re != NULL, "compile into caller storage");
    if (!cleanupOnly) {
        PCRE2_SIZE size = 0;
        Check(pcre2_pattern_info(result.re, PCRE2_INFO_JITSIZE, &size) == 0 && size > 0, "JIT code generated");
        CompileResult fallback;
        CJ_REGEX_Compile((const unsigned char*)"(*UTF)\\C", 0, &fallback);
        Check(fallback.re != NULL, "compile interpreter-only UTF pattern");
        Check(pcre2_pattern_info(fallback.re, PCRE2_INFO_JITSIZE, &size) == 0 && size == 0,
            "unsupported JIT pattern uses the interpreter");
        pcre2_match_data* data = pcre2_match_data_create_from_pattern(fallback.re, NULL);
        Check(data != NULL, "fallback match data allocation");
        Check(CJ_REGEX_Match(fallback.re, (const unsigned char*)"x", 1, 0, data) == 1,
            "fallback pattern still matches");
        pcre2_match_data_free(data);
        pcre2_code_free(fallback.re);
        int contexts = atomic_load(&contextsCreated);
        int stacks = atomic_load(&stacksCreated);
        Check(contexts == 1 && stacks == 1, "main thread owns one context and stack");
    }
    int mainContext = atomic_load(&contextsCreated);
    int mainStack = atomic_load(&stacksCreated);
    pthread_t threads[WORKERS];
    for (int i = 0; i < WORKERS; ++i) {
        Check(pthread_create(&threads[i], NULL, MatchOnWorker, result.re) == 0, "start worker");
    }
    for (int i = 0; i < WORKERS; ++i) {
        Check(pthread_join(threads[i], NULL) == 0, "join worker");
    }
    Check(atomic_load(&contextsCreated) == WORKERS + mainContext, "one context per participating thread");
    Check(atomic_load(&stacksCreated) == WORKERS + mainStack, "one stack per participating thread");
    Check(atomic_load(&contextsFreed) == WORKERS, "every worker context freed at thread exit");
    Check(atomic_load(&stacksFreed) == WORKERS, "every worker stack freed at thread exit");
    pcre2_code_free(result.re);
    printf("PASS: %d worker contexts and JIT stacks freed at thread exit\n", WORKERS);
    (void)argv;
    return 0;
}
