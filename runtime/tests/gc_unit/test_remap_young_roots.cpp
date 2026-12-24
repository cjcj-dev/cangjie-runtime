// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Phase 8: ZGenerationOld::remap_young_roots (zGeneration.cpp:1503-1508).
// Remap space is four one-hots; a flip is xor, so a colour published at N is
// load-good again at N+2 unless roots are remapped between young flips.

#include "Common/Aarch64StubLayout.h"
#include "Common/X86StubLayout.h"
#include "Heap/z/zStackWatermark.hpp"
#include "gc_unittest.hpp"
#include "gc_managed_code_fixture.hpp"
#include "Mutator/ThreadLocal.h"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Loader/ElfUnloadQuiescence.h"
#include "ObjectModel/MFuncdesc.inline.h"
#include "CangjieRuntime.h"

#include <cstdint>
#include <cstring>
#if defined(__linux__)
#include <csignal>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include "Mutator/MutatorManager.h"

extern "C" void HandleReturnSafepoint(MapleRuntime::ThreadLocalData* tlData);
extern "C" uint32_t unwindPCForReturnSafepointHandlerStub;

namespace {
using namespace MapleRuntime;

class HandshakeRuntime final : public Runtime {
public:
    HandshakeRuntime()
    {
        runtime = this;
        mutatorManager = &manager;
        manager.RegisterMarkFlushThread(ThreadLocal::GetThreadLocalData());
    }
    ~HandshakeRuntime() override
    {
        manager.UnregisterMarkFlushThread(ThreadLocal::GetThreadLocalData());
        runtime = nullptr;
    }
    RuntimeParam GetRuntimeParam() const override { return {}; }
    void SetGCThreshold(uint64_t) override {}
private:
    MutatorManager manager;
};


struct EmptyFuncDesc {
    uint32_t* pc; // synthetic managed start PC (GcUnitManagedCode::LinkSyntheticManagedCode)
    int32_t stackMapOffset;
    uint32_t rest[6];
    uint32_t returnPollFlag;
    uint8_t bits[32];
};

struct ReturnFuncDesc {
    uint32_t* pc; // synthetic managed start PC (GcUnitManagedCode::LinkSyntheticManagedCode)
    int32_t stackMapOffset;
    uint32_t rest[6];
    uint32_t returnPollFlag;
    uint8_t bits[256];
};

struct ChainNode {
    FrameAddress fa;
};

EmptyFuncDesc gEmptyDesc;
ReturnFuncDesc gReturnDesc;
bool gImagesReady = false;

void EnsureImages()
{
    if (gImagesReady) {
        return;
    }
    std::memset(&gEmptyDesc, 0, sizeof(gEmptyDesc));
    gEmptyDesc.returnPollFlag = 1; // This fixture models return-barrier frames.
    gEmptyDesc.stackMapOffset = static_cast<int32_t>(reinterpret_cast<char*>(gEmptyDesc.bits) -
        reinterpret_cast<char*>(&gEmptyDesc.stackMapOffset));
    {
        size_t emptyBit = 0;
        auto emptyPut = [&](uint32_t value, unsigned width) {
            for (unsigned i = 0; i < width; ++i, ++emptyBit) {
                gEmptyDesc.bits[emptyBit / 8] |= static_cast<uint8_t>(((value >> i) & 1u) << (emptyBit % 8));
            }
        };
        auto emptyVar = [&](uint32_t value) {
            if (value <= 11) {
                emptyPut(value, 4);
            } else {
                emptyPut(12, 4);
                emptyPut(value, 8);
            }
        };
        // FramePrologue (frameSize=0, slotFormat=0, savedRegBitmap=0) +
        // StackMapTable with 1 empty-root row at PC offset 16 (ManagedFrameIp()).
        emptyVar(0);
        emptyVar(0);
        emptyVar(0);
        emptyVar(1);
        emptyVar(1);
        emptyVar(1);
        emptyVar(1);
        emptyVar(1);
        if (CangjieRuntime::HasStackPointerMap()) {
            emptyVar(0);
            emptyVar(0);
        }
        emptyVar(0);
        emptyPut(16, 32);
        emptyPut(0, 4);
    }
    std::memset(&gReturnDesc, 0, sizeof(gReturnDesc));
    gReturnDesc.stackMapOffset = static_cast<int32_t>(reinterpret_cast<char*>(gReturnDesc.bits) -
        reinterpret_cast<char*>(&gReturnDesc.stackMapOffset));
    size_t bit = 0;
    auto put = [&](uint32_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i, ++bit) {
            gReturnDesc.bits[bit / 8] |= static_cast<uint8_t>(((value >> i) & 1u) << (bit % 8));
        }
    };
    auto var = [&](uint32_t value) {
        if (value <= 11) {
            put(value, 4);
        } else {
            put(12, 4);
            put(value, 8);
        }
    };
    var(0);
    var(0);
    var(0);
    var(2);
    var(4);
    var(1);
    var(1);
    var(1);
    if (CangjieRuntime::HasStackPointerMap()) {
        var(0);
        var(0);
    }
    var(0);
    put(0, 32);
    put(0, 4);
    put(0, 1);
    put(0, 1);
    put(0, 1);
    put(16, 32);
    put(1, 4);
    put(0, 1);
    put(0, 1);
    put(0, 1);
    var(1);
    var(16);
    put(1u, 16);
    var(0);
    var(8);
    var(0);
    var(0);
    var(0);
    var(0);
    gEmptyDesc.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&gEmptyDesc.stackMapOffset);
    gReturnDesc.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&gReturnDesc.stackMapOffset);
    gImagesReady = true;
}

