// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Runs the product AArch64 stubs against fake runtime callbacks and checks the
// AAPCS64 contract: x19-x29, d8-d15 and sp survive, results and stack arguments
// arrive intact. One case per process, because a broken stub may never return.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t u64;
#ifndef PFX
#define PFX "" // "_" for the Darwin stubs
#endif
#define SYM(name) __asm__(PFX #name)

extern void ApplyStub(void) SYM(ApplyCangjieMethodStub);
extern void N2CStub(void) SYM(CJ_MCC_N2CStub);
extern void ExclusiveStub(void) SYM(ExecuteExclusiveCangjieStub);
#ifdef HAVE_I2N
extern void I2NStub(void) SYM(CJ_MCC_I2NStub);
#endif

struct Call {
    u64 x[6];                // 0
    void (*fn)(void);        // 48
    u64 pushBytes;           // 56
    const u64* push;         // 64
    u64 saved[10];           // 72: x19-x28 after the call
    u64 fp, sp;              // 152
    u64 ret[4], x8;          // 168
    u64 fret[4];             // 208
    u64 dsaved[8];           // 240: d8-d15 after the call
};
struct Call* g_call;
u64 g_fp;
u64 g_x28, g_firstStackArg, g_lastStackArg, g_stackBytes, g_closureArg;
void CallStub(struct Call* call);
void Callee(void);
void CalleeWithForeignX19(void);

__asm__(
"    .text\n    .p2align 2\n    .globl CallStub\nCallStub:\n"
"    stp x29, x30, [sp, #-176]!\n    mov x29, sp\n"
"    stp x19, x20, [sp, #16]\n    stp x21, x22, [sp, #32]\n    stp x23, x24, [sp, #48]\n"
"    stp x25, x26, [sp, #64]\n    stp x27, x28, [sp, #80]\n"
"    stp d8, d9, [sp, #96]\n    stp d10, d11, [sp, #112]\n    stp d12, d13, [sp, #128]\n    stp d14, d15, [sp, #144]\n"
"    adrp x9, g_fp\n    str x29, [x9, :lo12:g_fp]\n    mov x9, x0\n"
"    ldp x10, x11, [x9, #56]\n    add x12, x11, x10\n"
"1:  cmp x12, x11\n    b.ls 2f\n    ldp x13, x14, [x12, #-16]!\n    stp x13, x14, [sp, #-16]!\n    b 1b\n2:\n"
"    mov x19, #0x1900\n    mov x20, #0x2000\n    mov x21, #0x2100\n    mov x22, #0x2200\n    mov x23, #0x2300\n"
"    mov x24, #0x2400\n    mov x25, #0x2500\n    mov x26, #0x2600\n    mov x27, #0x2700\n    mov x28, #0x2800\n"
"    fmov d8, x19\n    fmov d9, x20\n    fmov d10, x21\n    fmov d11, x22\n"
"    fmov d12, x23\n    fmov d13, x24\n    fmov d14, x25\n    fmov d15, x26\n"
"    ldr x16, [x9, #48]\n    ldp x0, x1, [x9]\n    ldp x2, x3, [x9, #16]\n    ldp x4, x5, [x9, #32]\n"
"    blr x16\n"
"    adrp x16, g_call\n    ldr x16, [x16, :lo12:g_call]\n"
"    stp x19, x20, [x16, #72]\n    stp x21, x22, [x16, #88]\n    stp x23, x24, [x16, #104]\n"
"    stp x25, x26, [x16, #120]\n    stp x27, x28, [x16, #136]\n    mov x17, sp\n    stp x29, x17, [x16, #152]\n"
"    stp x0, x1, [x16, #168]\n    stp x2, x3, [x16, #184]\n    str x8, [x16, #200]\n"
"    stp d0, d1, [x16, #208]\n    stp d2, d3, [x16, #224]\n"
"    stp d8, d9, [x16, #240]\n    stp d10, d11, [x16, #256]\n    stp d12, d13, [x16, #272]\n    stp d14, d15, [x16, #288]\n"
"    adrp x16, g_fp\n    ldr x29, [x16, :lo12:g_fp]\n    mov sp, x29\n"
"    ldp x19, x20, [sp, #16]\n    ldp x21, x22, [sp, #32]\n    ldp x23, x24, [sp, #48]\n"
"    ldp x25, x26, [sp, #64]\n    ldp x27, x28, [sp, #80]\n"
"    ldp d8, d9, [sp, #96]\n    ldp d10, d11, [sp, #112]\n    ldp d12, d13, [sp, #128]\n    ldp d14, d15, [sp, #144]\n"
"    ldp x29, x30, [sp], #176\n    ret\n"
// An exception resumed in the stub restores x19 from the callee's frame, so it
// no longer holds the stub's outgoing argument size. Zero leaves sp lowered.
"    .globl CalleeWithForeignX19\nCalleeWithForeignX19:\n    mov x19, #0\n"
"    .globl Callee\nCallee:\n"
"    adrp x9, g_x28\n    str x28, [x9, :lo12:g_x28]\n    adrp x9, g_closureArg\n    str x1, [x9, :lo12:g_closureArg]\n"
"    adrp x9, g_stackBytes\n    ldr x10, [x9, :lo12:g_stackBytes]\n    cbz x10, 3f\n"
"    ldr x11, [sp]\n    adrp x9, g_firstStackArg\n    str x11, [x9, :lo12:g_firstStackArg]\n"
"    add x10, sp, x10\n    ldr x11, [x10, #-8]\n    adrp x9, g_lastStackArg\n    str x11, [x9, :lo12:g_lastStackArg]\n"
"3:  mov x0, #0xa0\n    mov x1, #0xa1\n    mov x2, #0xa2\n    mov x3, #0xa3\n    mov x8, #0xa8\n"
"    mov x9, #0xd0d0\n    fmov d0, x9\n    mov x9, #0xd1d1\n    fmov d1, x9\n"
"    mov x9, #0xd2d2\n    fmov d2, x9\n    mov x9, #0xd3d3\n    fmov d3, x9\n    ret\n");

