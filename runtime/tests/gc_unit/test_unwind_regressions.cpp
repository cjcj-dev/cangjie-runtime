// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Product regressions for hunt-stackmap BUG 1/3/4. Each case calls the shipped
// function. Before the matching commit the case either OOB-reads, overlaps
// sprintf_s dest/%s, or leaves fallback pc/line uninitialized.

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#if defined(__linux__)
#include <dlfcn.h>
#include <execinfo.h>
#endif

#include "CangjieRuntime.h"
#include "Common/StackType.h"
#include "Exception/Exception.h"
#include "ObjectModel/MFuncdesc.h"
#include "UnwindStack/GcStackInfo.h"
#include "UnwindStack/StackInfo.h"
#include "gc_unittest.hpp"
#include "stack_map_config_scope.hpp"
#include "securec.h"

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {

#if defined(__linux__)
size_t overlappingSprintfCallCount = 0;
size_t signalFrameSprintfCallCount = 0;

bool FirstStringArgumentOverlapsDestination(char* dest, size_t destMax, const char* format, va_list args)
{
    if (dest == nullptr || format == nullptr || format[0] != '%' || format[1] != 's') {
        return false;
    }
    va_list inspect;
    va_copy(inspect, args);
    const char* firstString = va_arg(inspect, const char*);
    va_end(inspect);
    uintptr_t destAddress = reinterpret_cast<uintptr_t>(dest);
    uintptr_t sourceAddress = reinterpret_cast<uintptr_t>(firstString);
    return sourceAddress >= destAddress && sourceAddress - destAddress < destMax;
}

bool CalledBySignalFramePrint()
{
    void* frames[6] {};
    int count = backtrace(frames, 6);
    for (int i = 1; i < count; ++i) {
        Dl_info callerInfo {};
        if (dladdr(frames[i], &callerInfo) != 0 && callerInfo.dli_sname != nullptr &&
            std::strcmp(callerInfo.dli_sname, "_ZNK12MapleRuntime19SigHandlerFrameinfo14PrintFrameInfoEj") == 0) {
            return true;
        }
    }
    return false;
}
#endif

struct FakeFuncDescLayout {
    int32_t stackMapOff;
    uint32_t codeSize;
    uint32_t name;
    uint32_t directory;
    uint32_t filename;
    uint32_t dictOffsets;
    int32_t ehTableOff;
    char empty;
    int8_t formatByte;
    uint8_t stackmap[64];
};

void InitEmptyFuncDesc(FakeFuncDescLayout* blob)
{
    std::memset(blob, 0, sizeof(*blob));
    blob->name = static_cast<uint32_t>(offsetof(FakeFuncDescLayout, empty));
    blob->directory = static_cast<uint32_t>(offsetof(FakeFuncDescLayout, empty));
    blob->filename = static_cast<uint32_t>(offsetof(FakeFuncDescLayout, empty));
    blob->dictOffsets = static_cast<uint32_t>(offsetof(FakeFuncDescLayout, formatByte) + 1);
    blob->stackMapOff = static_cast<int32_t>(offsetof(FakeFuncDescLayout, stackmap));
}

} // namespace

// Interpose libc vsnprintf and fortified __vsnprintf_chk (underlying our
// header-only sprintf_s/vsprintf_s) without changing their result. The counter
// makes the former overlapping dest/first-%s call shape a direct,
// implementation-independent assertion in both Debug and Release builds.
#if defined(__linux__)
namespace {
void RecordSignalFrameVsnprintf(char* dest, size_t destMax, const char* format, va_list args)
{
    static thread_local bool inInterposer = false;
    if (inInterposer) {
        return;
    }
    inInterposer = true;
    if (CalledBySignalFramePrint()) {
        ++signalFrameSprintfCallCount;
        if (FirstStringArgumentOverlapsDestination(dest, destMax, format, args)) {
            ++overlappingSprintfCallCount;
        }
    }
    inInterposer = false;
}
} // namespace

// Emit the dynamic linker symbol `vsnprintf` via an asm label so the interposer
// compiles cleanly under Release `-O2 -D_FORTIFY_SOURCE=2`, where glibc's
// `<bits/stdio2.h>` declares `vsnprintf` as `extern __always_inline`.
extern "C" __attribute__((used, visibility("default"))) int CjTestVsnprintfInterpose(
    char* dest, size_t destMax, const char* format, va_list args) __asm__("vsnprintf");
