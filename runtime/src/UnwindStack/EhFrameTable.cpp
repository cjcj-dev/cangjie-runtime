// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Binds `rt_eh/src/frame_unwind.cj` to the runtime: the stub ranges it classifies
// frames with, the C++ services it calls, and the object layouts it reads and writes.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <unistd.h>
#include <vector>

#include "Base/Log.h"
#include "Common/StackType.h"
#include "Exception/Exception.h"
#include "Interpreter/InterpreterEHFrameInfo.h"
#include "Interpreter/InterpreterSpecific.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "Mutator/Mutator.h"
#include "ExceptionManager.h"
#include "StackManager.h"
#include "StackMap/StackMap.h"
#include "UnwindStack/EhStackInfo.h"
#include "UnwindStack/PrintStackInfo.h"
#include "UnwindStack/StackInfo.h"
#include "UnwindStack/StackMetadataHelper.h"

#ifndef INTERPRETER_ENABLED
#error "rt_eh frame classification expects the interpreter address range"
#endif

extern uintptr_t unwindPCForN2CStub;
extern uintptr_t unwindPCForExclusiveStubFull;
extern uintptr_t unwindPCForExclusiveStubStart;
extern uintptr_t unwindPCForExclusiveStubEnd;
extern uintptr_t unwindPCForC2NStubStart;
extern uintptr_t unwindPCForC2NStubEnd;
extern uintptr_t unwindPCForC2NFailureStart;
extern uintptr_t unwindPCForC2NFailureEnd;
extern uintptr_t unwindPCForStackGrowStubStart;
extern uintptr_t unwindPCForStackGrowStubEnd;
extern uintptr_t unwindPCForC2RStubStart;
extern uintptr_t unwindPCForC2RStubEnd;
extern uintptr_t unwindPCForSafepointHandlerStubStart;
extern uintptr_t unwindPCForSafepointHandlerStubEnd;
extern uintptr_t unwindPCForReturnSafepointHandlerStubStart;
extern uintptr_t unwindPCForReturnSafepointHandlerStubEnd;

extern "C" uint64_t _CN5rt_eh16ehBindFrameTableHm(uint64_t table);
extern "C" uint64_t _CN5rt_eh10ehDispatchHmm(uint64_t stack, uint64_t wrapper);

