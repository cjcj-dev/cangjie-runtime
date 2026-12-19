// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
//
// A return-safepoint stub records save-area locations for its sender
// (frame_x86.inline.hpp:455-460) and does not license register GC roots
// on the ordinary call that follows (frame_x86.inline.hpp:464).

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <condition_variable>
#include <chrono>
#include <mutex>
#include <thread>

#include "Cangjie.h"
#include "CangjieRuntime.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "Mutator/ThreadLocal.h"
#include "StackMap/StackMap.h"
#include "UnwindStack/GcStackInfo.h"
#include "UnwindStack/UnwindCApi.h"
#include "UnwindStack/StackFrameCursor.h"
#include "UnwindStack/StackGrowStackInfo.h"
#include "Heap/z/zStackWatermark.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zAddress.inline.hpp"

extern "C" uint32_t unwindPCForReturnSafepointHandlerStub;
#include "gc_unittest.hpp"
#include "gc_managed_code_fixture.hpp"
#include "stack_map_config_scope.hpp"
#include "runtime_stub_symbols.hpp"
#include "Exception/Exception.h"
#if defined(__linux__) && defined(__x86_64__)
#include "mark_publication_fixture.hpp"
#endif

#if defined(__linux__)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

#if defined(__linux__) && defined(__x86_64__)
#define MRT_TEST_RETURN_SAFEPOINT_REGMAP 1
#endif

#if defined(MRT_TEST_RETURN_SAFEPOINT_REGMAP)

using namespace MapleRuntime;
using namespace MapleRuntime::GcUnit;

namespace {

struct Descriptor {
    int32_t descriptorOffset;
    uint32_t* pc; // synthetic managed start PC (GcUnitManagedCode::LinkSyntheticManagedCode)
    int32_t stackMapOffset;
    uint32_t rest[6];
    uint32_t returnPollFlag;
    uint8_t bits[256];
};

struct Bits {
    uint8_t* data;
    unsigned pos = 0;
    void Put(uint64_t value, unsigned width)
    {
        for (unsigned i = 0; i < width; ++i, ++pos) {
            data[pos / 8] |= ((value >> i) & 1) << (pos % 8);
        }
    }
    void Var(uint32_t value)
    {
        if (value <= 11) { Put(value, 4); }
        else { Put(12, 4); Put(value, 8); }
    }
};

void InitDescriptor(Descriptor& desc, uint64_t mask)
{
    std::memset(&desc, 0, sizeof(desc));
    desc.descriptorOffset = static_cast<int32_t>(reinterpret_cast<char*>(&desc.stackMapOffset) -
        reinterpret_cast<char*>(&desc.descriptorOffset));
    desc.stackMapOffset = static_cast<int32_t>(reinterpret_cast<char*>(desc.bits) -
        reinterpret_cast<char*>(&desc.stackMapOffset));
    Bits bits {desc.bits};
    bits.Var(0); bits.Var(0); bits.Var(0);
    bits.Var(2); bits.Var(1); bits.Var(1); bits.Var(1); bits.Var(1); bits.Var(0);
    bits.Put(0, 32); bits.Put(0, 1); bits.Put(0, 1); bits.Put(0, 1); bits.Put(0, 1);
    bits.Put(16, 32); bits.Put(1, 1); bits.Put(0, 1); bits.Put(0, 1); bits.Put(0, 1);
    bits.Var(1); bits.Var(33); bits.Put(mask, 33);
    bits.Var(0); bits.Var(0); bits.Var(0);
    bits.Var(0); bits.Var(0);
    bits.Var(0);
    desc.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&desc.stackMapOffset);
}

constexpr unsigned savedGprs[] = {0, 3, 2, 1, 5, 4, 7, 8, 9, 10, 11, 12, 13, 14, 15};

uintptr_t* StubSlot(uintptr_t* fp, unsigned reg)
{
    for (unsigned i = 0; i < 15; ++i) {
        if (savedGprs[i] == reg) { return fp - 1 - i; }
    }
    return nullptr;
}

void PlantReturnFrame(GCStackInfo& stack, uintptr_t* fp, const uint32_t* start)
{
    MachineFrame stub;
    stub.SetFA(reinterpret_cast<FrameAddress*>(fp));
    stack.GetStack().emplace_back(stub, FrameType::RETURN_SAFEPOINT);
    FrameInfo managed(start);
    managed.SetFrameType(FrameType::MANAGED);
    managed.mFrame.SetFA(reinterpret_cast<FrameAddress*>(fp + 64));
    managed.mFrame.SetIP(start + 4);
    stack.GetStack().push_back(managed);
}


} // namespace

namespace {
// Metadata and frame bytes are inputs; all classification, unwinding, location
// propagation and pointer consumption happen in the linked product SO.
struct PointerChain {
    static Descriptor descStorage;
    Descriptor& desc = descStorage;
    alignas(16) uintptr_t frames[14][64] {};
    GcUnit::StackMapConfigScope mapConfig { StackGrowConfig::STACK_GROW_ON };
    uint32_t savedEpoch = *ZPointerStoreGoodMaskLowOrderBitsAddr;
    Mutator owner;
    Mutator* savedMutator = ThreadLocal::GetThreadLocalData()->mutator;
    uintptr_t* expectedSlot;
    uintptr_t target;