extern "C" int CjTestVsnprintfInterpose(char* dest, size_t destMax, const char* format, va_list args)
{
    using VsnprintfFn = int (*)(char*, size_t, const char*, va_list);
    static VsnprintfFn realVsnprintf = reinterpret_cast<VsnprintfFn>(dlsym(RTLD_NEXT, "vsnprintf"));
    RecordSignalFrameVsnprintf(dest, destMax, format, args);
    return realVsnprintf(dest, destMax, format, args);
}

extern "C" int __vsnprintf_chk(char* dest, size_t destMax, int flag, size_t slen, const char* format, va_list args)
{
    using VsnprintfChkFn = int (*)(char*, size_t, int, size_t, const char*, va_list);
    static VsnprintfChkFn realVsnprintfChk = reinterpret_cast<VsnprintfChkFn>(dlsym(RTLD_NEXT, "__vsnprintf_chk"));
    RecordSignalFrameVsnprintf(dest, destMax, format, args);
    return realVsnprintfChk(dest, destMax, flag, slen, format, args);
}
#endif

// BUG 1: 3n+1 SOF flag must not be decoded as a frame (StackInfo.cpp).
// Pre-fix walked i=3 and read liteFrameInfos[4], [5].
GC_TEST(UnwindRegress, SofFoldFlagIsNotAFrame)
{
    const GcUnit::StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_OFF);
    FakeFuncDescLayout blob;
    InitEmptyFuncDesc(&blob);
    std::vector<uint64_t> lite;
    lite.push_back(0x1000);
    lite.push_back(0x1000);
    lite.push_back(reinterpret_cast<uint64_t>(&blob));
    lite.push_back(static_cast<uint64_t>(SofStackFlag::BOTTOM_FOLDED));
    GC_EXPECT_EQ(lite.size() % 3, 1u);

    std::vector<StackTraceElement> trace;
    StackInfo::GetStackTraceByLiteFrameInfos(lite, trace);
    GC_EXPECT_EQ(trace.size(), 1u);
}

// BUG 3: pre-fix PrintFrameInfo passed its destination as the first %s source.
// Count that product call shape directly; securec versions differ on whether
// they reject it, so a securec return value is not a product regression test.
GC_TEST(UnwindRegress, SignalFrameAppendDoesNotOverlap)
{
#if defined(__linux__)
    overlappingSprintfCallCount = 0;
    signalFrameSprintfCallCount = 0;
#endif
    SigHandlerFrameinfo frame;
    frame.mFrame.SetIP(reinterpret_cast<const uint32_t*>(
        static_cast<int (*)(char*, size_t, const char*, va_list)>(&std::vsnprintf)));
    frame.SetFrameType(FrameType::NATIVE);
    frame.PrintFrameInfo(0);
#if defined(__linux__)
    std::printf("SIGNAL_FRAME_DIRECT_SPRINTF_CALLS=%zu SIGNAL_FRAME_OVERLAPPING_SPRINTF_CALLS=%zu\n",
                signalFrameSprintfCallCount, overlappingSprintfCallCount);
    GC_EXPECT_NE(signalFrameSprintfCallCount, 0u);
    GC_EXPECT_EQ(overlappingSprintfCallCount, 0u);
#endif
}

// BUG 3 after-fix: native signal-frame print appends without overlap and does not abort.
GC_TEST(UnwindRegress, SignalFramePrintDoesNotAbort)
{
    SigHandlerFrameinfo frame;
    frame.mFrame.SetIP(reinterpret_cast<const uint32_t*>(
        static_cast<int (*)(char*, size_t, const char*, va_list)>(&std::vsnprintf)));
    frame.SetFrameType(FrameType::NATIVE);
    frame.PrintFrameInfo(0);
}