uintptr_t EmptyStartPC()
{
    EnsureImages();
    return reinterpret_cast<uintptr_t>(gEmptyDesc.pc);
}

// Return address inside the synthetic empty function: only PCs published in
// the managed code map are managed frames.
const uint32_t* ManagedFrameIp()
{
    return reinterpret_cast<const uint32_t*>(EmptyStartPC() + 16);
}

void LinkManaged(ChainNode& node, FrameAddress* caller, const uint32_t* ip)
{
    node.fa.callerFrameAddress = caller;
    node.fa.returnAddress = ip;

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
    MachineFrame machine;
    machine.SetFA(&node.fa);
    machine.SetIP(ip);
    FrameInfo frame(machine, FrameType::MANAGED);
    frame.ResolveProcInfo();
    const uintptr_t actualPC = reinterpret_cast<uintptr_t>(frame.GetFuncStartPC());
    std::fprintf(stderr, "MANAGED_FRAME_IDENTITY actual=%zx expected=%zx\n", actualPC, EmptyStartPC());
    GC_EXPECT_EQ(actualPC, EmptyStartPC());
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(frame.GetStartProc()), EmptyStartPC());
    const auto descriptor = frame.GetFuncDesc();
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(descriptor), reinterpret_cast<uintptr_t>(&gEmptyDesc.stackMapOffset));
    GC_EXPECT_TRUE(descriptor->HasReturnPoll());
    std::fprintf(stderr, "MANAGED_FRAME_QUALIFIED start=%zx return_poll=1\n", actualPC);
#endif
}

#if defined(__x86_64__)
uint64_t* StubSlot(FrameAddress* fa, int index)
{
    return reinterpret_cast<uint64_t*>(fa) - 1 - index;
}
constexpr int kReturnSlot = 0;
constexpr int kStartSlot = 9;
constexpr int kSiteSlot = 10;
#elif defined(__aarch64__)
uint64_t* StubSlot(FrameAddress* fa, int index)
{
    return reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(fa) + 16 + static_cast<uintptr_t>(index) * 8);
}
constexpr int kReturnSlot = 0;
constexpr int kSiteSlot = 16;
constexpr int kStartSlot = 17;
#endif