    explicit PointerChain(bool returning)
    {
        std::memset(&descStorage, 0, sizeof(descStorage));
        desc.returnPollFlag = 1;
        ThreadLocal::GetThreadLocalData()->SetMutator(&owner);
        desc.descriptorOffset = reinterpret_cast<char*>(&desc.stackMapOffset) -
            reinterpret_cast<char*>(&desc.descriptorOffset);
        desc.stackMapOffset = reinterpret_cast<char*>(desc.bits) - reinterpret_cast<char*>(&desc.stackMapOffset);
        Bits bits {desc.bits};
        // R13's prologue slot is fp-24. PC0 has no incoming stack pointer;
        // PC16 names R13. GC roots are only the zero-valued fp-16 slots.
        bits.Var(0); bits.Var(0); bits.Var(4); bits.Var(3);
        bits.Var(2); bits.Var(0); bits.Var(1); bits.Var(0); bits.Var(0); bits.Var(1); bits.Var(0); bits.Var(0);
        bits.Put(0, 32); bits.Put(1, 1); bits.Put(0, 1);
        bits.Put(16, 32); bits.Put(1, 1); bits.Put(1, 1);
        bits.Var(1); bits.Var(16); bits.Put(1u << R13, 16);
        bits.Var(1); bits.Var(8); bits.Var(1); bits.Put(0xf0, 8); bits.Put(1, 1);
        bits.Var(0); bits.Var(0); bits.Var(0);
        desc.pc = GcUnitManagedCode::LinkSyntheticManagedCode(&desc.stackMapOffset);
        for (unsigned i = 1; i < 14; ++i) {
            frames[i][55] = reinterpret_cast<uintptr_t>(desc.pc) + 9;
            frames[i][56] = i + 1 < 14 ? reinterpret_cast<uintptr_t>(&frames[i + 1][56]) : 0;
            frames[i][57] = reinterpret_cast<uintptr_t>(desc.pc + 4);
        }
        target = reinterpret_cast<uintptr_t>(&frames[8][54]);
        auto& context = owner.GetUnwindContext();
        if (returning) {
            auto* stub = &frames[0][56];
            stub[0] = reinterpret_cast<uintptr_t>(&frames[1][56]);
            stub[1] = reinterpret_cast<uintptr_t>(desc.pc + 4);
            *StubSlot(stub, R10) = reinterpret_cast<uintptr_t>(desc.pc);
            *StubSlot(stub, R11) = reinterpret_cast<uintptr_t>(desc.pc);
            expectedSlot = StubSlot(stub, R13);
            // A consumer that overwrites the incoming map with this prologue
            // first will resolve a different slot and miss the distant frame.
            frames[1][53] = reinterpret_cast<uintptr_t>(&frames[3][54]);
            context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(stub));
            context.frameInfo.mFrame.SetIP(&unwindPCForReturnSafepointHandlerStub);
        } else {
            expectedSlot = &frames[1][53];
            context.frameInfo.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&frames[1][56]));
            context.frameInfo.mFrame.SetIP(desc.pc);
        }
        *expectedSlot = target;
        // The save is readable through the incoming map, but is below SP and
        // outside the owner's open stack interval for conservative scanning.
        const uintptr_t stackTop = reinterpret_cast<uintptr_t>(expectedSlot);
        context.frameInfo.mFrame.SetSP(stackTop + sizeof(uintptr_t));
        context.SetUnwindContextStatus(UnwindContextStatus::RISKY);
        owner.SetManagedContext(true);
        owner.SetStackTopAddr(stackTop);
        owner.SetStackSize(reinterpret_cast<uintptr_t>(frames) + sizeof(frames) - stackTop);
        *ZPointerStoreGoodMaskLowOrderBitsAddr = savedEpoch == 7 ? 8 : 7;
    }
    ~PointerChain()
    {
        ThreadLocal::GetThreadLocalData()->SetMutator(savedMutator);
        *ZPointerStoreGoodMaskLowOrderBitsAddr = savedEpoch;
    }

    void CheckWatermark()
    {
        // Real phase entrance -> start_processing -> Next -> process_frame ->
        // VisitStackPointerRegs. Observe the frontier computed from its value.
        StackWatermarkSet::on_safepoint(owner);
        const uintptr_t frontier = owner.GetStackWatermark().last_processed_raw();
        const bool bounded = !owner.GetStackWatermark().IsDone();
        std::fprintf(stderr, "WATERMARK_POINTER_TARGET frontier=%p target=%p bounded=%d\n",
            reinterpret_cast<void*>(frontier), reinterpret_cast<void*>(target), bounded);
        GC_EXPECT_TRUE(frontier > target);
        GC_EXPECT_TRUE(bounded);
    }
    void CheckGrow()
    {
        StackGrowStackInfo grow(&owner.GetUnwindContext());
        grow.FillInStackTrace();
        uintptr_t observedSlot = 0;
        uintptr_t observedValue = 0;
        StackPtrVisitor pointer = [&](ObjectRef& slot) {
            // Ignore frame links: the pointer value uniquely identifies R13.
            if (raw(slot.LoadPlain()) == target) {
                observedSlot = reinterpret_cast<uintptr_t>(&slot);
                observedValue = raw(slot.LoadPlain());
            }
        };
        grow.RecordStackPtrs([](ObjectRef&) {}, pointer, [](BasePtrType, DerivedSlot&) {}, owner);
        std::fprintf(stderr, "GROW_POINTER_TARGET slot=%p expected=%p value=%p target=%p\n",
            reinterpret_cast<void*>(observedSlot), expectedSlot,
            reinterpret_cast<void*>(observedValue), reinterpret_cast<void*>(target));
        GC_EXPECT_EQ(observedSlot, reinterpret_cast<uintptr_t>(expectedSlot));
        GC_EXPECT_EQ(observedValue, target);
    }
};
Descriptor PointerChain::descStorage;
}

