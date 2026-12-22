// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

#ifndef MRT_ELF_UNLOAD_QUIESCENCE_H
#define MRT_ELF_UNLOAD_QUIESCENCE_H

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <memory>
#include <vector>
#include <shared_mutex>
#include <unordered_set>
#include <type_traits>

#include "Base/Types.h"
#include "Loader/NativeImageRetention.h"

namespace MapleRuntime {

// ZGC zUnload.cpp:126-173 / zGeneration.cpp:1330-1388:
// unlink first, rendezvous every observer, then purge the backing storage.
//
// A ReadScope covers the complete use of metadata obtained from an image. An
// UnloadScope closes admission before product registries are unlinked and its
// Synchronize() waits for every reader admitted before that cut. New readers
// wait for the unload to finish and therefore can only observe the post-unlink
// registries.
class ElfUnloadQuiescence final {
    friend class ElfUnloadQuiescenceTest;
    friend class CJFileLoader;
    friend class LoaderManager;
public:
    // Native capability, not a runtime option. Staged platform producers must
    // establish exact-image retention before their readers can bypass admission.
    static constexpr bool RetainsNativeImages()
    {
#if defined(__APPLE__) || defined(_WIN64) || defined(__ANDROID__) || defined(__OHOS__) || (defined(__linux__) && defined(__GLIBC__))
        return true;
#else
        return false;
#endif
    }
#ifdef MRT_TESTABLE_INTERNALS
    enum class SlotEvent { LINKED, ADMITTED, COUNTER_ADMITTED, COUNTED, DRAIN_CHECK, DRAINED, RETIRED };
    using SlotObserver = void (*)(SlotEvent, const void*, U64);
    static void SetSlotObserverForTest(SlotObserver observer);
#endif
    struct ImageAddressMap {
        struct Range { Uptr start; size_t size; bool executable; bool readable { true }; };
        // LLVM __CJ_METADATA,__cjfuncmap: relocated address pairs, sorted on load.
        struct Function { Uptr startPC; Uptr descriptor; };
        static void SortFunctionDescriptors(std::vector<Function>& entries);
        static Uptr LookupFunctionDescriptor(const std::vector<Function>& entries,
                                             Uptr startPC, Uptr hintDescriptor = 0);
        Uptr metadata { 0 };
        Uptr identity { 0 };
        U64 generation { 0 };
        bool retained { false };
        // Apple keeps a native reference as well as NODELETE: mapping lifetime
        // alone does not prevent native fini/registry removal at refcount zero.
        void* nativeReference { nullptr };
        std::vector<Range> ranges;
        // Sorted by {startPC, descriptor}. Only validated records are published.
        struct FunctionRange { Uptr startPC; Uptr endPC; Uptr descriptor; };
        std::vector<FunctionRange> functionRanges;
        Uptr maxPC { 0 };

        static constexpr unsigned FUNC_BUCKET_SHIFT = 12;
        static constexpr unsigned FUNC_SUBBUCKET_SHIFT = 8;
        static constexpr size_t FUNC_BUCKET_MIN_FUNCS = 16;
        static constexpr size_t FUNC_BUCKET_MAX_BUCKETS = 1u << 20;
        struct FuncBucket { U32 idx; U8 subbuckets[16]; };
        static_assert(sizeof(FuncBucket) == 20, "function index bucket size");
        std::vector<FuncBucket> funcBuckets;

        void BuildFunctionRanges(std::vector<Function>& functions);
        bool ContainsRange(Uptr address, size_t size, bool codeOnly = false, bool requireRead = true) const;
        // The range containing key, or nullptr. Records sharing one startPC
        // (uncoalesced Mach-O) resolve to the lowest descriptor address.
        const FunctionRange* FindFunctionRange(Uptr key) const;
        Uptr FindFunctionDescriptor(Uptr startPC, Uptr hintDescriptor = 0) const;
        bool Contains(Uptr address, bool codeOnly = false) const;

    private:
        void BuildFunctionBuckets();
        const FunctionRange* FindStartGroup(Uptr key) const;
    };
    enum class ReaderKind : U8 {
        GENERIC,
        GC_STACK_ENTRY,
    };