class RewriteReturnRoot : public HandshakeClosure {
public:
    RewriteReturnRoot(BaseObject* from, BaseObject* to)
        : HandshakeClosure("return-root-scope"), from(from), to(to) {}
    void do_thread(Mutator* thread) override
    {
        if (thread == nullptr) {
            return;
        }
        const bool managed = thread->IsManagedContext();
        thread->SetManagedContext(false);
        thread->VisitMutatorRoots([&](RootSlot& slot) {
            if (to_object(safe(slot.LoadPlain())) == from) {
                StorePlain(slot, from_object(to));
                rewritten = true;
            }
        });
        thread->SetManagedContext(managed);
    }
    BaseObject* from;
    BaseObject* to;
    bool rewritten = false;
};

} // namespace

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

// handshake.cpp:317-320,337-340: a pinned identity can retire before a
// queued operation is claimed; completion still releases its requester.
GC_TEST(SafepointHandshakeOrder, DetachedTargetCompletesWithoutExposingRoots)
{
    HandshakeRuntime host;
    Mutator owner;
    class Observe final : public HandshakeClosure {
    public:
        Observe() : HandshakeClosure("K3-detached") {}
        void do_thread(Mutator*) override { invoked = true; }
        bool invoked = false;
    } closure;
    HandshakeOperation operation(&closure, &owner);
    owner.GetHandshakeState().add_operation(&operation);
    const uint32_t saved = *ZPointerStoreGoodMaskLowOrderBitsAddr;
    *ZPointerStoreGoodMaskLowOrderBitsAddr = saved ^ 1;
    owner.SetGCDetached();
    const uint32_t before = owner.GetStackWatermark().PackedState();
    const bool claimed = owner.GetHandshakeState().try_process();
    const bool unchanged = before == owner.GetStackWatermark().PackedState();
    *ZPointerStoreGoodMaskLowOrderBitsAddr = saved;
    std::fprintf(stderr, "K3_DETACHED_ASSERT claimed=%d completed=%d invoked=%d unchanged=%d\n",
                 claimed, operation.is_completed(), closure.invoked, unchanged);
    GC_EXPECT_TRUE(claimed && operation.is_completed() && !closure.invoked && unchanged);
}

// No-frame threads still pass through the product head-processing entry.
GC_TEST(StackWatermark, PackedEpochDoneIsIdempotent)
{
    Mutator owner;
    auto& watermark = owner.GetStackWatermark();
    uint32_t* epoch = ZPointerStoreGoodMaskLowOrderBitsAddr;
    const uint32_t saved = *epoch;
    struct Restore { uint32_t* p; uint32_t value; ~Restore() { *p = value; } } restore { epoch, saved };
    *epoch = 7;
    StackWatermarkSet::start_processing(owner);
    GC_EXPECT_TRUE(watermark.IsDone(7));
    const uint32_t first = watermark.PackedState();
    StackWatermarkSet::start_processing(owner);
    GC_EXPECT_EQ(watermark.PackedState(), first);
    *epoch = 8;
    StackWatermarkSet::start_processing(owner);
    GC_EXPECT_TRUE(watermark.IsDone(8));
    GC_EXPECT_FALSE(watermark.IsDone(7));
    GC_EXPECT_EQ(watermark.prev_head_color(), uintptr_t(7));
    MachineFrame machine;
    machine.SetSP(0x1000);
    const FrameInfo frame(machine, FrameType::MANAGED);
    GC_EXPECT_EQ(watermark.prev_frame_color(frame), uintptr_t(7));
    std::fprintf(stderr, "PREV_FRAME_COLOR color=%zx\n", watermark.prev_frame_color(frame));
}

// zStackWatermark.cpp:64-76: completed intervals cover every older frontier.
GC_TEST(StackWatermark, HistoricalColorCoverage)
{
    const ZColorWatermark complete { 1, 0 };
    const ZColorWatermark lower { 2, 0x1000 };
    const ZColorWatermark higher { 3, 0x2000 };
    GC_EXPECT_TRUE(complete.covers(lower));
    GC_EXPECT_TRUE(complete.covers(complete));
    GC_EXPECT_FALSE(lower.covers(complete));
    GC_EXPECT_FALSE(lower.covers(higher));
    GC_EXPECT_TRUE(higher.covers(lower));
}