GC_TEST(ReturnSafepointRegMap, SenderKeepsStubSlot)
{
    PointerChain chain(true);
    chain.CheckWatermark();
    chain.CheckGrow();
}

namespace {
void ExceptionConsumesSavingStub(UnwindContextStatus status, const char* stubSymbol)
{
    GcHeapFixture heap;
    MarkPublicationFixture mark;
    PointerChain chain(true);
    // Preserve valid remap/mark colour families for the non-null root. Only
    // advance the watermark epoch's remembered family, unlike the empty-root
    // PointerChain scenes that can use an arbitrary sentinel epoch.
    *ZPointerStoreGoodMaskLowOrderBitsAddr = chain.savedEpoch ^ ZPointerRememberedMask;
    auto& context = chain.owner.GetUnwindContext();
    auto* stub = &chain.frames[0][56];
    // C2R/C2N save r15,r14,r13,r12,rbx, unlike the full-save poll stub.
    // The first managed frame's live R13 is the only pointer to frame 8's slot.
    *chain.expectedSlot = 0;
    chain.expectedSlot = stub - 3;
    *chain.expectedSlot = chain.target;
    context.frameInfo.mFrame.SetIP(reinterpret_cast<const uint32_t*>(RuntimeStubSymbol(stubSymbol)));
    context.frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(chain.expectedSlot + 1));
    context.SetUnwindContextStatus(status);
    chain.owner.SetStackTopAddr(reinterpret_cast<uintptr_t>(chain.expectedSlot));
    chain.owner.SetStackSize(reinterpret_cast<uintptr_t>(chain.frames) + sizeof(chain.frames) -
                            reinterpret_cast<uintptr_t>(chain.expectedSlot));
    chain.frames[8][54] = reinterpret_cast<uintptr_t>(heap.obj0);
    // The EH logger also consumes funcdesc strings; supply a real empty
    // dictionary entry rather than interpreting the stack-map offset as text.
    const uint32_t emptyName = reinterpret_cast<char*>(&chain.desc.bits[255]) -
                               reinterpret_cast<char*>(&chain.desc.stackMapOffset);
    chain.desc.rest[1] = emptyName;
    chain.desc.rest[2] = emptyName;
    chain.desc.rest[3] = emptyName;
    chain.desc.rest[4] = emptyName;
    // Independent precondition: the product stack-map visitor resolves R13 to
    // the saving-stub slot, not the deliberately conflicting managed prologue.
    chain.CheckGrow();
    GC_EXPECT_FALSE(heap.region0()->livemap().is_marked(heap.region0()->generation_id()));
    GC_EXPECT_TRUE(ZGeneration::young()->is_phase_mark());
    GC_EXPECT_TRUE(ZGeneration::old()->is_phase_mark());
    GC_EXPECT_FALSE(chain.owner.GetStackWatermark().processing_started());
    const uint32_t* originalReturn = reinterpret_cast<FrameAddress*>(stub)->returnAddress;
    {
        // The constructor calls the real BuildEHFrameInfo and then the real
        // ChangeEHStackInfoLR. In particular, do NOT call the watermark helper
        // first: removing its product EH call must turn this test red.
        ExceptionHandling handling(chain.owner.GetExceptionWrapper());
    }
    const auto& wrapper = chain.owner.GetExceptionWrapper();
    GC_EXPECT_TRUE(chain.owner.GetStackWatermark().processing_started());
    GC_EXPECT_TRUE(chain.owner.GetStackWatermark().IsDone());
    // Mutator-side ZMark::MarkObject queues an unmarked entry; marking the
    // bitmap belongs to the concurrent consumer, not this root producer.
    bool publishedRoot = false;
    mark.Drain([&](BaseObject* object, bool follow) {
        if (object == heap.obj0 && follow) { publishedRoot = true; }
    });
    GC_EXPECT_TRUE(publishedRoot);
    GC_EXPECT_EQ(*chain.expectedSlot, chain.target);
    GC_EXPECT_TRUE(reinterpret_cast<FrameAddress*>(stub)->returnAddress ==
                   reinterpret_cast<const uint32_t*>(RestoreContextForEH));
    GC_EXPECT_EQ(wrapper.GetTopManagedPC(), reinterpret_cast<uintptr_t>(originalReturn));
    GC_EXPECT_EQ(chain.owner.GetExceptionWrapper().GetEHFrameInfos().size(), size_t(13));
    GC_EXPECT_TRUE(context.frameInfo.mFrame.GetFA() == reinterpret_cast<FrameAddress*>(stub));
    GC_EXPECT_EQ(context.GetUnwindContextStatus(), status);
    std::fprintf(stderr, "EH_LIVE_SAVES status=%u stub=%s register_slot=%p target=%p root_published=1 done=1 redirected=1\n",
                 unsigned(status), stubSymbol, chain.expectedSlot, reinterpret_cast<void*>(chain.target));
}
}