    class [[maybe_unused]] ReadScope final {
    public:
#if defined(__APPLE__) || defined(_WIN64) || defined(__ANDROID__) || defined(__OHOS__) || (defined(__linux__) && defined(__GLIBC__))
        // Trivial even in Debug/O0: an empty user-provided inline constructor
        // can still become a call when inlining is disabled. Publication has
        // already retained the complete metadata dependency closure here.
        ReadScope() = default;
        ~ReadScope() = default;
#else
        explicit ReadScope(ReaderKind kind = ReaderKind::GENERIC)
        {
            if (!RetainsNativeImages()) {
                Enter(kind);
            }
        }
        ~ReadScope()
        {
            if (!RetainsNativeImages()) {
                Exit();
            }
        }
#endif

        ReadScope(const ReadScope&) = delete;
        ReadScope& operator=(const ReadScope&) = delete;

    private:
        void Enter(ReaderKind kind);
        static void Exit();
        // Outermost admission and release; nested scopes never reach them.
        void AdmitOutermost();
        static void ReleaseOutermost();

    };

    class UnloadScope final {
    public:
        explicit UnloadScope(Uptr imageAddress);
        ~UnloadScope();

        UnloadScope(const UnloadScope&) = delete;
        UnloadScope& operator=(const UnloadScope&) = delete;

        void Synchronize();
        void OpenAdmission();

    private:
        std::unique_lock<std::mutex> writerLock;
        Uptr imageIdentity { 0 };
        bool synchronized { false };
        bool admissionOpen { false };
    };

    // A task entry found through FindCJSymbol remains a code reference from
    // queue insertion through the return from ExecuteCangjieStub. PendingTask
    // records that complete interval; CompletionScope closes its final removal
    // against an unload preflight.
    class TaskAdmissionScope;
    class PendingTask;
    class SharedTaskAdmissionScope final {
    public:
        SharedTaskAdmissionScope();
        ~SharedTaskAdmissionScope() = default;
        SharedTaskAdmissionScope(const SharedTaskAdmissionScope&) = delete;
        SharedTaskAdmissionScope& operator=(const SharedTaskAdmissionScope&) = delete;
    private:
        friend class PendingTask;
        static bool TryAcquire(void* scope);
        std::shared_lock<std::shared_timed_mutex> admissionLock;
    };

    class PendingTask final {
    public:
        explicit PendingTask(Uptr entryAddress);
        PendingTask(Uptr entryAddress, const SharedTaskAdmissionScope& admission);
        ~PendingTask();

        PendingTask(const PendingTask&) = delete;
        PendingTask& operator=(const PendingTask&) = delete;

        class CompletionScope final {
        public:
            explicit CompletionScope(PendingTask& task);
            ~CompletionScope() = default;

            CompletionScope(const CompletionScope&) = delete;
            CompletionScope& operator=(const CompletionScope&) = delete;
        };

    private:
        friend class TaskAdmissionScope;
        friend class ElfUnloadQuiescence;
        void MarkCompleted();

        Uptr entry { 0 };
        std::shared_ptr<const ImageAddressMap> image;
        bool pending { false };
    };

    // Serializes the pending-task check and active-frame preflight with task
    // submission/start. Public unload must drop this scope before the platform
    // close; the fini callback re-establishes its own admission.
    class TaskAdmissionScope final {
    public:
        TaskAdmissionScope();
        ~TaskAdmissionScope();

        TaskAdmissionScope(const TaskAdmissionScope&) = delete;
        TaskAdmissionScope& operator=(const TaskAdmissionScope&) = delete;

        bool HasPendingForImage(Uptr imageAddress) const;
        void WaitUntilNoPendingForImage(Uptr imageAddress) const;

    private:
        std::unique_lock<std::shared_timed_mutex> admissionLock;
    };

    // A purge authorization is image-specific and thread-bound. The public
    // unload entry creates it while holding its own pending/active preflight
    // and STW scopes; a direct platform callback must create the same proof
    // only after performing its own rendezvous.
    class PurgeAuthorizationScope final {
    public:
        explicit PurgeAuthorizationScope(Uptr imageAddress);
        PurgeAuthorizationScope(Uptr imageAddress, const TaskAdmissionScope& admission);
        ~PurgeAuthorizationScope();

        PurgeAuthorizationScope(const PurgeAuthorizationScope&) = delete;
        PurgeAuthorizationScope& operator=(const PurgeAuthorizationScope&) = delete;