// BUG 4: fallback must write pc/line 0, not leave caller sentinels.
// Pre-fix left 0xA5A5A5A5 in both slots.
GC_TEST(UnwindRegress, FallbackZeroesPcAndLine)
{
    UnwindContext ctx;
    CJThreadStackInfo planted(&ctx, 256);
    FrameInfo emptyNative;
    emptyNative.SetFrameType(FrameType::NATIVE);
    planted.GetStack().push_back(emptyNative);

    uint32_t pcs[TRACE_STACK_MAX_DEPTH];
    uint32_t lines[TRACE_STACK_MAX_DEPTH];
    char* funcs[TRACE_STACK_MAX_DEPTH];
    char* files[TRACE_STACK_MAX_DEPTH];
    std::memset(pcs, 0xA5, sizeof(pcs));
    std::memset(lines, 0xA5, sizeof(lines));
    std::memset(funcs, 0, sizeof(funcs));
    std::memset(files, 0, sizeof(files));

    planted.GetInfoFromStackTrace(pcs, funcs, files, lines);
    GC_EXPECT_EQ(planted.GetRealStackSize(), 1);
    GC_EXPECT_EQ(pcs[0], 0u);
    GC_EXPECT_EQ(lines[0], 0u);
    GC_EXPECT_TRUE(funcs[0] != nullptr && std::strcmp(funcs[0], "?") == 0);
    GC_EXPECT_TRUE(files[0] != nullptr && std::strcmp(files[0], "unknown") == 0);
    std::free(funcs[0]);
    std::free(files[0]);
}

#ifdef _WIN64
#include "UnwindWin.h"
#include "../windows_exception_markers.h"
namespace MapleRuntime { bool IsWindowsExceptionReturnBoundary(const MachineFrame&); }
namespace {
// These native frame consumers do not require an initialized managed Runtime.
// Read the loaded product's real PE tables through its normal module manager.
struct WindowsModules {
    WinModuleManager value;
    WindowsModules() { value.Init(); }
    ~WindowsModules() { value.Fini(); }
};
struct WindowsReturnCase { const uintptr_t* pc; FrameType type; bool full; };
const WindowsReturnCase windowsReturns[] = {
    {&windowsC2NLeaveReturn, FrameType::C2N_STUB, false},
    {&windowsC2NOverflowReturn, FrameType::C2N_STUB, false},
    {&windowsC2NBodyEnd, FrameType::C2N_STUB, false},
    {&windowsC2NFailureEnd, FrameType::C2N_STUB, false},
    {&windowsStackGrowBodyEnd, FrameType::STACKGROW, true},
    {&windowsSafepointBodyEnd, FrameType::SAFEPOINT, true},
    {&windowsReturnSafepointBodyEnd, FrameType::RETURN_SAFEPOINT, true},
    {&windowsExclusiveBodyEnd, FrameType::EXSLUSIVE, false},
    {&windowsStackOverflowBodyEnd, FrameType::C2R_STUB, false},
};
}
GC_TEST(UnwindRegress, WindowsExceptionBoundaryRealReturns)
{
    // Explicit IAT imports supply the linked DLL's CALL sites, not EXE thunks.
    // No replacement PC is supplied to the classifier or PE metadata lookup.
    FrameAddress anchor{};
    FrameAddress nativeCallee{};
    nativeCallee.callerFrameAddress = &anchor;
    WindowsModules modules;
    for (const auto& test : windowsReturns) {
        UnwindContext context;
        context.frameInfo.mFrame.SetFA(&anchor);
        context.frameInfo.mFrame.SetIP(reinterpret_cast<const uint32_t*>(test.pc));
        StackFrameStream stream(&context);
        stream.AnalyseAndSetFrameType(context);
        GC_EXPECT_EQ(context.frameInfo.GetFrameType(), test.type);
        GC_EXPECT_TRUE(IsWindowsExceptionReturnBoundary(context.frameInfo.mFrame));
        GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(context.frameInfo.mFrame.GetIP()),
                     reinterpret_cast<uintptr_t>(test.pc));
        nativeCallee.returnAddress = reinterpret_cast<const uint32_t*>(test.pc);
        MachineFrame native(&nativeCallee, nullptr);
        UnwindContextStatus status = UnwindContextStatus::RELIABLE;
        const auto caller = GetCallerFrameInfo(modules.value, native, status);
        GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(caller.mFrame.GetFA()), reinterpret_cast<uintptr_t>(&anchor));
        GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(caller.mFrame.GetIP()),
                     reinterpret_cast<uintptr_t>(nativeCallee.returnAddress));
    }
    MachineFrame outside(&anchor, reinterpret_cast<const uint32_t*>(&windowsC2NBodyStart));
    GC_EXPECT_FALSE(outside.IsC2NStubFrame());
}
GC_TEST(UnwindRegress, WindowsExceptionSaveSlots)
{
    alignas(16) uintptr_t storage[64]{};
    auto* anchor = reinterpret_cast<FrameAddress*>(storage + 60);
    const Register::RegisterId nv[] = {Register::R15, Register::R14, Register::R13, Register::R12,
        Register::RDI, Register::RSI, Register::RBX};
    const Register::RegisterId all[] = {Register::RAX, Register::RBX, Register::RCX, Register::RDX,
        Register::RDI, Register::RSI, Register::R8, Register::R9, Register::R10, Register::R11,
        Register::R12, Register::R13, Register::R14, Register::R15};
    for (const auto& test : windowsReturns) {
        UnwindContext context;
        context.frameInfo.mFrame.SetFA(anchor);
        context.frameInfo.mFrame.SetIP(reinterpret_cast<const uint32_t*>(test.pc));
        StackFrameStream classifier(&context);
        classifier.AnalyseAndSetFrameType(context);
        std::vector<FrameInfo> frames{context.frameInfo};
        StackFrameStream stream(frames);
        stream.Start(); stream.Next();
        const auto& map = stream.RegisterMap();
        const auto* registers = test.full ? all : nv;
        const unsigned count = test.full ? 14 : 7;
        for (unsigned i = 0; i < count; ++i) {
            GC_EXPECT_TRUE(map.isRecorded[registers[i]]);
            GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(map.addrMap[registers[i]]),
                         reinterpret_cast<uintptr_t>(anchor) - 8 * (i + 1));
        }
        GC_EXPECT_EQ(map.allRegistersSaved, test.full && test.type != FrameType::RETURN_SAFEPOINT);
        if (test.full) for (unsigned i = 0; i < 16; ++i) {
            GC_EXPECT_TRUE(map.isRecorded[Register::XMM0 + i]);
            GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(map.addrMap[Register::XMM0 + i]),
                         reinterpret_cast<uintptr_t>(anchor) - 128 - 16 * i);
        }
    }
}
GC_TEST(UnwindRegress, WindowsC2NPrivateCallerSP)
{
    FrameAddress anchor{};
    WindowsModules modules;
    for (const auto& test : windowsReturns) {
        MachineFrame frame(&anchor, reinterpret_cast<const uint32_t*>(test.pc));
        GC_EXPECT_EQ(GetCallerRsp(modules.value, frame), reinterpret_cast<uintptr_t>(&anchor) +
                     sizeof(FrameAddress) + (test.type == FrameType::C2N_STUB ? 16 : 0));
    }
}