GC_OTHER_VM_TEST(ExceptionWatermark, RiskyC2RBeforeRedirect)
{
    ExceptionConsumesSavingStub(UnwindContextStatus::RISKY, "CJ_MCC_ThrowException");
}
GC_OTHER_VM_TEST(ExceptionWatermark, SignalC2RBeforeRedirect)
{
    ExceptionConsumesSavingStub(UnwindContextStatus::SIGNAL_STATUS, "CJ_MCC_ThrowException");
}
GC_OTHER_VM_TEST(ExceptionWatermark, C2NLeaveBeforeRedirect)
{
    ExceptionConsumesSavingStub(UnwindContextStatus::RISKY, "unwindPCForC2NStubEnd");
}

namespace {
extern "C" {
void InvokeLiveEHThrow(ThreadLocalData*, BaseObject*, BaseObject*, uintptr_t*, uint32_t**);
void LiveEHManagedEntry();
extern unsigned char LiveEHDescriptor[];
extern unsigned char LiveEHThrowReturn[];
extern unsigned char LiveEHStackMap[128];
}
// Only the managed ABI input is hand-written. Register spills, exception
// discovery, watermark processing, context restoration and catch entry all
// execute in the linked runtime. The bridge bounds the native frame chain.
asm(R"(
.text
.p2align 4
.global InvokeLiveEHThrow
.hidden InvokeLiveEHThrow
.type InvokeLiveEHThrow,@function
InvokeLiveEHThrow:
 pushq %rbp
 movq %rsp,%rbp
 pushq %rbx
 pushq %r12
 pushq %r13
 pushq %r14
 pushq %r15
 subq $8,%rsp
 movq %rbp,(%r8)
 movq %rdi,%r15
 movq %rsi,%r14
 movq %rdx,%rbx
 movq %rcx,%r12
 call LiveEHManagedEntry
 addq $8,%rsp
 popq %r15
 popq %r14
 popq %r13
 popq %r12
 popq %rbx
 popq %rbp
 retq
.size InvokeLiveEHThrow,.-InvokeLiveEHThrow
.p2align 4
.long LiveEHDescriptor-.
.global LiveEHManagedEntry
.hidden LiveEHManagedEntry
.type LiveEHManagedEntry,@function
LiveEHManagedEntry:
 pushq %rbp
 movq %rsp,%rbp
 subq $32,%rsp
 leaq LiveEHManagedEntry+9(%rip),%rax
 movq %rax,-8(%rbp)
 movq %rbx,-16(%rbp)
 leaq -16(%rbp),%r13
 movq %r13,8(%r12)
 movq %r14,%rdi
.Llive_throw_call:
 call *CJ_MCC_ThrowException@GOTPCREL(%rip)
.global LiveEHThrowReturn
.hidden LiveEHThrowReturn
LiveEHThrowReturn:
 // A normal return is failure, not a substitute for reaching the catch.
 movq $0,(%r12)
 jmp .Llive_done
.Llive_catch:
 movq $1,(%r12)
 movq %r13,16(%r12)
 movq (%r13),%rax
 movq %rax,24(%r12)
 xorl %edi,%edi
 call *CJ_MCC_PostThrowException@GOTPCREL(%rip)
 movq %rax,32(%r12)
.Llive_done:
 leaveq
 retq
.Llive_managed_end:
.size LiveEHManagedEntry,.-LiveEHManagedEntry
.data
.p2align 3
.global LiveEHDescriptor
.hidden LiveEHDescriptor
LiveEHDescriptor:
 .long LiveEHStackMap-.
 .long .Llive_managed_end-LiveEHManagedEntry
 .long .Llive_empty-LiveEHDescriptor
 .long .Llive_empty-LiveEHDescriptor
 .long .Llive_empty-LiveEHDescriptor
 .long .Llive_empty-LiveEHDescriptor
 .long .Llive_lsda-.
 .long 7
.Llive_empty:
 .byte 0
// The SysV ABI gives global arrays of 16+ bytes at least 16-byte alignment.
.p2align 4
.global LiveEHStackMap
.hidden LiveEHStackMap
LiveEHStackMap:
 .zero 128
.Llive_lsda:
 .byte 255,0
 .uleb128 .Llive_types_end-.Llive_type_base
.Llive_type_base:
 .byte 1
 .uleb128 .Llive_sites_end-.Llive_sites
.Llive_sites:
 .uleb128 .Llive_throw_call-LiveEHManagedEntry
 .uleb128 LiveEHThrowReturn-.Llive_throw_call
 .uleb128 .Llive_catch-LiveEHManagedEntry
 .uleb128 1
.Llive_sites_end:
 .byte 1,0
 .quad 0
.Llive_types_end:
.text
)");
}