    private:
        Uptr imageIdentity { 0 };
        Uptr previousImageIdentity { 0 };
        const TaskAdmissionScope* previousAdmission { nullptr };
    };

    // Outside exclusive admission: owners must be able to admit dependencies
    // while a direct unload waits. Caller must reacquire and recheck afterwards.
    static void WaitForPendingTasks(Uptr imageAddress);
    static void WaitForActiveFrameDrain();
    static void NotifyActiveFrameProgress();
    static bool BeginImageClosing(Uptr imageAddress);
    static void AbortImageClosing(Uptr imageAddress);
    // Native identity captured before platform unload; the metadata mapping
    // and dladdr result may both have disappeared by the time close commits.
    static void CommitImageClosing(Uptr imageIdentity);
    static bool IsImageClosing(Uptr imageAddress);
#ifdef _WIN64
    // Retain storage without publishing it in the address/metadata directory.
    static void RetainUnpublishedNativeImage(Uptr imageAddress);
#endif
    static std::shared_ptr<const ImageAddressMap> LinkImage(Uptr imageAddress);
    static std::shared_ptr<const ImageAddressMap> LinkImage(Uptr imageAddress, NativeImageRetainerV1 retainer);
    static void UnlinkImage(Uptr imageAddress);
    static bool IsLinkedAddress(Uptr address);
    // Lock-free exact managed-code recognition. Never dereferences image storage.
    static bool IsManagedAddress(Uptr address);
    static U64 UnlinkGeneration();
    // On reclaiming platforms callers must hold ReadScope through the last
    // use of either lookup's descriptor. Neither lookup admits a reader.
    // Descriptor of the function that starts exactly at startPC, or 0. Lock-free.
    static Uptr FindFunctionDescriptor(Uptr startPC, Uptr hintDescriptor = 0);
    struct ResolvedFunction { Uptr startPC; Uptr descriptor; };
    // Function containing pc, or {0, 0}. Lock-free, allocation-free and
    // signal-safe. A return address may equal the end of a function whose last
    // instruction is a call, so it is looked up as pc - 1; pass false for the
    // address of an instruction that has not executed (a faulting PC).
    static ResolvedFunction FindFunctionByPC(Uptr pc, bool isReturnAddress = true);
    static bool IsAddressInImage(Uptr address, Uptr imageAddress);
    static bool IsPurgeAuthorized(Uptr imageAddress);
    static bool HasCallerPurgeProtection();
    static bool CallerProtectionHasPendingForImage(Uptr imageAddress);
    static void AssertReaderActive()
    {
        // Published metadata has the same lifetime as its retained image.
        // A loader that can reclaim it must still admit a real reader.
        if (!RetainsNativeImages()) {
            CheckReaderActive();
        }
    }

private:
    static void CheckReaderActive();
    static constexpr U64 WRITER_BIT = U64 { 1 } << 63;
    static constexpr U64 READER_MASK = ~WRITER_BIT;

    static std::atomic<U64>& State();
    static void ReleaseCountedAdmission();
    static void ReleaseSlotAdmission(void* slot);
    static void CountSlotAdmissions();
    static std::mutex& WriterMutex();
    static std::mutex& DrainMutex();
    static std::condition_variable& DrainCondition();
    static std::shared_timed_mutex& TaskAdmissionMutex();
    static std::mutex& PendingTaskMutex();
    static std::condition_variable& PendingTaskCondition();
    static std::unordered_set<PendingTask*>& PendingTasks();
    static std::mutex& ClosingMutex();
    static std::unordered_set<Uptr>& ClosingIdentities();
    static Uptr ResolveImageIdentity(Uptr address);
    static std::shared_ptr<const ImageAddressMap> RegisteredImage(Uptr metadata);
    static std::shared_ptr<const ImageAddressMap> RegisteredImageForAddress(Uptr address);
    static Uptr RegisteredIdentity(Uptr metadata);
};

// This is a structural build obligation, not an optimization-level assumption.
static_assert(!ElfUnloadQuiescence::RetainsNativeImages() ||
                  (std::is_trivially_default_constructible<ElfUnloadQuiescence::ReadScope>::value &&
                   std::is_trivially_destructible<ElfUnloadQuiescence::ReadScope>::value),
              "process-lifetime metadata reads must not construct or destroy a reader token");

} // namespace MapleRuntime

#endif // MRT_ELF_UNLOAD_QUIESCENCE_H