// HotSpot safepointMechanism.cpp:81-94: a disarmed return poll must be
// above every stack address, while ordinary polling only observes bit zero.
GC_TEST(StackWatermark, SharedPollWordArmAndDisarm)
{
    HandshakeRuntime host;
    ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
    const uintptr_t saved = tls->GetPollWord();
    struct Restore {
        ThreadLocalData* tls;
        uintptr_t value;
        ~Restore() { tls->SetPollWord(value); }
    } restore { tls, saved };
    class PollOperation : public HandshakeClosure {
    public:
        PollOperation() : HandshakeClosure("return-poll-ABI") {}
        void do_thread(Mutator*) override {}
    } closure;
    HandshakeOperation operation(&closure, nullptr);
    HandshakeState& state = Handshake::Current();
    state.add_operation(&operation);
    const uintptr_t armed = tls->GetPollWord();
    HandleSafepoint(tls);
    const uintptr_t disarmed = tls->GetPollWord();
    GC_EXPECT_EQ(armed, ThreadLocalData::PollBit);
    GC_EXPECT_EQ(disarmed, ThreadLocalData::DisarmedPollWord);
    GC_EXPECT_TRUE(reinterpret_cast<uintptr_t>(&saved) > armed);
    GC_EXPECT_FALSE(reinterpret_cast<uintptr_t>(&saved) > disarmed);
    GC_EXPECT_FALSE(tls->IsPollArmed());
    std::fprintf(stderr, "POLL_WORD_RESULT armed=%zx disarmed=%zx\n", armed, disarmed);
}

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
// stackWatermark.cpp:184-196 and zStackWatermark.cpp:83-87: a stack move keeps the
// unfinished frontier and the historical colour that names it.
GC_TEST(StackWatermark, RemapRetainsLogicalStackIdentityAcrossGrow)
{
    uint32_t* epoch = ZPointerStoreGoodMaskLowOrderBitsAddr;
    const uint32_t saved = *epoch;
    struct Restore {
        uint32_t* p;
        uint32_t value;
        ~Restore() { *p = value; }
    } restore { epoch, saved };
    Mutator owner;
    const uint32_t first = saved == 7 ? 8 : 7;
    *epoch = first;
    ChainNode nodes[6];
    std::memset(nodes, 0, sizeof(nodes));
    for (int i = 0; i < 5; ++i) {
        LinkManaged(nodes[i], &nodes[i + 1].fa, ManagedFrameIp());
    }
    nodes[5].fa.callerFrameAddress = nullptr;
    nodes[5].fa.returnAddress = nullptr;
    UnwindContext& context = owner.GetUnwindContext();
    context.frameInfo.mFrame.SetFA(&nodes[0].fa);
    context.frameInfo.mFrame.SetIP(ManagedFrameIp());
    context.frameInfo.mFrame.SetSP(0x8000);
    context.SetUnwindContextStatus(UnwindContextStatus::RISKY);
    StackWatermarkSet::start_processing(owner);
    auto& watermark = owner.GetStackWatermark();
    std::fprintf(stderr, "GROW_BEFORE_ASSERT done=%d\n", watermark.IsDone());
    GC_EXPECT_FALSE(watermark.IsDone());
    const uintptr_t mark = watermark.watermark();
    const uintptr_t last = watermark.last_processed_raw();
    GC_EXPECT_NE(mark, uintptr_t(0));
    GC_EXPECT_NE(last, uintptr_t(0));
    watermark.OnStackGrow(4096);
    std::fprintf(stderr, "GROW_AFTER_ASSERT done=%d mark=%zx expected_mark=%zx last=%zx expected_last=%zx\n",
        watermark.IsDone(), watermark.watermark(), mark + 4096, watermark.last_processed_raw(), last + 4096);
    GC_EXPECT_FALSE(watermark.IsDone());
    GC_EXPECT_EQ(watermark.watermark(), mark + 4096);
    GC_EXPECT_EQ(watermark.last_processed_raw(), last + 4096);
    *epoch = first + 1;
    StackWatermarkSet::start_processing(owner);
    watermark.OnStackGrow(4096);
    MachineFrame machine;
    machine.SetSP(last + 4096 + 100);
    const FrameInfo frame(machine, FrameType::MANAGED);
    GC_EXPECT_EQ(watermark.prev_frame_color(frame), uintptr_t(first));
    std::fprintf(stderr, "GROW_RESULT mark=%zx last=%zx color=%zx\n", watermark.watermark(),
        watermark.last_processed_raw(), watermark.prev_frame_color(frame));
}