GC_OTHER_VM_TEST(ExceptionWatermark, RealThrowCatchWithLiveR13DuringMark)
{
    const StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_ON);
    GcHeapFixture heap;
    MarkPublicationFixture mark;
    Mutator owner;
    auto* tls = ThreadLocal::GetThreadLocalData();
    struct RestoreInputs {
        ThreadLocalData* tls;
        Mutator* savedOwner;
        uintptr_t savedPoll;
        uint32_t savedEpoch;
        ~RestoreInputs()
        {
            tls->SetMutator(savedOwner);
            tls->SetPollWord(savedPoll);
            *ZPointerStoreGoodMaskLowOrderBitsAddr = savedEpoch;
        }
    } restore {tls, tls->mutator, tls->GetPollWord(), *ZPointerStoreGoodMaskLowOrderBitsAddr};
    tls->SetMutator(&owner);
    owner.SetManagedContext(true);
    owner.GetUnwindContext().SetUnwindContextStatus(UnwindContextStatus::RELIABLE);
    uintptr_t observed[5] {};
    const uintptr_t stackHere = reinterpret_cast<uintptr_t>(observed);
    owner.SetStackTopAddr(stackHere - 64 * 1024);
    owner.SetStackSize(128 * 1024);
    *ZPointerStoreGoodMaskLowOrderBitsAddr = restore.savedEpoch ^ ZPointerRememberedMask;
    std::memset(LiveEHStackMap, 0, 128);
    Bits bits {LiveEHStackMap};
    bits.Var(32); bits.Var(0); bits.Var(0); // frame, format, no managed callee saves
    bits.Var(1); bits.Var(0); bits.Var(1); bits.Var(0); bits.Var(0); bits.Var(1); bits.Var(0); bits.Var(0);
    bits.Put(reinterpret_cast<uintptr_t>(LiveEHThrowReturn) - reinterpret_cast<uintptr_t>(LiveEHManagedEntry), 32);
    bits.Put(1, 1); bits.Put(1, 1); // fp-16 root; R13 stack pointer (NOT a GC register root)
    bits.Var(1); bits.Var(16); bits.Put(1u << R13, 16);
    bits.Var(1); bits.Var(8); bits.Var(1); bits.Put(0xf0, 8); bits.Put(1, 1);
    bits.Var(0); bits.Var(0); bits.Var(0);
    GcUnitManagedCode::LinkManagedFunction(reinterpret_cast<const void*>(LiveEHManagedEntry), LiveEHDescriptor);
    GC_EXPECT_FALSE(owner.GetStackWatermark().processing_started());
    GC_EXPECT_TRUE(ZGeneration::young()->is_phase_mark() && ZGeneration::old()->is_phase_mark());
    InvokeLiveEHThrow(tls, heap.obj1, heap.obj0, observed, &owner.GetUnwindContext().anchorFA);
    GC_EXPECT_EQ(observed[0], uintptr_t(1));
    GC_EXPECT_EQ(observed[1], observed[2]);
    GC_EXPECT_EQ(observed[3], reinterpret_cast<uintptr_t>(heap.obj0));
    GC_EXPECT_EQ(observed[4], reinterpret_cast<uintptr_t>(heap.obj1));
    GC_EXPECT_TRUE(owner.GetExceptionWrapper().GetExceptionRef() == nullptr);
    GC_EXPECT_TRUE(owner.GetStackWatermark().processing_started());
    GC_EXPECT_TRUE(owner.GetStackWatermark().IsDone());
    GC_EXPECT_TRUE(owner.GetUnwindContext().frameInfo.mFrame.GetFA() == nullptr);
    GC_EXPECT_TRUE(owner.GetUnwindContext().frameInfo.mFrame.GetIP() == nullptr);
    bool rootPublished = false;
    bool exceptionPublished = false;
    mark.Drain([&](BaseObject* object, bool follow) {
        rootPublished |= object == heap.obj0 && follow;
        exceptionPublished |= object == heap.obj1 && follow;
    });
    GC_EXPECT_TRUE(rootPublished);
    GC_EXPECT_TRUE(exceptionPublished);
    std::fprintf(stderr, "EH_REAL_THROW caught=1 r13_preserved=1 stack_root_published=1 exception_published=1 done=1\n");
}

