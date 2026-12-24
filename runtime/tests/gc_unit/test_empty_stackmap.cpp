// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
// HotSpot safepoint.cpp:777-778 and codeBlob.cpp:224: managed frames have
// metadata; an empty root set is distinct from a missing map.
#include <cstdio>
#include <csignal>
#include <memory>
#include <string>
#include "CangjieRuntime.h"
#include "Common/Runtime.h"
#include "Mutator/MutatorManager.h"
#include "StackManager.h"
#include "Exception/Exception.h"
#include "Exception/EhFrameInfo.h"
#include "Heap/z/zAddress.hpp"
#include "Heap/z/zStackWatermark.hpp"
#include "Mutator/ThreadLocal.h"
#include "StackMap/StackMap.h"
#include "UnwindStack/StackFrameCursor.h"
#include "UnwindStack/StackGrowStackInfo.h"
#include "gc_unittest.hpp"
#if defined(__linux__)
#include "gc_managed_code_fixture.hpp"
#endif
#include "stack_map_config_scope.hpp"
#if defined(__linux__)
#include <sys/wait.h>
#include <unistd.h>
#include <sys/syscall.h>

// CompilerCalls.h also defines alias bodies, so declare the existing C ABI.
extern "C" bool MCC_StartCpuProfiling();
extern "C" bool MCC_StopCpuProfiling(int fd);
using namespace MapleRuntime;
namespace {
// The profiler thread visits an empty manager; the stack/profile entry points
// and their serialized result are supplied by the linked product SO.
class ProfileRuntime final : public Runtime {
public:
    explicit ProfileRuntime(MutatorManager& manager) { mutatorManager = &manager; runtime = this; }
    ~ProfileRuntime() override { runtime = nullptr; }
    RuntimeParam GetRuntimeParam() const override { return RuntimeParam {}; }
    void SetGCThreshold(uint64_t) override {}
};
struct Metadata {
    uint32_t unmappedCode[4] = {};
    int32_t descriptor[8] = {};
    alignas(Uptr) uint8_t stackmap[64] = {};
    // Start PC: unmapped data unless a descriptor is published in the managed code map.
    uint32_t* code = unmappedCode;
};
enum class Entry {
    HEAD,
    PROLOGUE,
    EH,
    RETURN,
    CALLER_SP,
    PROFILE,
    PROFILE_EMPTY,
    FRAME_ENTRY,
    PROCESS_MANAGED_FRAME,
    WATERMARK_PROCESS_FRAME,
    STACK_GROW,
    METHOD_MAP,
    UPDATE_REG_MAP,
};

void CheckMetadata(Entry entry, bool descriptorPresent, bool stackmapPresent, const char* message,
                   bool zeroRootRow = false, bool miss = false, const char* detail = nullptr,
                   bool rowAtOffset4 = false)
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
        static Metadata image;
        if (stackmapPresent) {
            image.descriptor[0] = reinterpret_cast<char*>(image.stackmap) - reinterpret_cast<char*>(image.descriptor);
        }
        if (zeroRootRow) {
            // Three prologue varints, then one row with four zero indices.
            // All small varints occupy four bits. Register/slot/line tables are empty.
            image.stackmap[1] = 0x10; // record count = 1
            image.stackmap[2] = 0x11; // reg/slot index widths = 1
            image.stackmap[3] = 0x11; // line/derived index widths = 1
            if (rowAtOffset4) {
                // With STACK_GROW_OFF, PC_OFF begins at byte 4 bit 4 (36 bits after header start).
                image.stackmap[4] = 0x40;
            }
        }
#if defined(__linux__)
        if (descriptorPresent) {
            image.code = GcUnitManagedCode::LinkSyntheticManagedCode(image.descriptor);
        }
#endif
        const Uptr pc = reinterpret_cast<Uptr>(image.code);
        if (entry == Entry::CALLER_SP) {
            std::fprintf(stderr, "METADATA_INPUT startPC=%p ip=%p\n", image.code, image.code + 1);
        }
        if (entry == Entry::HEAD) {
            const auto head = CompressedStackMapHead::GetStackMapHead(pc, nullptr, pc + 4);
            if (head.GetInvalidReason(pc, pc + 4) != StackMapInvalidReason::ZERO_ENTRIES) { _exit(3); }
        } else if (entry == Entry::PROLOGUE) {
            const FramePrologue prologue(stackmapPresent ? reinterpret_cast<Uptr*>(image.stackmap) : nullptr);
            if (prologue.GetFrameSize() != 0 || prologue.GetSavedRegisterCount() != 0) { _exit(3); }
        } else if (entry == Entry::EH) {
            FrameInfo frame(image.code);
            frame.mFrame.SetIP(image.code + 1);
            FrameAddress address {};
            frame.mFrame.SetFA(&address);
            ExceptionWrapper exception;
            EHFrameInfo eh(frame, exception);
            CalleeSavedRegisterContext context {};
            eh.RestoreToCallerContext(context);
        } else if (entry == Entry::PROFILE || entry == Entry::PROFILE_EMPTY) {
#if defined(__x86_64__)
            struct { FrameAddress frame; FrameAddress anchor; } stack {};
            stack.frame.callerFrameAddress = &stack.anchor;
            UnwindContext context;
            context.frameInfo.mFrame.SetFA(&stack.frame);
            context.frameInfo.mFrame.SetIP(image.code + 1);
            context.anchorFA = reinterpret_cast<uint32_t*>(entry == Entry::PROFILE ? &stack.anchor : &stack.frame);
            MutatorManager manager;
            ProfileRuntime runtime(manager);
            const int fd = syscall(SYS_memfd_create, "metadata-profile", 0);
            if (fd < 0 || !MCC_StartCpuProfiling()) { _exit(4); }
            StackManager::PrintStackTraceForCpuProfile(&context, 1266);
            if (!MCC_StopCpuProfiling(fd)) { _exit(4); }
            char json[4096] {};
            const auto n = pread(fd, json, sizeof(json) - 1, 0);
            close(fd);
            std::fprintf(stderr, "PROFILE_RESULT bytes=%zd %s\n", n, json);
            // The public serializer must expose the posted empty sample, not
            // merely successful return from the producer or an untouched queue.
            if (n <= 0 || std::string(json).find("\"samples\":[3]") == std::string::npos) { _exit(3); }
#else
            _exit(125);
#endif
        } else if (entry == Entry::CALLER_SP) {
            FrameInfo frame(image.code);
            frame.SetFrameType(FrameType::MANAGED);
            frame.mFrame.SetIP(image.code + 1);
            FrameAddress address {};
            frame.mFrame.SetFA(&address);
            const auto actual = frame.CallerSP();
            const auto expected = descriptorPresent ? reinterpret_cast<Uptr>(&address) + sizeof(FrameAddress) : 0;
            std::fprintf(stderr, "CALLER_SP actual=%p expected=%p assertion-executed\n",
                         reinterpret_cast<void*>(actual), reinterpret_cast<void*>(expected));
            if (actual != expected) { _exit(3); }
        } else if (entry == Entry::FRAME_ENTRY) {
            const GcUnit::StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_OFF);
            FrameInfo frame(image.code);
            frame.SetFrameType(FrameType::MANAGED);
            frame.mFrame.SetIP(image.code + (miss ? 1 : 0));
            FrameAddress address {};
            frame.mFrame.SetFA(&address);
            ElfUnloadQuiescence::ReadScope reader;
            const auto descriptor = StackMapBuilder::GetFrameDescriptor(frame);
            if (descriptor == nullptr) { _exit(3); }
            const auto decoded = StackMapBuilder::GetFrameEntry(frame, descriptor);
            if (!decoded.IsValid()) { _exit(3); }
        } else if (entry == Entry::PROCESS_MANAGED_FRAME) {
            const GcUnit::StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_OFF);
            FrameInfo frame(image.code);
            frame.SetFrameType(FrameType::MANAGED);
            frame.mFrame.SetIP(image.code + (miss ? 1 : 0));
            FrameAddress address {};
            frame.mFrame.SetFA(&address);
            RegSlotsMap regSlotsMap;
            auto mutator = std::make_unique<Mutator>();
            size_t visited = 0;
            RootVisitor visitor = [&visited](RootSlot&) { ++visited; };
            StackFrameCursor::ProcessManagedFrame(visitor, nullptr, regSlotsMap, frame, *mutator);
            if (visited != 0) { _exit(3); }
        } else if (entry == Entry::WATERMARK_PROCESS_FRAME) {
            const GcUnit::StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_OFF);
            struct alignas(16) SyntheticStack {
                uintptr_t words[16] {};
                FrameAddress frame {};
            } stack;
            auto owner = std::make_unique<Mutator>();
            ThreadLocal::GetThreadLocalData()->SetMutator(owner.get());
            auto& context = owner->GetUnwindContext();
            context.frameInfo.mFrame.SetFA(&stack.frame);
            context.frameInfo.mFrame.SetIP(image.code + (miss ? 1 : 0));
            context.frameInfo.mFrame.SetSP(reinterpret_cast<uintptr_t>(&stack.words[1]));
            context.SetUnwindContextStatus(UnwindContextStatus::RISKY);
            owner->SetManagedContext(true);
            owner->SetStackTopAddr(reinterpret_cast<uintptr_t>(&stack));
            owner->SetStackSize(sizeof(stack));
            const uint32_t savedEpoch = *ZPointerStoreGoodMaskLowOrderBitsAddr;
            *ZPointerStoreGoodMaskLowOrderBitsAddr = savedEpoch == 7 ? 8 : 7;
            StackWatermarkSet::on_safepoint(*owner);
            if (!owner->GetStackWatermark().processing_started() || !owner->GetStackWatermark().IsDone()) { _exit(3); }
        } else if (entry == Entry::STACK_GROW) {
            const GcUnit::StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_OFF);
            FrameInfo frame(image.code);
            frame.SetFrameType(FrameType::MANAGED);
            frame.mFrame.SetIP(image.code + (miss ? 1 : 0));
            FrameAddress address {};
            frame.mFrame.SetFA(&address);
            RegSlotsMap regSlotsMap;
            auto mutator = std::make_unique<Mutator>();
            size_t visited = 0;
            StackPtrVisitor visitor = [&visited](ObjectRef&) { ++visited; };
            DerivedPtrVisitor derived = [&visited](BasePtrType, DerivedSlot&) { ++visited; };
            StackGrowStackInfo info(&mutator->GetUnwindContext());
            info.RecordStackPtrsImpl(visitor, visitor, derived, regSlotsMap, frame, *mutator);
            if (visited != 0) { _exit(3); }
        } else if (entry == Entry::METHOD_MAP) {
            const GcUnit::StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_OFF);
            StackMapBuilder builder(pc, pc + (miss ? 4 : 0), 0, reinterpret_cast<uint64_t*>(image.descriptor));
            MethodMap methodMap = builder.Build<MethodMap>();
            const uint32_t lineNumber = methodMap.IsValid() ? methodMap.GetLineNum() : 0;
            if (methodMap.IsValid() || lineNumber != 0) { _exit(3); }
        } else if (entry == Entry::UPDATE_REG_MAP) {
            const GcUnit::StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_OFF);
            FrameInfo frame(image.code);
            frame.SetFrameType(FrameType::MANAGED);
            frame.mFrame.SetIP(image.code + (miss ? 1 : 0));
            FrameAddress address {};
            frame.mFrame.SetFA(&address);
            std::vector<FrameInfo> frames { frame };
            StackFrameStream stream(frames);
            stream.Start();
            stream.Next();
            if (!stream.IsDone()) { _exit(3); }
        } else {
#if defined(__x86_64__)
            const GcUnit::StackMapConfigScope mapConfig(StackGrowConfig::STACK_GROW_OFF);
            alignas(16) uintptr_t storage[64] {};
            auto* fp = &storage[56];
            fp[-10] = pc; // r10=startPC in the real return stub ABI
            fp[-11] = pc + (miss ? 4 : 0); // r11=sitePC
            MachineFrame machine;
            machine.SetFA(reinterpret_cast<FrameAddress*>(fp));
            machine.SetSP(reinterpret_cast<uintptr_t>(storage));
            FrameInfo frame(machine, FrameType::RETURN_SAFEPOINT);
            StackFrameCursor::ReturnRegisterRoots roots;
            StackFrameCursor::CollectReturnRegisterRoots(frame, roots);
            if (!roots.empty()) { _exit(3); }
#else
            _exit(125);
#endif
        }
        _exit(0);
    }
    close(output[1]);
    std::string transcript;
    char buffer[512];
    ssize_t count;
    while ((count = read(output[0], buffer, sizeof(buffer))) > 0) { transcript.append(buffer, count); }
    close(output[0]);
    int status = 0;
    GC_EXPECT_EQ(waitpid(child, &status, 0), child);
    std::fwrite(transcript.data(), 1, transcript.size(), stderr);
    bool target = message == nullptr ? status == 0 :
        WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT && transcript.find(message) != std::string::npos;
    if (message != nullptr && entry != Entry::PROLOGUE) {
        target = target && transcript.find("startPC=") != std::string::npos && transcript.find("ip=") != std::string::npos;
    }
    if (detail != nullptr) {
        target = target && transcript.find(detail) != std::string::npos;
    }
    std::fprintf(stderr, "METADATA_TARGET entry=%d desc=%d map=%d status=%d target=%d assertion-executed\n",
                 int(entry), descriptorPresent, stackmapPresent, status, target);
    GC_EXPECT_TRUE(target);
}
}
GC_TEST(ManagedMetadata, HeadAbsentDescriptor) { CheckMetadata(Entry::HEAD, false, false, "managed frame missing funcdesc"); }
GC_TEST(ManagedMetadata, HeadAbsentStackMap) { CheckMetadata(Entry::HEAD, true, false, "managed frame missing stackmap"); }
GC_TEST(ManagedMetadata, HeadPresent) { CheckMetadata(Entry::HEAD, true, true, nullptr); }
GC_TEST(ManagedMetadata, PrologueAbsent) { CheckMetadata(Entry::PROLOGUE, true, false, "FramePrologue missing stackmap"); }
GC_TEST(ManagedMetadata, ProloguePresent) { CheckMetadata(Entry::PROLOGUE, true, true, nullptr); }
GC_TEST(ManagedMetadata, EhAbsentDescriptor) { CheckMetadata(Entry::EH, false, false, "managed frame missing funcdesc"); }
GC_TEST(ManagedMetadata, EhAbsentStackMap) { CheckMetadata(Entry::EH, true, false, "managed frame missing stackmap"); }
GC_TEST(ManagedMetadata, EhPresent) { CheckMetadata(Entry::EH, true, true, nullptr); }
GC_TEST(ManagedMetadata, FrameEntryZeroEntries)
{
    CheckMetadata(Entry::FRAME_ENTRY, true, true, "managed frame missing stackmap entry", false, false,
                  "off=0x0 reason=1 records=0");
}
GC_TEST(ManagedMetadata, FrameEntryPcMiss)
{
    CheckMetadata(Entry::FRAME_ENTRY, true, true, "managed frame missing stackmap entry", true, true,
                  "off=0x4 reason=2 records=1");
}
GC_TEST(ManagedMetadata, FrameEntryZeroRoots)
{
    CheckMetadata(Entry::FRAME_ENTRY, true, true, nullptr, true, false);
}
GC_TEST(ManagedMetadata, ProcessManagedFrameZeroEntries)
{
    CheckMetadata(Entry::PROCESS_MANAGED_FRAME, true, true, "managed frame missing stackmap entry", false, false,
                  "off=0x0 reason=1 records=0");
}
GC_TEST(ManagedMetadata, ProcessManagedFramePcMiss)
{
    CheckMetadata(Entry::PROCESS_MANAGED_FRAME, true, true, "managed frame missing stackmap entry", true, true,
                  "off=0x4 reason=2 records=1");
}
GC_TEST(ManagedMetadata, ProcessManagedFrameZeroRoots)
{
    CheckMetadata(Entry::PROCESS_MANAGED_FRAME, true, true, nullptr, true, false);
}
GC_TEST(ManagedMetadata, WatermarkProcessFrameZeroEntries)
{
    CheckMetadata(Entry::WATERMARK_PROCESS_FRAME, true, true, "managed frame missing stackmap entry", false, true,
                  "off=0x4 reason=1 records=0");
}
GC_TEST(ManagedMetadata, WatermarkProcessFramePcMiss)
{
    CheckMetadata(Entry::WATERMARK_PROCESS_FRAME, true, true, "managed frame missing stackmap entry", true, true,
                  "off=0x4 reason=2 records=1");
}
GC_TEST(ManagedMetadata, WatermarkProcessFrameZeroRoots)
{
    CheckMetadata(Entry::WATERMARK_PROCESS_FRAME, true, true, nullptr, true, true, nullptr, true);
}
GC_TEST(ManagedMetadata, StackGrowZeroEntries)
{
    CheckMetadata(Entry::STACK_GROW, true, true, "managed frame missing stackmap entry", false, false,
                  "off=0x0 reason=1 records=0");
}
GC_TEST(ManagedMetadata, StackGrowPcMiss)
{
    CheckMetadata(Entry::STACK_GROW, true, true, "managed frame missing stackmap entry", true, true,
                  "off=0x4 reason=2 records=1");
}
GC_TEST(ManagedMetadata, StackGrowZeroRoots)
{
    CheckMetadata(Entry::STACK_GROW, true, true, nullptr, true, false);
}
GC_TEST(ManagedMetadata, MethodMapZeroEntriesGraceful)
{
    CheckMetadata(Entry::METHOD_MAP, true, true, nullptr, false, true);
}
GC_TEST(ManagedMetadata, MethodMapPcMissGraceful)
{
    CheckMetadata(Entry::METHOD_MAP, true, true, nullptr, true, true);
}
GC_TEST(ManagedMetadata, UpdateRegisterMapZeroEntriesGraceful)
{
    CheckMetadata(Entry::UPDATE_REG_MAP, true, true, nullptr, false, true);
}
GC_TEST(ManagedMetadata, UpdateRegisterMapPcMissGraceful)
{
    CheckMetadata(Entry::UPDATE_REG_MAP, true, true, nullptr, true, true);
}
#if defined(__x86_64__)
GC_TEST(ManagedMetadata, ProfileAbsentDescriptor) { CheckMetadata(Entry::PROFILE, false, false, nullptr); }
GC_TEST(ManagedMetadata, ProfileEmpty) { CheckMetadata(Entry::PROFILE_EMPTY, false, false, nullptr); }
GC_TEST(ManagedMetadata, ReturnAbsentDescriptor) { CheckMetadata(Entry::RETURN, false, false, "return frame missing funcdesc"); }
GC_TEST(ManagedMetadata, ReturnZeroEntries) { CheckMetadata(Entry::RETURN, true, true, "return frame missing stackmap entry"); }
GC_TEST(ManagedMetadata, ReturnPcMiss) { CheckMetadata(Entry::RETURN, true, true, "return frame missing stackmap entry", true, true); }
GC_TEST(ManagedMetadata, ReturnZeroRoots) { CheckMetadata(Entry::RETURN, true, true, nullptr, true); }
#endif
#if defined(__aarch64__)
GC_TEST(ManagedMetadata, CallerSpAbsentStackMap) { CheckMetadata(Entry::CALLER_SP, true, false, "managed frame missing stackmap"); }
GC_TEST(ManagedMetadata, CallerSpPresent) { CheckMetadata(Entry::CALLER_SP, true, true, nullptr); }
GC_TEST(ManagedMetadata, CallerSpNative) { CheckMetadata(Entry::CALLER_SP, false, false, nullptr); }
#endif
#endif