#if defined(__linux__)
namespace {
void CheckUnstartedExposure(bool returning)
{
    int output[2];
    GC_EXPECT_EQ(pipe(output), 0);
    const pid_t child = fork();
    GC_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        close(output[0]);
        if (dup2(output[1], STDERR_FILENO) < 0) { _exit(126); }
        close(output[1]);
        signal(SIGABRT, SIG_DFL);
        HandshakeRuntime runtime;
        Mutator owner;
        ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
        tls->SetMutator(&owner);
        alignas(16) uintptr_t stub[64] {};
        owner.GetUnwindContext().frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&stub[16]));
        owner.GetUnwindContext().frameInfo.mFrame.SetIP(&unwindPCForReturnSafepointHandlerStub);
        *ZPointerStoreGoodMaskLowOrderBitsAddr = StackWatermark::epoch_id() ^ 1;
        tls->SetPollWord(ThreadLocalData::DisarmedPollWord);
        if (returning) { HandleReturnSafepoint(tls); }
        else { MRT_LeaveNative(); }
        _exit(0);
    }
    close(output[1]);
    std::string transcript;
    char bytes[512];
    ssize_t count;
    while ((count = read(output[0], bytes, sizeof(bytes))) > 0) { transcript.append(bytes, count); }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const bool rejected = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT &&
        transcript.find("Processing should already have started") != std::string::npos;
    std::fprintf(stderr, "K3_UNSTARTED_EXPOSURE_ASSERT returning=%d status=%d rejected=%d\n%s",
                 returning, status, rejected, transcript.c_str());
    GC_EXPECT_TRUE(rejected);
}
}

GC_COMPONENT_TEST(SafepointHandshakeOrder, ReturnRejectsUnstartedEpoch)
{
    CheckUnstartedExposure(true);
}

GC_COMPONENT_TEST(SafepointHandshakeOrder, NativeRejectsUnstartedEpoch)
{
    CheckUnstartedExposure(false);
}
#endif