namespace MapleRuntime::GcUnit {
void WithManagedFrameChain(void (*check)(Mutator&))
{
    PointerChain chain(false);
    check(chain.owner);
}
}

GC_TEST(ReturnSafepointRegMap, RestoreDrainsIteratorAndRefreshesPoll)
{
    PointerChain chain(false);
    auto& watermark = chain.owner.GetStackWatermark();
    StackWatermarkSet::on_safepoint(chain.owner);
    UpdatePollValues(ThreadLocal::GetThreadLocalData());
    GC_EXPECT_FALSE(watermark.IsDone());
    GC_EXPECT_NE(ThreadLocal::GetThreadLocalData()->GetPollWord(), ThreadLocalData::DisarmedPollWord);
    FrameInfo saved = chain.owner.GetUnwindContext().frameInfo;
    saved.mFrame.SetFA(reinterpret_cast<FrameAddress*>(&chain.frames[12][56]));
    saved.mFrame.SetIP(chain.desc.pc + 4);
    saved.mFrame.SetSP(reinterpret_cast<uintptr_t>(&chain.frames[12][0]));
    watermark.restore_saved_top(saved);
    GC_EXPECT_TRUE(watermark.IsDone());
    GC_EXPECT_TRUE(chain.owner.GetUnwindContext().frameInfo.mFrame.GetFA() == saved.mFrame.GetFA());
    GC_EXPECT_TRUE(chain.owner.GetUnwindContext().frameInfo.mFrame.GetIP() == saved.mFrame.GetIP());
    GC_EXPECT_EQ(chain.owner.GetUnwindContext().frameInfo.mFrame.GetSP(), saved.mFrame.GetSP());
    GC_EXPECT_EQ(ThreadLocal::GetThreadLocalData()->GetPollWord(), ThreadLocalData::DisarmedPollWord);
}

GC_TEST(ReturnSafepointRegMap, PrologueReachesWatermark)
{
    PointerChain chain(false);
    chain.CheckWatermark();
}

GC_TEST(ReturnSafepointRegMap, PrologueReachesStackGrow)
{
    PointerChain chain(false);
    chain.CheckGrow();
}

GC_TEST(ReturnSafepointRegMap, NativeReturnPollCoversAnchor)
{
    PointerChain chain(false);
    auto* tls = ThreadLocal::GetThreadLocalData();
    auto& watermark = chain.owner.GetStackWatermark();
    StackWatermarkSet::on_safepoint(chain.owner);
    UpdatePollValues(tls);
    const uintptr_t conservativePoll = tls->GetPollWord();
    // Concurrent root processing may advance the watermark without disarming
    // the owner's poll. Its previous boundary remains a valid return gate.
    watermark.process_one();
    GC_EXPECT_TRUE(watermark.watermark() > conservativePoll);
    GC_EXPECT_TRUE(MRT_LeaveNative());
    std::fprintf(stderr, "NATIVE_RETURN_POLL_TARGET covered=1 unchanged=%d\n",
        tls->GetPollWord() == conservativePoll);
    GC_EXPECT_EQ(tls->GetPollWord(), conservativePoll);

    // An older published anchor must take the real sender-processing path.
    auto& top = chain.owner.GetUnwindContext().frameInfo.mFrame;
    top.SetFA(reinterpret_cast<FrameAddress*>(&chain.frames[11][56]));
    top.SetIP(chain.desc.pc + 4);
    const uintptr_t frontier = watermark.last_processed_raw();
    GC_EXPECT_TRUE(reinterpret_cast<uintptr_t>(top.GetFA()) > tls->GetPollWord());
    GC_EXPECT_TRUE(MRT_EnterSaferegion(false));
    GC_EXPECT_TRUE(MRT_LeaveNative());
    std::fprintf(stderr, "NATIVE_RETURN_POLL_TARGET covered=0 advanced=%d\n",
        watermark.last_processed_raw() > frontier);
    GC_EXPECT_TRUE(watermark.last_processed_raw() > frontier);
    GC_EXPECT_EQ(tls->GetPollWord(), watermark.IsDone() ? ThreadLocalData::DisarmedPollWord : watermark.watermark());
}