namespace MapleRuntime {
namespace {
using EhHook = uint64_t (*)(uint64_t, uint64_t);

struct CodeRange {
    const void* start;
    const void* end;
};

struct EhFrameTable {
    const void* n2cStub;
    const void* exclusiveFull;
    CodeRange exclusive;
    CodeRange c2n;
    CodeRange c2nFailure;
    CodeRange stackGrow;
    CodeRange c2r;
    CodeRange safepoint;
    CodeRange returnSafepoint;
    int64_t n2cSlotOffset;
    const uint64_t* interpreterStart;
    const uint64_t* interpreterEnd;
    EhHook isManaged;
    EhHook isC2I;
    EhHook isI2I;
    EhHook isI2N;
    EhHook resolveProcInfo;
    EhHook badN2COrder;
    EhHook exceptionWrapper;
    EhHook stackGuardRecover;
    const void* restoreContext;
    EhHook callerSP;
    EhHook threadContext;
    EhHook onIteration;
    EhHook pushFrame;
    EhHook throwOwner;
    EhHook report;
    EhHook clearEhFrames;
    EhHook dispatch;
    EhHook pushEhFrame;
    EhHook pushInterpreterFrame;
    EhHook pendingWrapper;
    EhHook growLite;
    EhHook interpreterLite;
    EhHook recordManaged;
    EhHook recordStub;
    EhHook recordCalleeSaved;
    EhHook checkRoots;
    EhHook pushElement;
    EhHook popElement;
    EhHook metaOpen;
    EhHook metaBind;
    EhHook metaLine;
    EhHook metaNames;
    EhHook metaClose;
    EhHook metaInterpreter;
    EhHook badLiteSize;
    EhHook raiser;
    EhHook setStackGrow;
    EhHook callRaiser;
    EhHook setMessage;
    EhHook oomDump;
    EhHook recordLite;
    EhHook guardExpand;
    EhHook adjustedSize;
    EhHook sofReentered;
    EhHook dumpLock;
    EhHook dumpLine;
    EhHook dumpFrame;
    EhHook traceOpen;
    EhHook traceClose;
    EhHook noPending;
    EhHook dispatchUncaught;
};

enum class EhReport : uint64_t {
    NO_MANAGED_FRAME = 0,
    PENDING = 1,
    TWO_PENDING = 2,
    INTERPRETER_ORDER = 3,
    LITE_FRAME_TYPE = 4,
};

uint64_t IsManagedHook(uint64_t pc, uint64_t) { return ElfUnloadQuiescence::IsManagedAddress(pc) ? 1 : 0; }
uint64_t IsC2IHook(uint64_t pc, uint64_t) { return IsC2IStubAddr(pc) ? 1 : 0; }
uint64_t IsI2IHook(uint64_t pc, uint64_t) { return IsI2IAdapterStartAddr(pc) ? 1 : 0; }
uint64_t IsI2NHook(uint64_t pc, uint64_t) { return IsI2NStubAddr(pc) ? 1 : 0; }

uint64_t ResolveProcInfoHook(uint64_t frameInfo, uint64_t)
{
    reinterpret_cast<FrameInfo*>(frameInfo)->ResolveProcInfo();
    return 0;
}

uint64_t BadN2COrderHook(uint64_t lastFrameType, uint64_t)
{
    LOG(RTLOG_FATAL, "N2C stub frame follows a frame of type %llu", static_cast<unsigned long long>(lastFrameType));
    return 0;
}

uint64_t ExceptionWrapperHook(uint64_t, uint64_t)
{
    return reinterpret_cast<uint64_t>(&Mutator::GetMutator()->GetExceptionWrapper());
}

uint64_t StackGuardRecoverHook(uint64_t, uint64_t)
{
    Mutator::GetMutator()->StackGuardRecover();
    return 0;
}

uint64_t CallerSPHook(uint64_t frameInfo, uint64_t) { return reinterpret_cast<FrameInfo*>(frameInfo)->CallerSP(); }

uint64_t ThreadContextHook(uint64_t, uint64_t)
{
    return reinterpret_cast<uint64_t>(&Mutator::GetMutator()->GetUnwindContext());
}

uint64_t OnIterationHook(uint64_t owner, uint64_t frameInfo)
{
    StackWatermarkSet::on_iteration(*reinterpret_cast<Mutator*>(owner), *reinterpret_cast<FrameInfo*>(frameInfo));
    return 0;
}

uint64_t PushFrameHook(uint64_t stack, uint64_t frameInfo)
{
    reinterpret_cast<std::vector<FrameInfo>*>(stack)->emplace_back(*reinterpret_cast<FrameInfo*>(frameInfo));
    return 0;
}

uint64_t ThrowOwnerHook(uint64_t, uint64_t)
{
    Mutator* owner = Mutator::GetMutator();
    ProcessExceptionStackWatermark(*owner);
    return reinterpret_cast<uint64_t>(owner);
}

uint64_t ReportHook(uint64_t report, uint64_t)
{
    switch (static_cast<EhReport>(report)) {
        case EhReport::NO_MANAGED_FRAME:
            LOG(RTLOG_ERROR, "There are no one managed frame in the stack block.");
            break;
        case EhReport::PENDING:
            LOG(RTLOG_INFO, "Warning : An exception occurred in the Cangjie function, return value may be invalid!");
            break;
        case EhReport::TWO_PENDING: {
            // Report at the failure site before abort, as VMError::report_and_die
            // does; no dynamically registered managed handler in signal context.
            constexpr char message[] = "Two pending exceptions are thrown when a C function calls Cangjie function. "
                                       "Program will abort.\n";
            (void)write(STDERR_FILENO, message, sizeof(message) - 1);
            LOG(RTLOG_FATAL, "ThrowException fail, abort.");
            break;
        }
        case EhReport::INTERPRETER_ORDER:
            LOG(RTLOG_FATAL, "should not reach here: did not met interpreted frame before I2I/I2N/C2I frame");
            break;
        case EhReport::LITE_FRAME_TYPE:
            LOG(RTLOG_FATAL, "Unknown type of method in lite frame info.");
            break;
    }
    return 0;
}

uint64_t ClearEhFramesHook(uint64_t wrapper, uint64_t)
{
    reinterpret_cast<ExceptionWrapper*>(wrapper)->ClearEHFrameInfos();
    return 0;
}

uint64_t Dispatch(uint64_t wrapper)
{
    EHStackInfo stack;
    return _CN5rt_eh10ehDispatchHmm(reinterpret_cast<uint64_t>(&stack), wrapper);
}

uint64_t DispatchHook(uint64_t wrapper, uint64_t isNewThrow)
{
    if (isNewThrow == 0) {
        return Dispatch(wrapper);
    }
    ScopedEntryTrace trace("CJRT_THROW_EXCEPTION");
    return Dispatch(wrapper);
}

uint64_t PushEhFrameHook(uint64_t wrapper, uint64_t frameInfo)
{
    auto& eWrapper = *reinterpret_cast<ExceptionWrapper*>(wrapper);
    auto frame = std::make_unique<EHFrameInfo>(*reinterpret_cast<FrameInfo*>(frameInfo), eWrapper);
    const ScanResult* result = &frame->GetScanResult();
    eWrapper.GetEHFrameInfos().push_back(std::move(frame));
    return reinterpret_cast<uint64_t>(result);
}

uint64_t PushInterpreterFrameHook(uint64_t wrapper, uint64_t frameInfo)
{
    const uintptr_t landingPad = GetCommonInterpreterLandingPad();
    reinterpret_cast<ExceptionWrapper*>(wrapper)->GetEHFrameInfos().push_back(
        std::make_unique<InterpreterEHFrameInfo>(*reinterpret_cast<FrameInfo*>(frameInfo), landingPad));
    return landingPad;
}

uint64_t PendingWrapperHook(uint64_t, uint64_t)
{
    Mutator* mutator = Mutator::GetMutator();
    return mutator == nullptr ? 0 : reinterpret_cast<uint64_t>(&mutator->GetExceptionWrapper());
}

uint64_t GrowLiteHook(uint64_t lite, uint64_t count)
{
    auto& frames = *reinterpret_cast<std::vector<uint64_t>*>(lite);
    const size_t size = frames.size();
    frames.resize(size + count);
    return reinterpret_cast<uint64_t>(frames.data() + size);
}

uint64_t InterpreterLiteHook(uint64_t lite, uint64_t frameInfo)
{
    const MachineFrame& frame = reinterpret_cast<FrameInfo*>(frameInfo)->mFrame;
    INT_InterpretedFrameInfo info;
    FillInterpretedFrameInfo(reinterpret_cast<uintptr_t>(frame.GetFA()), reinterpret_cast<uintptr_t>(frame.GetIP()),
                             &info);
    auto& frames = *reinterpret_cast<std::vector<uint64_t>*>(lite);
    // The third word marks the triple as not compiled code.
    frames.push_back(reinterpret_cast<uint64_t>(info.fuh));
    frames.push_back(reinterpret_cast<uint64_t>(info.bcPos));
    frames.push_back(INTERPRETED_FRAME_FDESC);
    return 0;
}

// Null when the frame has no stack map entry; the caller then has nothing to record or check.
uint64_t* FrameDescriptor(const FrameInfo& frame)
{
    return const_cast<uint64_t*>(reinterpret_cast<const uint64_t*>(StackMapBuilder::GetFrameDescriptor(frame)));
}

StackMapBuilder FrameStackMap(const FrameInfo& frame, uint64_t* descriptor)
{
    return StackMapBuilder(reinterpret_cast<uintptr_t>(frame.GetStartProc()),
                           reinterpret_cast<uintptr_t>(frame.mFrame.GetIP()),
                           reinterpret_cast<uintptr_t>(frame.mFrame.GetFA()), descriptor);
}

uint64_t RecordManagedHook(uint64_t map, uint64_t frameInfo)
{
    const auto& frame = *reinterpret_cast<FrameInfo*>(frameInfo);
    auto& registers = *reinterpret_cast<RegSlotsMap*>(map);
    uint64_t* descriptor = FrameDescriptor(frame);
    if (descriptor == nullptr) {
        registers = RegSlotsMap();
        return 0;
    }
    FrameStackMap(frame, descriptor).Build<StackPtrMap>().RecordCalleeSaved(registers);
    registers.allRegistersSaved = false;
    return 0;
}

uint64_t RecordStubHook(uint64_t map, uint64_t fa)
{
    RegRoot::RecordStubAllRegister(*reinterpret_cast<RegSlotsMap*>(map), fa);
    return 0;
}

uint64_t RecordCalleeSavedHook(uint64_t map, uint64_t fa)
{
    RegRoot::RecordStubCalleeSaved(*reinterpret_cast<RegSlotsMap*>(map), fa);
    return 0;
}

uint64_t CheckRootsHook(uint64_t frameInfo, uint64_t)
{
    const auto& frame = *reinterpret_cast<FrameInfo*>(frameInfo);
    uint64_t* descriptor = FrameDescriptor(frame);
    if (descriptor == nullptr) { return 0; }
    HeapReferenceMap roots = FrameStackMap(frame, descriptor).Build<HeapReferenceMap>(true);
    if (roots.IsValid() && roots.HasRegisterRoots()) {
        LOG(RTLOG_FATAL, "GC register root at ordinary statepoint, start ip: %p frame pc: %p",
            reinterpret_cast<const void*>(frame.GetStartProc()), reinterpret_cast<const void*>(frame.mFrame.GetIP()));
    }
    return 0;
}

uint64_t PushElementHook(uint64_t elements, uint64_t)
{
    return reinterpret_cast<uint64_t>(&reinterpret_cast<std::vector<StackTraceElement>*>(elements)->emplace_back());
}

uint64_t PopElementHook(uint64_t elements, uint64_t)
{
    reinterpret_cast<std::vector<StackTraceElement>*>(elements)->pop_back();
    return 0;
}

// The names and line of one lite frame, open between MetaOpenHook and MetaCloseHook.
struct FrameMetadata {
    uint64_t ip;
    uint64_t startPC;
    std::unique_ptr<StackMetadataHelper> helper;
};

uint64_t MetaOpenHook(uint64_t ip, uint64_t startPC)
{
    return reinterpret_cast<uint64_t>(new FrameMetadata{ ip, startPC, nullptr });
}

uint64_t MetaBindHook(uint64_t metadata, uint64_t funcDesc)
{
    auto* meta = reinterpret_cast<FrameMetadata*>(metadata);
    meta->helper = std::make_unique<StackMetadataHelper>(reinterpret_cast<uint32_t*>(meta->ip),
        reinterpret_cast<uint32_t*>(meta->startPC), reinterpret_cast<uint64_t*>(funcDesc));
    meta->helper->GetMangleNameHelper()->Demangle();
    return meta->helper->IsNeedFiltExceptionCreationLayer() ? 1 : 0;
}

uint64_t MetaLineHook(uint64_t metadata, uint64_t)
{
    return reinterpret_cast<FrameMetadata*>(metadata)->helper->GetLineNumber();
}

uint64_t MetaNamesHook(uint64_t metadata, uint64_t element)
{
    const StackMetadataHelper& helper = *reinterpret_cast<FrameMetadata*>(metadata)->helper;
    auto& ste = *reinterpret_cast<StackTraceElement*>(element);
    ste.methodName = helper.GetMangleNameHelper()->GetMethodName();
    ste.className = helper.GetMangleNameHelper()->GetPackClassName();
    ste.fileName = helper.GetFilePathAndName();
    return 0;
}

uint64_t MetaCloseHook(uint64_t metadata, uint64_t)
{
    delete reinterpret_cast<FrameMetadata*>(metadata);
    return 0;
}

uint64_t MetaInterpreterHook(uint64_t metadata, uint64_t element)
{
    const auto* meta = reinterpret_cast<FrameMetadata*>(metadata);
    FillInterpretedFrameDesc(meta->ip, meta->startPC, *reinterpret_cast<StackTraceElement*>(element));
    return 0;
}

uint64_t BadLiteSizeHook(uint64_t rest, uint64_t)
{
    LOG(RTLOG_FATAL, "liteFrameInfos ends with %zu bytes that are neither a frame nor a SofStackFlag.",
        static_cast<size_t>(rest));
    return 0;
}
} // namespace

// rt_eh walks metadata without a scope object, which is sound only while it has no state.
static_assert(std::is_trivially_default_constructible<ElfUnloadQuiescence::ReadScope>::value &&
              std::is_trivially_destructible<ElfUnloadQuiescence::ReadScope>::value);

EHStackInfo::~EHStackInfo() = default;
PrintStackInfo::~PrintStackInfo() = default;

void PrintStackInfo::PrintStackTrace() const
{
#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
    size_t frameSize = stack.size();
    for (size_t i = 0; i < frameSize; ++i) {
        stack[i].PrintFrameInfo(i);
    }
#endif
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
// The `FT_*`, `MF_*`, `FI_*`, `UC_*`, `FA_*`, `N2C_*`, `SS_*` and `EW_*` constants in `frame_unwind.cj`.
struct EhLayoutCheck {
    struct Machine : MachineFrame {
        static void Check()
        {
            static_assert(sizeof(MachineFrame) == 32);
            static_assert(offsetof(Machine, sp) == 8);
            static_assert(offsetof(Machine, fa) == 16);
            static_assert(offsetof(Machine, ip) == 24);
        }
    };
    struct Info : FrameInfo {
        static void Check()
        {
            static_assert(sizeof(FrameInfo) == 72);
            static_assert(offsetof(Info, mFrame) == 8);
            static_assert(offsetof(Info, startProc) == 40);
            static_assert(offsetof(Info, lsdaStart) == 48);
            static_assert(offsetof(Info, fType) == 56 && sizeof(FrameType) == 4);
            static_assert(offsetof(Info, funcDesc) == 64);
        }
    };
    struct Context : UnwindContext {
        static void Check()
        {
            static_assert(sizeof(UnwindContext) == 96);
            static_assert(offsetof(Context, frameInfo) == 8);
            static_assert(offsetof(Context, anchorFA) == 80);
            static_assert(offsetof(Context, status) == 88 && sizeof(UnwindContextStatus) == 4);
        }
    };
    static_assert(sizeof(FrameAddress) == 16);
    static_assert(offsetof(FrameAddress, callerFrameAddress) == 0);
    static_assert(offsetof(FrameAddress, returnAddress) == 8);
    static_assert(sizeof(N2CSlotData) == 24);
    static_assert(offsetof(N2CSlotData, pc) == 0);
    static_assert(offsetof(N2CSlotData, fa) == 8);
    static_assert(offsetof(N2CSlotData, status) == 16);
    static void Check()
    {
        static_assert(offsetof(StackFrameStream, n2cCount) == 0);
        static_assert(offsetof(StackFrameStream, lastFrameType) == 16);
        static_assert(offsetof(StackFrameStream, isReliableN2CStub) == 32 && sizeof(bool) == 1);

        static_assert(offsetof(StackFrameStream, anchorFA) == 8);
        static_assert(offsetof(StackFrameStream, topContext) == 24);
        static_assert(offsetof(StackFrameStream, current) == 40);

        static_assert(offsetof(StackFrameStream, updateMap) == 33);
        static_assert(offsetof(StackFrameStream, done) == 136);
        static_assert(offsetof(StackFrameStream, regSlotsMap) == 144);
        static_assert(offsetof(StackFrameStream, recordedFrames) == 456);
        static_assert(offsetof(StackFrameStream, recordedFramePointers) == 464);
        static_assert(offsetof(StackFrameStream, recordedIndex) == 472);
        static_assert(sizeof(RegSlotsMap) == 312 && REGISTERS_COUNT == 33);
        static_assert(offsetof(RegSlotsMap, allRegistersSaved) == 0);
        static_assert(offsetof(RegSlotsMap, addrMap) == 8);
        static_assert(offsetof(RegSlotsMap, isRecorded) == 272);
        static_assert(sizeof(CString) == 24);
        static_assert(sizeof(StackTraceElement) == 80 && offsetof(StackTraceElement, lineNumber) == 72);

        static_assert(offsetof(StackInfo, n2cCount) == 8);
        static_assert(offsetof(StackInfo, processingOwner) == 488);
        static_assert(offsetof(StackInfo, stack) == 496);
        static_assert(sizeof(EHStackInfo) == sizeof(StackInfo) && sizeof(PrintStackInfo) == sizeof(StackInfo));
        static_assert(sizeof(std::vector<FrameInfo>) == 24);

        static_assert(sizeof(ExceptionWrapper) == 136);
        static_assert(offsetof(ExceptionWrapper, isCaught) == 8);
        static_assert(offsetof(ExceptionWrapper, typeIndex) == 12);
        static_assert(offsetof(ExceptionWrapper, landingPad) == 16);
        static_assert(offsetof(ExceptionWrapper, exceptionRef) == 0);
        static_assert(offsetof(ExceptionWrapper, throwingSOFFramePc) == 32);
        static_assert(offsetof(ExceptionWrapper, adjustedSize) == 40);
        static_assert(offsetof(ExceptionWrapper, fatalException) == 44);
        static_assert(offsetof(ExceptionWrapper, exceptionType) == 48);
        static_assert(sizeof(ExceptionWrapper::ExceptionType) == 4);
        static_assert(offsetof(ExceptionWrapper, topManagedPC) == 120);
        static_assert(offsetof(ExceptionWrapper, throwingOOME) == 24);
        static_assert(offsetof(ExceptionWrapper, liteFrameInfos) == 80);
        static_assert(offsetof(ExceptionWrapper, message) == 104);
        static_assert(offsetof(ExceptionWrapper, messageLength) == 112);
    }
    static_assert(sizeof(EhFrameTable) == 560);
    static_assert(offsetof(EhFrameTable, exclusiveFull) == 8);
    static_assert(offsetof(EhFrameTable, exclusive) == 16);
    static_assert(offsetof(EhFrameTable, c2n) == 32);
    static_assert(offsetof(EhFrameTable, c2nFailure) == 48);
    static_assert(offsetof(EhFrameTable, stackGrow) == 64);
    static_assert(offsetof(EhFrameTable, c2r) == 80);
    static_assert(offsetof(EhFrameTable, safepoint) == 96);
    static_assert(offsetof(EhFrameTable, returnSafepoint) == 112);
    static_assert(offsetof(EhFrameTable, n2cSlotOffset) == 128);
    static_assert(offsetof(EhFrameTable, interpreterStart) == 136);
    static_assert(offsetof(EhFrameTable, interpreterEnd) == 144);
    static_assert(offsetof(EhFrameTable, isManaged) == 152);
    static_assert(offsetof(EhFrameTable, isC2I) == 160);
    static_assert(offsetof(EhFrameTable, isI2I) == 168);
    static_assert(offsetof(EhFrameTable, isI2N) == 176);
    static_assert(offsetof(EhFrameTable, resolveProcInfo) == 184);
    static_assert(offsetof(EhFrameTable, badN2COrder) == 192);
    static_assert(offsetof(EhFrameTable, exceptionWrapper) == 200);
    static_assert(offsetof(EhFrameTable, stackGuardRecover) == 208);
    static_assert(offsetof(EhFrameTable, restoreContext) == 216);
    static_assert(offsetof(EhFrameTable, callerSP) == 224);
    static_assert(offsetof(EhFrameTable, threadContext) == 232);
    static_assert(offsetof(EhFrameTable, onIteration) == 240);
    static_assert(offsetof(EhFrameTable, pushFrame) == 248);
    static_assert(offsetof(EhFrameTable, throwOwner) == 256);
    static_assert(offsetof(EhFrameTable, report) == 264);
    static_assert(offsetof(EhFrameTable, clearEhFrames) == 272);
    static_assert(offsetof(EhFrameTable, dispatch) == 280);
    static_assert(offsetof(EhFrameTable, pushEhFrame) == 288);
    static_assert(offsetof(EhFrameTable, pushInterpreterFrame) == 296);
    static_assert(offsetof(EhFrameTable, pendingWrapper) == 304);
    static_assert(offsetof(EhFrameTable, growLite) == 312);
    static_assert(offsetof(EhFrameTable, interpreterLite) == 320);
    static_assert(offsetof(EhFrameTable, recordManaged) == 328);
    static_assert(offsetof(EhFrameTable, recordStub) == 336);
    static_assert(offsetof(EhFrameTable, recordCalleeSaved) == 344);
    static_assert(offsetof(EhFrameTable, checkRoots) == 352);
    static_assert(offsetof(EhFrameTable, pushElement) == 360);
    static_assert(offsetof(EhFrameTable, popElement) == 368);
    static_assert(offsetof(EhFrameTable, metaOpen) == 376);
    static_assert(offsetof(EhFrameTable, metaBind) == 384);
    static_assert(offsetof(EhFrameTable, metaLine) == 392);
    static_assert(offsetof(EhFrameTable, metaNames) == 400);
    static_assert(offsetof(EhFrameTable, metaClose) == 408);
    static_assert(offsetof(EhFrameTable, metaInterpreter) == 416);
    static_assert(offsetof(EhFrameTable, badLiteSize) == 424);
    static_assert(offsetof(EhFrameTable, raiser) == 432);
    static_assert(offsetof(EhFrameTable, setStackGrow) == 440);
    static_assert(offsetof(EhFrameTable, callRaiser) == 448);
    static_assert(offsetof(EhFrameTable, setMessage) == 456);
    static_assert(offsetof(EhFrameTable, oomDump) == 464);
    static_assert(offsetof(EhFrameTable, recordLite) == 472);
    static_assert(offsetof(EhFrameTable, guardExpand) == 480);
    static_assert(offsetof(EhFrameTable, adjustedSize) == 488);
    static_assert(offsetof(EhFrameTable, sofReentered) == 496);
    static_assert(offsetof(EhFrameTable, dumpLock) == 504);
    static_assert(offsetof(EhFrameTable, dumpLine) == 512);
    static_assert(offsetof(EhFrameTable, dumpFrame) == 520);
    static_assert(offsetof(EhFrameTable, traceOpen) == 528);
    static_assert(offsetof(EhFrameTable, traceClose) == 536);
    static_assert(offsetof(EhFrameTable, noPending) == 544);
    static_assert(offsetof(EhFrameTable, dispatchUncaught) == 552);
};
#pragma clang diagnostic pop

static_assert(static_cast<int>(FrameType::UNKNOWN) == 0 && static_cast<int>(FrameType::MANAGED) == 1 &&
              static_cast<int>(FrameType::N2C_STUB) == 2 && static_cast<int>(FrameType::C2N_STUB) == 3 &&
              static_cast<int>(FrameType::RUNTIME) == 4 && static_cast<int>(FrameType::SAFEPOINT) == 5 &&
              static_cast<int>(FrameType::C2R_STUB) == 6 && static_cast<int>(FrameType::NATIVE) == 7 &&
              static_cast<int>(FrameType::STACKGROW) == 8 && static_cast<int>(FrameType::EXSLUSIVE) == 9);
static_assert(static_cast<int>(FrameType::INTERPRETER) == 10 && static_cast<int>(FrameType::INTERPRETER_C2I) == 11 &&
              static_cast<int>(FrameType::INTERPRETER_I2I) == 12 &&
              static_cast<int>(FrameType::INTERPRETER_I2N) == 13 &&
              static_cast<int>(FrameType::RETURN_SAFEPOINT) == 14);
static_assert(static_cast<int>(UnwindContextStatus::RELIABLE) == 1 &&
              static_cast<int>(UnwindContextStatus::RISKY) == 2);
static_assert(static_cast<int>(ExceptionWrapper::ExceptionType::UNKNOWN) == 0 &&
              static_cast<int>(ExceptionWrapper::ExceptionType::OUT_OF_MEMORY) == 1 &&
              static_cast<int>(ExceptionWrapper::ExceptionType::STACK_OVERFLOW) == 2 &&
              static_cast<int>(ExceptionWrapper::ExceptionType::INCOMPATIBILE_PACKAGE) == 4 &&
              static_cast<int>(ExceptionWrapper::ExceptionType::LOCAL_REGION_OUT_OF_MEMORY) == 5);
static_assert(ExceptionManager::OOM == 0 && ExceptionManager::SOF == 1 && ExceptionManager::OOMR == 2 &&
              ExceptionManager::INCOMP == 3 && ExceptionManager::LOCAL_REGION_OOM == 4);
static_assert(static_cast<int>(SofStackFlag::TOP_FOLDED) == 1 && static_cast<int>(SofStackFlag::BOTTOM_FOLDED) == 2);
static_assert(INTERPRETED_FRAME_FDESC == 0);

// rt_eh reads a `std::vector` as {begin, end, ...}. The members are private, so check an instance.
static void CheckVectorLayout()
{
    std::vector<FrameInfo> frames(2);
    void* words[2];
    static_assert(sizeof(words) <= sizeof(frames));
    __builtin_memcpy(words, &frames, sizeof(words));
    CHECK_DETAIL(words[0] == frames.data() && words[1] == frames.data() + 2, "rt_eh does not know this vector layout");
}

void BindEhFrameTable()
{
    CheckVectorLayout();
    // The slot sits at a fixed distance from any frame address; measure it on a dummy one.
    alignas(16) static char frame[2 * sizeof(N2CSlotData) + sizeof(FrameAddress)];
    auto* fa = reinterpret_cast<FrameAddress*>(frame + 2 * sizeof(FrameAddress));
    static EhFrameTable table;
    table = {
        &unwindPCForN2CStub,
        &unwindPCForExclusiveStubFull,
        { &unwindPCForExclusiveStubStart, &unwindPCForExclusiveStubEnd },
        { &unwindPCForC2NStubStart, &unwindPCForC2NStubEnd },
        { &unwindPCForC2NFailureStart, &unwindPCForC2NFailureEnd },
        { &unwindPCForStackGrowStubStart, &unwindPCForStackGrowStubEnd },
        { &unwindPCForC2RStubStart, &unwindPCForC2RStubEnd },
        { &unwindPCForSafepointHandlerStubStart, &unwindPCForSafepointHandlerStubEnd },
        { &unwindPCForReturnSafepointHandlerStubStart, &unwindPCForReturnSafepointHandlerStubEnd },
        reinterpret_cast<char*>(N2CFrame::GetSlotData(fa)) - reinterpret_cast<char*>(fa),
        &StackManager::interpreterSoStartAddr,
        &StackManager::interpreterSoEndAddr,
        IsManagedHook,
        IsC2IHook,
        IsI2IHook,
        IsI2NHook,
        ResolveProcInfoHook,
        BadN2COrderHook,
        ExceptionWrapperHook,
        StackGuardRecoverHook,
        reinterpret_cast<const void*>(&RestoreContextForEH),
        CallerSPHook,
        ThreadContextHook,
        OnIterationHook,
        PushFrameHook,
        ThrowOwnerHook,
        ReportHook,
        ClearEhFramesHook,
        DispatchHook,
        PushEhFrameHook,
        PushInterpreterFrameHook,
        PendingWrapperHook,
        GrowLiteHook,
        InterpreterLiteHook,
        RecordManagedHook,
        RecordStubHook,
        RecordCalleeSavedHook,
        CheckRootsHook,
        PushElementHook,
        PopElementHook,
        MetaOpenHook,
        MetaBindHook,
        MetaLineHook,
        MetaNamesHook,
        MetaCloseHook,
        MetaInterpreterHook,
        BadLiteSizeHook,
        EhRaiseServices::Raiser,
        EhRaiseServices::SetStackGrow,
        EhRaiseServices::CallRaiser,
        EhRaiseServices::SetMessage,
        EhRaiseServices::OomDump,
        EhRaiseServices::RecordLite,
        EhRaiseServices::GuardExpand,
        EhRaiseServices::AdjustedSize,
        EhRaiseServices::SofReentered,
        EhRaiseServices::DumpLock,
        EhRaiseServices::DumpLine,
        EhRaiseServices::DumpFrame,
        EhRaiseServices::TraceOpen,
        EhRaiseServices::TraceClose,
        EhRaiseServices::NoPending,
        EhRaiseServices::DispatchUncaught,
    };
    _CN5rt_eh16ehBindFrameTableHm(reinterpret_cast<uint64_t>(&table));
}
} // namespace MapleRuntime