#if defined(_WIN64)
#include "Loader/BinaryFile/CjFile/CjFileMeta.h"
#include "os/Windows/UnwindWin.h"
#include <windows.h>
#include <cstdlib>
using namespace MapleRuntime;
extern "C" void MetadataNoDescriptor();
extern "C" void MetadataNoMap();
extern "C" void MetadataPresent();
extern "C" U32 MetadataNoMapDesc[];
extern "C" const CompactFuncMapEntryV3 MetadataPresentRecord;
namespace {
void CheckWindowsMetadata(bool caller, int kind)
{
    // These are real PE functions with .pdata/.xdata. Never execute their
    // synthetic managed code: the product's PE lookup consumes it as input.
    auto function = kind == 0 ? MetadataNoDescriptor : kind == 1 ? MetadataNoMap : MetadataPresent;
    const Uptr pc = reinterpret_cast<Uptr>(function);
    const Uptr ip = pc + 2;
    // For the missing descriptor case the IP is managed but there is no
    // record at the .pdata entry. Both exact and return IPs are in range.
    static struct {
        CJFileHeaderV2 header {};
        TableRangeV2 codeMap {};
        TableRangeV2 compactMap {};
        ElfUnloadQuiescence::ImageAddressMap::Function record {};
        U32 interiorDesc[8] { 0, 2 };
    } image;
    image.header.magic = CJ_METADATA_MAGIC;
    image.header.version = CJ_METADATA_VERSION_V2;
    image.header.flags = CJ_HEADER_FLAG_MANAGED_CODE_MAP | CJ_HEADER_FLAG_COMPACT_FUNC_MAP;
    image.compactMap = { reinterpret_cast<Uptr>(&MetadataPresentRecord),
                         reinterpret_cast<Uptr>(&MetadataPresentRecord + 1) };
    // Only V3 supplies MetadataPresent. The missing-metadata cases also
    // exercise a V2 record alongside the compact PE record.
    if (kind != 2) {
        image.codeMap = { reinterpret_cast<Uptr>(&image.record), reinterpret_cast<Uptr>(&image.record + 1) };
        image.record = { kind == 0 ? pc + 1 : pc,
                         reinterpret_cast<Uptr>(kind == 0 ? image.interiorDesc : MetadataNoMapDesc) };
    }
    WinModuleManager modules;
    modules.Init();
    ElfUnloadQuiescence::LinkImage(reinterpret_cast<Uptr>(&image.header));
    alignas(16) Uptr storage[16] {};
    FrameAddress callerFrame {};
    FrameAddress currentFrame {};
    currentFrame.returnAddress = reinterpret_cast<uint32_t*>(ip);
    currentFrame.callerFrameAddress = &callerFrame;
    MachineFrame machine;
    machine.SetFA(&currentFrame);
    machine.SetIP(reinterpret_cast<uint32_t*>(ip));
    storage[0] = reinterpret_cast<Uptr>(&callerFrame);
    std::fprintf(stderr, "METADATA_INPUT startPC=%p ip=%p\n",
                 reinterpret_cast<void*>(pc), reinterpret_cast<void*>(ip));
    std::fflush(stderr);
    FrameInfo result;
    if (caller) {
        auto status = UnwindContextStatus::RELIABLE;
        result = GetCallerFrameInfo(modules, machine, status);
    } else {
        result = GetCurFrameInfo(modules, ip, reinterpret_cast<Uptr>(&storage[2]));
    }
    std::fprintf(stderr, "WINDOWS_FRAME actual=%p expected=%p assertion-executed\n",
                 result.mFrame.GetFA(), &callerFrame);
    GC_EXPECT_TRUE(result.mFrame.GetFA() == &callerFrame);
}
}
GC_COMPONENT_TEST(ManagedMetadata, WinCurrentAbsentDescriptor) { CheckWindowsMetadata(false, 0); }
GC_COMPONENT_TEST(ManagedMetadata, WinCurrentAbsentStackMap) { CheckWindowsMetadata(false, 1); }
GC_COMPONENT_TEST(ManagedMetadata, WinCurrentPresent) { CheckWindowsMetadata(false, 2); }
GC_COMPONENT_TEST(ManagedMetadata, WinCallerAbsentDescriptor) { CheckWindowsMetadata(true, 0); }
GC_COMPONENT_TEST(ManagedMetadata, WinCallerAbsentStackMap) { CheckWindowsMetadata(true, 1); }
GC_COMPONENT_TEST(ManagedMetadata, WinCallerPresent) { CheckWindowsMetadata(true, 2); }
#endif