GC_TEST(ReturnSafepointRegMap, C2NReturnPollCoversPublishedAnchor)
{
    PointerChain chain(false);
    auto* tls = ThreadLocal::GetThreadLocalData();
    auto& watermark = chain.owner.GetStackWatermark();
    StackWatermarkSet::on_safepoint(chain.owner);
    UpdatePollValues(tls);
    const uintptr_t conservativePoll = tls->GetPollWord();
    watermark.process_one();
    GC_EXPECT_TRUE(watermark.watermark() > conservativePoll);
    // PointerChain supplies the same published PC/FA/RISKY inputs as the stub;
    // consume them through the exported C2N return, including context teardown.
    GC_EXPECT_TRUE(MRT_C2N_Leave(true, 0) == tls);
    GC_EXPECT_FALSE(chain.owner.InSaferegion());
    GC_EXPECT_FALSE(chain.owner.GetHandshakeState().observed_safe());
    GC_EXPECT_EQ(chain.owner.GetUnwindContext().GetUnwindContextStatus(), UnwindContextStatus::RELIABLE);
    GC_EXPECT_EQ(tls->GetPollWord(), conservativePoll);
    std::fprintf(stderr, "C2N_BOUND_HANDSHAKE_TARGET covered=1 unchanged=1 active=1\n");

    // The second transition uses the real enter producer and an older anchor.
    // It must retain sender processing rather than passing the covered gate.
    auto* anchor = reinterpret_cast<FrameAddress*>(&chain.frames[11][56]);
    const uintptr_t frontier = watermark.last_processed_raw();
    GC_EXPECT_TRUE(reinterpret_cast<uintptr_t>(anchor) > tls->GetPollWord());
    GC_EXPECT_TRUE(MRT_C2N_Enter(chain.desc.pc + 4, anchor, tls));
    GC_EXPECT_TRUE(chain.owner.InSaferegion());
    GC_EXPECT_TRUE(chain.owner.GetHandshakeState().observed_safe());
    GC_EXPECT_TRUE(MRT_C2N_Leave(true, 0) == tls);
    GC_EXPECT_TRUE(watermark.last_processed_raw() > frontier);
    GC_EXPECT_FALSE(chain.owner.GetHandshakeState().observed_safe());
    GC_EXPECT_EQ(tls->GetPollWord(), watermark.IsDone() ? ThreadLocalData::DisarmedPollWord : watermark.watermark());
    std::fprintf(stderr, "C2N_BOUND_HANDSHAKE_TARGET covered=0 advanced=1 enter_safe=1 leave_safe=1\n");
}

GC_RUNTIME_OTHER_VM_TEST(ReturnSafepointRegMap, NativeReturnProcessesTargetedHandshake)
{
    RuntimeParam parameters{};
    parameters.heapParam.heapSize = 128 * 1024;
    parameters.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&parameters), E_OK);
    auto& manager = MutatorManager::Instance();
    Mutator* owner = manager.CreateRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    auto* tls = ThreadLocal::GetThreadLocalData();
    RegisterCurrentMarkFlushThread();
    {
        // Serialize with the real drivers and stop at the product mark-start
        // pause, before concurrent root processing can consume the new epoch.
        DriverLocker drivers;
        auto& young = Heap::GetHeap().young();
        YoungTypeSetter cycle(young, ZYoungType::minor);
        young.at_collection_start(nullptr);
        young.pause_mark_start();
        GC_EXPECT_FALSE(owner->GetStackWatermark().processing_started());
        class ObserveEpoch final : public HandshakeClosure {
        public:
            ObserveEpoch() : HandshakeClosure("native return epoch") {}
            void do_thread(Mutator* thread) override
            {
                visited = thread->GetStackWatermark().processing_started();
            }
            bool visited = false;
        } closure;
        HandshakeOperation request(&closure, owner);
        owner->GetHandshakeState().add_operation(&request);
        GC_EXPECT_TRUE(tls->IsPollArmed());
        GC_EXPECT_TRUE(MRT_LeaveNative());
        std::fprintf(stderr, "NATIVE_RETURN_HANDSHAKE_TARGET visited=%d completed=%d epoch=%d\n",
            closure.visited, request.is_completed(), owner->GetStackWatermark().processing_started());
        GC_EXPECT_TRUE(closure.visited);
        GC_EXPECT_TRUE(request.is_completed());
        GC_EXPECT_FALSE(tls->IsPollArmed());
        GC_EXPECT_TRUE(MRT_EnterSaferegion(false));

        // Finish this same product cycle before releasing the drivers and
        // detaching. Do not leave an artificial phase or epoch in the runtime.
        young.concurrent_mark();
        while (!young.pause_mark_end()) { young.concurrent_mark_continue(); }
        young.concurrent_mark_free();
        young.concurrent_reset_relocation_set();
        young.concurrent_select_relocation_set();
        young.pause_relocate_start();
        young.concurrent_relocate();
        young.at_collection_end();
    }
    manager.DestroyRuntimeMutator(ThreadType::UNCOMMITTER_THREAD);
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}

GC_TEST(FramePrologue, DecodesSizeAndSavedSlots)
{
    alignas(uintptr_t) uint8_t bytes[64] {};
    Bits bits {bytes};
    bits.Put(15, 4); bits.Put(0x12345678, 32); // full-width frame size
    bits.Var(1); bits.Var(0x15); // format, registers 0/2/4
    bits.Var(0); bits.Var(1); bits.Var(9);
    bits.Var(7); // next-table sentinel
    const FramePrologue prologue(reinterpret_cast<Uptr*>(bytes));
    const auto& saved = prologue.GetRegisters();
    const bool slots = saved.calleeSaved == std::vector<U32>({0, 2, 4}) &&
        saved.offset == std::vector<U32>({0, 1, 9});
    std::fprintf(stderr, "PROLOGUE_RESULT size=%x format=%u slots=%d above_head=%zu next=%u\n",
        prologue.GetFrameSize(), prologue.GetSlotFormat(), slots,
        prologue.GetSavedRegistersAboveFrameHead(), VarInt(prologue.GetNextTable()).GetValue().first);
    GC_EXPECT_EQ(prologue.GetFrameSize(), U32(0x12345678));
    GC_EXPECT_EQ(prologue.GetSlotFormat(), U32(1));
    GC_EXPECT_TRUE(slots);
    GC_EXPECT_EQ(prologue.GetSavedRegistersAboveFrameHead(), size_t(1));
    GC_EXPECT_EQ(VarInt(prologue.GetNextTable()).GetValue().first, U32(7));
}