static int g_failed;
static void Expect(const char* what, u64 actual, u64 expected)
{
    if (actual != expected) {
        printf("  %s: got 0x%llx, want 0x%llx\n", what, (unsigned long long)actual, (unsigned long long)expected);
        g_failed = 1;
    }
}

// Fakes. The slot writes match N2CFrame::GetSlotData(fa): {pc, fa, int status} at fa + 16.
static u64 g_enterResult;
static int g_leaveNative, g_deletedContext;
static char g_threadData[64];
void SaveTop(u64* fa) SYM(MRT_SaveTopManagedContextToN2CStub);
void SaveTop(u64* fa) { fa[2] = 0x5afe0010; fa[3] = 0x5afe0018; *(uint32_t*)&fa[4] = 0x5afe0020; }
void RestoreTop(u64* fa) SYM(MRT_RestoreTopManagedContextFromN2CStub);
void RestoreTop(u64* fa)
{
    Expect("slot pc", fa[2], 0x5afe0010);
    Expect("slot fa", fa[3], 0x5afe0018);
    Expect("slot status", (uint32_t)fa[4], 0x5afe0020);
}
u64 EnterSafe(int updateContext) SYM(MRT_EnterSaferegion);
u64 EnterSafe(int updateContext) { (void)updateContext; return g_enterResult; }
u64 LeaveSafe(void) SYM(MRT_LeaveSaferegion);
u64 LeaveSafe(void) { return 0; }
u64 LeaveNative(void) SYM(MRT_LeaveNative);
u64 LeaveNative(void) { ++g_leaveNative; return 1; }
void* ThreadData(void) SYM(MRT_GetThreadLocalData);
void* ThreadData(void) { return g_threadData; }
u64 NewForeign(void) SYM(MRT_NewForeignCJThread);
u64 NewForeign(void) { return 0; }
u64 EndForeign(void) SYM(MRT_EndForeignCJThread);
u64 EndForeign(void) { return 0; }
void SetStackGrow(int enable) SYM(MRT_SetStackGrow);
void SetStackGrow(int enable) { (void)enable; }
void SaveC2N(void* pc, void* fa, void* data) SYM(MRT_SaveC2NContext);
void SaveC2N(void* pc, void* fa, void* data) { (void)pc; (void)fa; Expect("C2N thread data", (u64)data, (u64)g_threadData); }
void DeleteC2N(void* data) SYM(MRT_DeleteC2NContext);
void DeleteC2N(void* data) { ++g_deletedContext; Expect("deleted C2N thread data", (u64)data, (u64)g_threadData); }
void ThrowPending(void* data) SYM(MRT_ThrowPendingException);
void ThrowPending(void* data) { (void)data; }