// safepoint.cpp:818-839: a return oop stays the value published by request
// processing, including when this epoch's frame walk has already started.
GC_TEST(StackWatermark, ReturnRootIdentityAcrossRequest)
{
    EnsureImages();
    HandshakeRuntime host;
    uint32_t* epoch = ZPointerStoreGoodMaskLowOrderBitsAddr;
    const uint32_t savedEpoch = *epoch;
    ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
    Mutator* savedMutator = tls->mutator;
    const uintptr_t savedPoll = tls->GetPollWord();
    struct Restore {
        ThreadLocalData* tls;
        Mutator* mutator;
        uintptr_t poll;
        uint32_t* epoch;
        uint32_t epochValue;
        ~Restore()
        {
            tls->SetMutator(mutator);
            tls->SetPollWord(poll);
            *epoch = epochValue;
        }
    } restore { tls, savedMutator, savedPoll, epoch, savedEpoch };
    alignas(16) static char originalBytes[16];
    alignas(16) static char replacedBytes[16];
    BaseObject* original = reinterpret_cast<BaseObject*>(originalBytes);
    BaseObject* replaced = reinterpret_cast<BaseObject*>(replacedBytes);
    Mutator owner;
    tls->SetMutator(&owner);
    const uint32_t first = savedEpoch == 7 ? 8 : 7;
    *epoch = first;
    // The stub saves registers below FP on x86 and above the frame record on ARM.
    struct alignas(16) ReturnStub {
#if defined(__x86_64__)
        uint64_t saves[-MRT_X86_STUB_XMM_BASE / sizeof(uint64_t)];
        FrameAddress frame;
#else
        FrameAddress frame;
        uint64_t saves[(MRT_AARCH64_STUB_FRAME_BYTES - sizeof(FrameAddress)) / sizeof(uint64_t)];
#endif
    } storage {};
    FrameAddress* stub = &storage.frame;
    ChainNode caller;
    ChainNode anchor;
    std::memset(&caller, 0, sizeof(caller));
    std::memset(&anchor, 0, sizeof(anchor));
    LinkManaged(caller, &anchor.fa, ManagedFrameIp());
    anchor.fa.returnAddress = nullptr;
    stub->callerFrameAddress = &caller.fa;
    stub->returnAddress = ManagedFrameIp();
    const uintptr_t startPC = reinterpret_cast<uintptr_t>(gReturnDesc.pc);
    *StubSlot(stub, kStartSlot) = startPC;
    *StubSlot(stub, kSiteSlot) = startPC + 16;
    GC_EXPECT_TRUE(caller.fa.returnAddress == ManagedFrameIp());
    StorePlain(RootSlotAt(StubSlot(stub, kReturnSlot)), from_object(original));
    UnwindContext& context = owner.GetUnwindContext();
    context.frameInfo.mFrame.SetFA(stub);
    context.frameInfo.mFrame.SetIP(&unwindPCForReturnSafepointHandlerStub);
    context.SetUnwindContextStatus(UnwindContextStatus::RISKY);
    MachineFrame callerMachine;
    callerMachine.SetFA(&caller.fa);
    callerMachine.SetSP(FrameInfo(context.frameInfo.mFrame, FrameType::RETURN_SAFEPOINT).CallerSP());
    const FrameInfo callerFrame(callerMachine, FrameType::MANAGED);
    GC_EXPECT_FALSE(owner.GetStackWatermark().processing_started());
    // safepoint.cpp:831: return polls expose a frame only after epoch start.
    // A real ordinary poll supplies that precondition; no helper starts it.
    ArmThreadPoll(tls);
    HandleSafepoint(tls);
    RewriteReturnRoot cold(original, replaced);
    HandshakeOperation coldOp(&cold, &owner);
    Handshake::Current().add_operation(&coldOp);
    HandleReturnSafepoint(tls);
    const BaseObject* coldValue = to_object(safe(RootSlotAt(StubSlot(stub, kReturnSlot)).LoadPlain()));
    std::fprintf(stderr, "K3_RETURN_WRITEBACK_ASSERT phase=first rewritten=%d value=%p expected=%p\n",
                 cold.rewritten, coldValue, replaced);
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(coldValue), reinterpret_cast<uintptr_t>(replaced));
    owner.GetStackWatermark().assert_is_frame_safe(callerFrame);
    std::fprintf(stderr, "RETURN_ROOT_RESULT phase=cold value=%p safe=1\n", coldValue);
    StorePlain(RootSlotAt(StubSlot(stub, kReturnSlot)), from_object(original));
    RewriteReturnRoot warm(original, replaced);
    HandshakeOperation warmOp(&warm, &owner);
    Handshake::Current().add_operation(&warmOp);
    HandleReturnSafepoint(tls);
    const BaseObject* warmValue = to_object(safe(RootSlotAt(StubSlot(stub, kReturnSlot)).LoadPlain()));
    std::fprintf(stderr, "K3_RETURN_WRITEBACK_ASSERT phase=repeat rewritten=%d value=%p expected=%p\n",
                 warm.rewritten, warmValue, replaced);
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(warmValue), reinterpret_cast<uintptr_t>(replaced));
    owner.GetStackWatermark().assert_is_frame_safe(callerFrame);
    std::fprintf(stderr, "RETURN_ROOT_RESULT phase=started value=%p safe=1\n", warmValue);
}
#endif