#if (defined(MRT_DEBUG) && (MRT_DEBUG == 1)) || defined(MRT_PRODUCT_TESTABLE_INTERNALS)
namespace {
struct SafetyAssertionRendezvous {
    std::mutex mutex;
    std::condition_variable changed;
    bool processing = false;
    bool release = false;
    bool checking = false;
    bool returned = false;
};
SafetyAssertionRendezvous* safetyRendezvous;
void HoldRootProcessing(zaddress_unsafe*, uintptr_t)
{
    auto& r = *safetyRendezvous;
    std::unique_lock<std::mutex> guard(r.mutex);
    r.processing = true;
    r.changed.notify_all();
    r.changed.wait(guard, [&] { return r.release; });
}
}

GC_TEST(StackWatermark, SafetyAssertionWaitsForProcessing)
{
    PointerChain chain(false);
    StackWatermarkSet::on_safepoint(chain.owner);
    MachineFrame machine;
    machine.SetSP(chain.owner.GetUnwindContext().frameInfo.mFrame.GetSP());
    const FrameInfo safeFrame(machine, FrameType::MANAGED);
    SafetyAssertionRendezvous rendezvous;
    safetyRendezvous = &rendezvous;
    // The normal finish-processing root closure runs while the product owns
    // its watermark lock. No test hook or replacement implementation is used.
    std::thread processing([&] {
        chain.owner.GetStackWatermark().finish_processing(reinterpret_cast<void*>(&HoldRootProcessing));
    });
    std::unique_lock<std::mutex> guard(rendezvous.mutex);
    const bool reached = rendezvous.changed.wait_for(guard, std::chrono::seconds(5),
        [&] { return rendezvous.processing; });
    guard.unlock();
    std::thread checking([&] {
        {
            std::lock_guard<std::mutex> mark(rendezvous.mutex);
            rendezvous.checking = true;
            rendezvous.changed.notify_all();
        }
        chain.owner.GetStackWatermark().assert_is_frame_safe(safeFrame);
        std::lock_guard<std::mutex> mark(rendezvous.mutex);
        rendezvous.returned = true;
        rendezvous.changed.notify_all();
    });
    guard.lock();
    const bool started = rendezvous.changed.wait_for(guard, std::chrono::seconds(5),
        [&] { return rendezvous.checking; });
    const bool early = rendezvous.changed.wait_for(guard, std::chrono::milliseconds(200),
        [&] { return rendezvous.returned; });
    rendezvous.release = true;
    rendezvous.changed.notify_all();
    guard.unlock();
    processing.join();
    checking.join();
    safetyRendezvous = nullptr;
    std::fprintf(stderr, "SAFETY_LOCK_RESULT processing=%d checking=%d returned_while_processing=%d completed=%d\n",
        reached, started, early, rendezvous.returned);
    GC_EXPECT_TRUE(reached && started);
    GC_EXPECT_FALSE(early);
    GC_EXPECT_TRUE(rendezvous.returned);
}

#endif

GC_TEST(ReturnSafepointRegMap, OrdinaryCallRejectsRegisterRoot)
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
        const GcUnit::StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_OFF);
        static Descriptor desc;
        InitDescriptor(desc, uint64_t(1) << R12);
        alignas(16) uintptr_t storage[128] {};
        uintptr_t* fp = &storage[56];
        *StubSlot(fp, R12) = 0x10000 + R12 * 16;
        UnwindContext context{};
        GCStackInfo stack(&context);
        PlantReturnFrame(stack, fp, desc.pc);
        Mutator mutator;
        RootVisitor ignore = [](RootSlot&) {};
        stack.VisitStackRoots(ignore, mutator);
        _exit(0);
    }
    close(output[1]);
    std::string transcript;
    char buffer[512];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) { transcript.append(buffer, count); }
    close(output[0]);
    std::fwrite(transcript.data(), 1, transcript.size(), stderr);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    const bool rejected = WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT &&
        transcript.find("GC register root at ordinary statepoint") != std::string::npos;
    std::fprintf(stderr, "ORDINARY_CALL_TARGET rejected=%d status=%d\n", rejected ? 1 : 0, status);
    std::fprintf(stderr, "TARGET_ASSERT_EXECUTED OrdinaryCallRejectsRegisterRoot\n");
    GC_EXPECT_TRUE(rejected);
}

#endif