static void Run(struct Call* call, u64 popped)
{
    static const char* const names[] = {"x19", "x20", "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28"};
    static const u64 sentinels[] = {0x1900, 0x2000, 0x2100, 0x2200, 0x2300, 0x2400, 0x2500, 0x2600, 0x2700, 0x2800};
    static const char* const dnames[] = {"d8", "d9", "d10", "d11", "d12", "d13", "d14", "d15"};
    g_call = call;
    CallStub(call);
    for (int i = 0; i < 10; ++i) { Expect(names[i], call->saved[i], sentinels[i]); }
    for (int i = 0; i < 8; ++i) { Expect(dnames[i], call->dsaved[i], sentinels[i]); }
    Expect("x29", call->fp, g_fp);
    Expect("sp", call->sp, g_fp - call->pushBytes + popped);
}
static void ExpectResults(const struct Call* call, int all)
{
    Expect("return x0", call->ret[0], 0xa0);
    if (!all) { return; }
    for (int i = 1; i < 4; ++i) { Expect("return x1-x3", call->ret[i], 0xa0 + i); }
    Expect("return x8", call->x8, 0xa8);
    for (int i = 0; i < 4; ++i) { Expect("return d0-d3", call->fret[i], 0xd0d0 + 0x101 * i); }
}
static void ExpectStackArgs(const u64* args, u64 bytes)
{
    if (bytes != 0) {
        Expect("first stack arg", g_firstStackArg, args[0]);
        Expect("last stack arg", g_lastStackArg, args[bytes / 8 - 1]);
    }
}

int main(int argc, char** argv)
{
    static u64 words[512];
    if (argc != 3) { return 64; }
    const char* test = argv[1];
    const u64 arg = strtoull(argv[2], NULL, 0);
    struct Call call;
    memset(&call, 0, sizeof(call));
    for (int i = 0; i < 512; ++i) { words[i] = 0x77000000 + i; }
    setvbuf(stdout, NULL, _IONBF, 0);
    if (strcmp(test, "apply") == 0) { // arg = stackSize
        g_stackBytes = arg;
        call = (struct Call){.x = {(u64)words, arg, (u64)Callee, (u64)g_threadData, 0}, .fn = ApplyStub};
        Run(&call, 0);
        ExpectResults(&call, 1);
        ExpectStackArgs(words + 16, arg);
        Expect("callee x28", g_x28, (u64)g_threadData);
    } else if (strcmp(test, "n2c") == 0 || strcmp(test, "n2c-resumed") == 0) { // arg = cpStackSize
        g_stackBytes = arg;
        words[0] = test[3] == 0 ? (u64)Callee : (u64)CalleeWithForeignX19;
        words[1] = arg;
        call = (struct Call){.fn = N2CStub, .pushBytes = 16 + arg, .push = words};
        Run(&call, 16);
        ExpectResults(&call, 1);
        ExpectStackArgs(words + 2, arg);
    } else if (strcmp(test, "exclusive") == 0) {
        u64 closure[2] = {0, (u64)Callee};
        call = (struct Call){.x = {(u64)words, 0, (u64)closure, (u64)g_threadData, (u64)&words[8]}, .fn = ExclusiveStub};
        Run(&call, 0);
        ExpectResults(&call, 0);
        Expect("callee x28", g_x28, (u64)g_threadData);
        Expect("closure argument", g_closureArg, (u64)words);
#ifdef HAVE_I2N
    } else if (strcmp(test, "i2n") == 0) { // arg = MRT_EnterSaferegion result
        // Only the low byte of a bool result is defined, so dirty the rest.
        g_enterResult = 0xabcdef00 | arg;
        call = (struct Call){.x = {0, 0, 0, 0, (u64)Callee, (u64)g_threadData}, .fn = I2NStub};
        Run(&call, 0);
        ExpectResults(&call, 1);
        Expect("MRT_LeaveNative calls", g_leaveNative, arg);
        Expect("MRT_DeleteC2NContext calls", g_deletedContext, 1);
#endif
    } else {
        return 64;
    }
    return g_failed;
}