GC_TEST(UnwindRegress, WindowsN2CStubJumpResetsUwCtxStatus)
{
    struct {
        N2CSlotData slot;
        FrameAddress fa;
    } n2cFrame{};
    FrameAddress savedC2NFA{};
    uint32_t savedC2NPC = 0;
    for (UnwindContextStatus slotStatus :
         {UnwindContextStatus::RISKY, UnwindContextStatus::SIGNAL_STATUS, UnwindContextStatus::UNKNOWN}) {
        n2cFrame.slot.fa = &savedC2NFA;
        n2cFrame.slot.pc = &savedC2NPC;
        n2cFrame.slot.status = slotStatus;
        UnwindContext n2cCtx;
        n2cCtx.frameInfo.SetFrameType(FrameType::N2C_STUB);
        n2cCtx.frameInfo.mFrame.SetFA(&n2cFrame.fa);
        UnwindContext caller;
        UnwindContextStatus uwCtxStatus = UnwindContextStatus::RISKY;
        GC_EXPECT_TRUE(n2cCtx.UnwindToCallerContext(caller, uwCtxStatus));
        GC_EXPECT_EQ(caller.frameInfo.mFrame.GetFA(), &savedC2NFA);
        GC_EXPECT_EQ(caller.frameInfo.mFrame.GetIP(), &savedC2NPC);
        GC_EXPECT_EQ(caller.GetUnwindContextStatus(), UnwindContextStatus::RELIABLE);
        GC_EXPECT_EQ(uwCtxStatus, UnwindContextStatus::RELIABLE);
    }
}
#endif
