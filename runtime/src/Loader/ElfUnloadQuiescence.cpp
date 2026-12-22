// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

#include "Loader/ElfUnloadQuiescence.h"

#include <array>
#include <algorithm>
#include <chrono>
#include "Base/ImmortalWrapper.h"
#include <climits>
#include <cstring>
#include <condition_variable>
#include <new>
#include <thread>
#if defined(__linux__) || defined(__APPLE__)
#include <pthread.h>
#endif

#include "Base/Macros.h"
#include "Base/Panic.h"
#include "Common/ScopedObjectAccess.h"
#include "Loader/BinaryFile/CjFile/CjFileMeta.h"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/MFuncdesc.h"
#include "RuntimeConfig.h"
#include "schedule.h"
#include "waitqueue.h"

#ifdef _WIN64
#include <windows.h>
#else
#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#else
#include <link.h>
#include <sys/auxv.h>
#endif
#endif

namespace MapleRuntime {
namespace {
constexpr size_t MAX_LINKED_IMAGES = 4096;
struct AdmissionWaitqueue {
    Waitqueue queue {};
    AdmissionWaitqueue() { CHECK_DETAIL(WaitqueueNew(&queue) == 0, "ELF admission waitqueue creation failed"); }
};
Waitqueue* AdmissionWaiters()
{
    static AdmissionWaitqueue waiters;
    return &waiters.queue;
}
void WakeAdmissionWaiters()
{
    const int rc = WaitqueueWakeAll(AdmissionWaiters(), nullptr, nullptr);
    CHECK_DETAIL(rc == 0 || rc == ERRNO_QUEUE_IS_EMPTY, "ELF admission wake failed: %d", rc);
}
std::array<std::atomic<Uptr>, MAX_LINKED_IMAGES> linkedImages {};
// Repeated spawn PCs and descriptors are queried by every processor. Writers
// publish exact positive addresses under the directory mutex. Last unlink
// invalidates them under that same mutex, before another miss can refill.
constexpr size_t LINKED_ADDRESS_CACHE_SIZE = 256;
std::array<std::atomic<Uptr>, LINKED_ADDRESS_CACHE_SIZE> linkedAddresses {};
std::atomic<Uptr>& LinkedAddressSlot(Uptr address)
{
    return linkedAddresses[((address >> 3) ^ (address >> 12)) % linkedAddresses.size()];
}

struct ImageDirectory {
    std::mutex mutex;
    std::vector<std::shared_ptr<const ElfUnloadQuiescence::ImageAddressMap>> images;
};
ImageDirectory& ImageMaps()
{
    static ImmortalWrapper<ImageDirectory> maps;
    return *maps;
}

struct ManagedCodeIndex {
    using ImageMap = ElfUnloadQuiescence::ImageAddressMap;
    struct ImageSpan {
        Uptr minPC;
        Uptr maxPC;
        // Largest maxPC in imageSpans[0..this] bounds the search across overlapping spans.
        Uptr prefixMaxPC;
        std::shared_ptr<const ImageMap> image;
    };
    // Sorted by minPC. Each function table stays owned by its image.
    std::vector<ImageSpan> imageSpans;

    // Visits images whose span covers key in ascending minPC order until
    // visitor returns true.
    template<typename Visitor>
    bool VisitImages(Uptr key, Visitor&& visitor) const
    {
        const auto last = std::upper_bound(imageSpans.begin(), imageSpans.end(), key,
                                           [](Uptr value, const ImageSpan& span) { return value < span.minPC; });
        auto first = std::upper_bound(imageSpans.begin(), last, key,
                                      [](Uptr value, const ImageSpan& span) { return value < span.prefixMaxPC; });
        for (; first != last; ++first) {
            if (key < first->maxPC && visitor(*first->image)) { return true; }
        }
        return false;
    }
};

// Published snapshots are immutable and intentionally retained for the
// process lifetime. Readers borrow the image tables without copying a
// shared_ptr or touching mapped descriptors. Only writers allocate and lock.
std::atomic<const ManagedCodeIndex*> managedCodeIndex { nullptr };
static_assert(decltype(managedCodeIndex)::is_always_lock_free, "signal handlers require lock-free publication");

void PublishManagedCodeIndexLocked(const std::vector<std::shared_ptr<const ElfUnloadQuiescence::ImageAddressMap>>& images)
{
    using ImageSpan = ManagedCodeIndex::ImageSpan;
    auto* next = new ManagedCodeIndex();
    next->imageSpans.reserve(images.size());
    for (const auto& image : images) {
        if (!image->functionRanges.empty()) {
            next->imageSpans.push_back({ image->functionRanges.front().startPC, image->maxPC, 0, image });
        }
    }
    std::stable_sort(next->imageSpans.begin(), next->imageSpans.end(),
                     [](const ImageSpan& lhs, const ImageSpan& rhs) { return lhs.minPC < rhs.minPC; });
    Uptr prefixMaxPC = 0;
    for (auto& span : next->imageSpans) {
        prefixMaxPC = std::max(prefixMaxPC, span.maxPC);
        span.prefixMaxPC = prefixMaxPC;
    }
    managedCodeIndex.store(next, std::memory_order_release);
}
thread_local U32 readerDepth = 0;
thread_local bool unloadWriter = false;
thread_local Uptr unloadWriterImage = 0;
thread_local Uptr purgeAuthorizedImage = 0;
thread_local const ElfUnloadQuiescence::TaskAdmissionScope* purgeAdmission = nullptr;

// Distributed reader indicator for ReadScope admission. A reader publishes its
// own slot and then checks the writer bit (Dekker with UnloadScope), so the hot
// path writes only a thread-private cache line instead of one shared counter.
// UnloadScope folds every slot still active after it sets the writer bit into
// State(), so Synchronize() keeps draining on the single State() reader count.
// Slots are registered lazily and never block admission: when the registry is
// busy (another thread, a signal handler re-entering registration, or a forked
// child) the reader uses the State() counter directly.
constexpr U64 SLOT_IDLE = 0;
constexpr U64 SLOT_ACTIVE = 1;
constexpr U64 SLOT_COUNTED = 2;

struct alignas(64) ReaderSlot {
    std::atomic<U64> state { SLOT_IDLE };
    ReaderSlot* prev { nullptr };
    ReaderSlot* next { nullptr };
    bool linked { false };
};

struct ReaderSlotRegistry {
    std::mutex mutex;
    ReaderSlot* head { nullptr };
};

ReaderSlotRegistry& SlotRegistry()
{
    static ReaderSlotRegistry* registry = new ReaderSlotRegistry();
    return *registry;
}

thread_local ReaderSlot* readerSlot = nullptr;
thread_local bool readerSlotRetired = false;
thread_local bool readerUsesSlot = false;

#ifdef MRT_TESTABLE_INTERNALS
std::atomic<ElfUnloadQuiescence::SlotObserver> slotObserver { nullptr };
void ObserveSlot(ElfUnloadQuiescence::SlotEvent event, const void* slot, U64 value = 0)
{
    if (auto observer = slotObserver.load(std::memory_order_acquire)) {
        observer(event, slot, value);
    }
}
#endif

#if defined(__linux__) || defined(__APPLE__)
// Thread-exit retirement goes through a pthread key, not a C++ thread_local
// destructor: registering the latter takes the dynamic loader lock, which a
// concurrent dlclose may hold while an UnloadScope counts slot readers.
void RetireReaderSlot(void* value)
{
    auto* slot = static_cast<ReaderSlot*>(value);
    {
        auto& registry = SlotRegistry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        CHECK_DETAIL(slot->state.load(std::memory_order_relaxed) == SLOT_IDLE,
                     "ELF unload reader slot retired while admitted");
        if (slot->linked) {
            (slot->prev != nullptr ? slot->prev->next : registry.head) = slot->next;
            if (slot->next != nullptr) {
                slot->next->prev = slot->prev;
            }
        }
    }
#ifdef MRT_TESTABLE_INTERNALS
    ObserveSlot(ElfUnloadQuiescence::SlotEvent::RETIRED, slot);
#endif
    readerSlot = nullptr;
    readerSlotRetired = true;
    delete slot;
}

bool ReaderSlotKey(pthread_key_t& key)
{
    static pthread_key_t slotKey;
    static const bool created = pthread_key_create(&slotKey, RetireReaderSlot) == 0;
    key = slotKey;
    return created;
}

ReaderSlot* CurrentReaderSlot()
{
    ReaderSlot* slot = readerSlot;
    if ((slot != nullptr && slot->linked) || readerSlotRetired) {
        return slot;
    }
    if (slot == nullptr) {
        pthread_key_t key;
        if (!ReaderSlotKey(key)) {
            return nullptr;
        }
        slot = new (std::nothrow) ReaderSlot();
        if (slot == nullptr) {
            return nullptr;
        }
        if (pthread_setspecific(key, slot) != 0) {
            delete slot;
            return nullptr;
        }
        readerSlot = slot;
    }
    // Link without ever waiting: a busy registry keeps this admission on the
    // State() counter and the next outermost reader retries.
    auto& registry = SlotRegistry();
    std::unique_lock<std::mutex> lock(registry.mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        return nullptr;
    }
    slot->next = registry.head;
    if (registry.head != nullptr) {
        registry.head->prev = slot;
    }
    registry.head = slot;
    slot->linked = true;
#ifdef MRT_TESTABLE_INTERNALS
    ObserveSlot(ElfUnloadQuiescence::SlotEvent::LINKED, slot);
#endif
    return slot;
}
#else
ReaderSlot* CurrentReaderSlot()
{
    return nullptr;
}
#endif
// Called by the real metadata producer before publishing an ImageAddressMap.
// dlopen resolves non-null names in the caller's namespace. Do not assume a
// matching pathname is sufficient: check the native map against the metadata
// address, then use the handle's LMID for NODELETE promotion.
#if defined(__linux__)
bool RetainImageViaLocalCallback(Uptr metadata, NativeImageRetainerV1 retainer)
{
    Dl_info owner {};
    CHECK_DETAIL(dladdr(reinterpret_cast<void*>(metadata), &owner) != 0 && owner.dli_fbase != nullptr,
                 "native image retention v1: metadata has no native owner");
    if (retainer != nullptr) {
        Dl_info callbackOwner {};
        CHECK_DETAIL(dladdr(reinterpret_cast<void*>(retainer), &callbackOwner) != 0 &&
                         callbackOwner.dli_fbase == owner.dli_fbase,
                     "native image retention v1: callback is not owned by metadata image");
    }
    struct Lifetime {
        Uptr metadata;
        Uptr mainPhdr;
        bool found { false };
        bool main { false };
        bool nodelete { false };
    } lifetime { metadata, static_cast<Uptr>(getauxval(AT_PHDR)) };
    dl_iterate_phdr([](dl_phdr_info* loaded, size_t, void* argument) {
        auto& proof = *static_cast<Lifetime*>(argument);
        bool contains = false;
        for (size_t i = 0; i != loaded->dlpi_phnum; ++i) {
            const auto& segment = loaded->dlpi_phdr[i];
            const Uptr start = loaded->dlpi_addr + segment.p_vaddr;
            contains |= segment.p_type == PT_LOAD && proof.metadata >= start &&
                proof.metadata - start < segment.p_memsz;
        }
        if (!contains) { return 0; }
        proof.found = true;
        proof.main = proof.mainPhdr != 0 && reinterpret_cast<Uptr>(loaded->dlpi_phdr) == proof.mainPhdr;
        // Read the actual loaded object's dynamic table. A path/SONAME match
        // does not identify Android FORCE_LOAD duplicates or another namespace.
        for (size_t i = 0; i != loaded->dlpi_phnum; ++i) {
            const auto& segment = loaded->dlpi_phdr[i];
            if (segment.p_type != PT_DYNAMIC) { continue; }
            const auto* dynamic = reinterpret_cast<const ElfW(Dyn)*>(loaded->dlpi_addr + segment.p_vaddr);
            for (size_t n = 0; n != segment.p_memsz / sizeof(ElfW(Dyn)) && dynamic[n].d_tag != DT_NULL; ++n) {
                if (dynamic[n].d_tag == DT_FLAGS_1) {
                    proof.nodelete |= (dynamic[n].d_un.d_val & DF_1_NODELETE) != 0;
                }
            }
        }
        return 1;
    }, &lifetime);
    CHECK_DETAIL(lifetime.found, "native image retention v1: native program headers not found");
    if (lifetime.main || lifetime.nodelete) { return true; }
    CHECK_DETAIL(retainer != nullptr,
                 "native image retention v1: rebuild CJ startup/image; old image has no lifetime proof");
    CHECK_DETAIL(owner.dli_fname != nullptr && owner.dli_fname[0] != '\0',
                 "native image retention v1: library name unavailable");
    // These calls must return through Cjstart, rather than tail-jump to dlopen:
    // both Bionic and OHOS derive the caller's native namespace from its PC.
    void* lookup = retainer(owner.dli_fname, RTLD_NOW | RTLD_NOLOAD);
    CHECK_DETAIL(lookup != nullptr && dlsym(lookup, NATIVE_IMAGE_RETAINER_SYMBOL_V1) ==
                     reinterpret_cast<void*>(retainer),
                 "native image retention v1: lookup resolved another image instance");
    void* pinned = retainer(owner.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
    CHECK_DETAIL(pinned != nullptr && dlsym(pinned, NATIVE_IMAGE_RETAINER_SYMBOL_V1) ==
                     reinterpret_cast<void*>(retainer),
                 "native image retention v1: promotion resolved another image instance");
    CHECK_DETAIL(dlclose(pinned) == 0 && dlclose(lookup) == 0,
                 "native image retention v1: temporary native reference release failed");
    return true;
}
#endif

#if defined(__APPLE__)
bool RetainMachImage(Uptr metadata, void*& nativeReference)
{
    Dl_info owner {};
    CHECK_DETAIL(dladdr(reinterpret_cast<void*>(metadata), &owner) != 0 && owner.dli_fbase != nullptr,
                 "Mach-O retention: metadata has no native owner");
    // Native executable images are process-owned on both macOS and iOS.
    if (owner.dli_fbase == _dyld_get_image_header(0)) { return true; }
    CHECK_DETAIL(owner.dli_fname != nullptr && owner.dli_fname[0] != '\0',
                 "Mach-O retention: native image name unavailable");
    void* lookup = dlopen(owner.dli_fname, RTLD_NOW | RTLD_LOCAL | RTLD_FIRST | RTLD_NOLOAD);
    CHECK_DETAIL(lookup != nullptr, "Mach-O retention: actual loaded image lookup failed");
    const auto matches = [&](void* handle) {
        auto* slot = static_cast<const Uptr*>(dlsym(handle, "_CJMetadataStart"));
        Dl_info slotOwner {};
        return slot != nullptr && dladdr(slot, &slotOwner) != 0 &&
            slotOwner.dli_fbase == owner.dli_fbase && *slot == metadata;
    };
    CHECK_DETAIL(matches(lookup), "Mach-O retention: lookup resolved another metadata image");
    // dyld returns early for NOLOAD, before late NODELETE promotion. The
    // identity-checked lookup keeps this exact image live across the second
    // call, which must not use NOLOAD. Keep the resulting native reference:
    // NODELETE alone preserves mappings but need not suppress terminators or
    // keep the loader's dependent closure registered when refcount reaches 0.
    void* retained = dlopen(owner.dli_fname, RTLD_NOW | RTLD_LOCAL | RTLD_FIRST | RTLD_NODELETE);
    CHECK_DETAIL(retained != nullptr && matches(retained),
                 "Mach-O retention: promotion resolved another metadata image");
    nativeReference = retained; // process-owned; never passed to dlclose
    CHECK_DETAIL(dlclose(lookup) == 0, "Mach-O retention: temporary lookup release failed");
    return true;
}
#endif

bool RetainNativeImage(Uptr metadata, NativeImageRetainerV1 retainer, void*& nativeReference)
{
    (void)nativeReference;
#if defined(_WIN64)
    (void)retainer;
    // Pin the module owning this address, not a pathname which could resolve
    // to a second image. This Kernel32 call neither loads a DLL nor executes
    // another initializer. It must precede runtime catalog locks, including
    // when entered from the native CRT constructor under the loader lock.
    MEMORY_BASIC_INFORMATION memory {};
    CHECK_DETAIL(VirtualQuery(reinterpret_cast<const void*>(metadata), &memory, sizeof(memory)) != 0 &&
                     memory.Type == MEM_IMAGE && memory.AllocationBase != nullptr,
                 "CJ image pin: metadata has no native module");
    HMODULE module = nullptr;
    CHECK_DETAIL(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                     reinterpret_cast<LPCSTR>(metadata), &module) != 0 &&
                     reinterpret_cast<void*>(module) == memory.AllocationBase,
                 "CJ image pin: exact native module retention failed");
    // The pinned module's static dependency references stay owned by it. Do
    // not FreeLibrary this handle: PIN is a process-lifetime native policy.
    return true;
#elif defined(__linux__) && defined(__GLIBC__) && !defined(__OHOS__) && !defined(__ANDROID__)
    // The v1 producer/consumer can also be exercised in an actual glibc
    // namespace. Existing images keep the original exact link_map/LMID path.
    if (retainer != nullptr) { return RetainImageViaLocalCallback(metadata, retainer); }
    Dl_info info {};
    void* extra = nullptr;
    CHECK_DETAIL(dladdr1(reinterpret_cast<void*>(metadata), &info, &extra, RTLD_DL_LINKMAP) != 0 && extra != nullptr,
                 "ELF no-unload pin: metadata has no native image");
    const auto* expected = static_cast<const link_map*>(extra);
    const char* name = expected->l_name[0] == '\0' ? nullptr : expected->l_name;
    void* handle = dlopen(name, RTLD_NOW | RTLD_NOLOAD);
    CHECK_DETAIL(handle != nullptr, "ELF no-unload pin: existing image lookup failed");
    link_map* actual = nullptr;
    Lmid_t lmid = LM_ID_BASE;
    CHECK_DETAIL(dlinfo(handle, RTLD_DI_LINKMAP, &actual) == 0 && actual == expected &&
                     dlinfo(handle, RTLD_DI_LMID, &lmid) == 0,
                 "ELF no-unload pin: image or namespace mismatch");
    void* pinned = dlmopen(lmid, name, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
    CHECK_DETAIL(pinned != nullptr, "ELF no-unload pin: NODELETE promotion failed");
    link_map* pinnedMap = nullptr;
    Lmid_t pinnedLmid = LM_ID_BASE;
    CHECK_DETAIL(dlinfo(pinned, RTLD_DI_LINKMAP, &pinnedMap) == 0 && pinnedMap == expected &&
                     dlinfo(pinned, RTLD_DI_LMID, &pinnedLmid) == 0 && pinnedLmid == lmid,
                 "ELF no-unload pin: promoted image or namespace mismatch");
    // NODELETE survives releasing these temporary lookup references. The
    // original native load is still in its init callback, before publication.
    CHECK_DETAIL(dlclose(pinned) == 0 && dlclose(handle) == 0,
                 "ELF no-unload pin: temporary reference release failed");
    return true;
#elif defined(__ANDROID__) || defined(__OHOS__)
    return RetainImageViaLocalCallback(metadata, retainer);
#elif defined(__APPLE__)
    (void)retainer;
    return RetainMachImage(metadata, nativeReference);
#else
    (void)metadata;
    (void)retainer;
    CHECK_DETAIL(false, "ELF no-unload pin: native NODELETE API unavailable");
    return false;
#endif
}
} // namespace

#ifdef MRT_TESTABLE_INTERNALS
void ElfUnloadQuiescence::SetSlotObserverForTest(SlotObserver observer)
{
    slotObserver.store(observer, std::memory_order_release);
}
#endif

std::atomic<U64>& ElfUnloadQuiescence::State()
{
    static std::atomic<U64> state { 0 };
    return state;
}

std::mutex& ElfUnloadQuiescence::WriterMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::mutex& ElfUnloadQuiescence::DrainMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::condition_variable& ElfUnloadQuiescence::DrainCondition()
{
    static std::condition_variable condition;
    return condition;
}

std::shared_timed_mutex& ElfUnloadQuiescence::TaskAdmissionMutex()
{
    static std::shared_timed_mutex mutex;
    return mutex;
}

std::mutex& ElfUnloadQuiescence::PendingTaskMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::condition_variable& ElfUnloadQuiescence::PendingTaskCondition()
{
    static std::condition_variable condition;
    return condition;
}

std::unordered_set<ElfUnloadQuiescence::PendingTask*>& ElfUnloadQuiescence::PendingTasks()
{
    static std::unordered_set<PendingTask*> tasks;
    return tasks;
}

std::mutex& ElfUnloadQuiescence::ClosingMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::unordered_set<Uptr>& ElfUnloadQuiescence::ClosingIdentities()
{
    static std::unordered_set<Uptr> identities;
    return identities;
}

Uptr ElfUnloadQuiescence::ResolveImageIdentity(Uptr address)
{
    if (address == 0) {
        return 0;
    }
#ifdef _WIN64
    MEMORY_BASIC_INFORMATION info {};
    if (VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) == 0) {
        return 0;
    }
    return reinterpret_cast<Uptr>(info.AllocationBase);
#else
    Dl_info info {};
    if (dladdr(reinterpret_cast<const void*>(address), &info) == 0 || info.dli_fbase == nullptr) {
        return 0;
    }
    return reinterpret_cast<Uptr>(info.dli_fbase);
#endif
}

bool ElfUnloadQuiescence::ImageAddressMap::Contains(Uptr address, bool codeOnly) const
{
    return ContainsRange(address, 1, codeOnly, false);
}

bool ElfUnloadQuiescence::ImageAddressMap::ContainsRange(Uptr address, size_t size, bool codeOnly,
                                                        bool requireRead) const
{
    for (const auto& range : ranges) {
        if ((codeOnly && !range.executable) || (requireRead && !range.readable)) { continue; }
        if (address >= range.start && size <= range.size &&
            address - range.start <= range.size - size) {
            return true;
        }
    }
    return false;
}

std::shared_ptr<const ElfUnloadQuiescence::ImageAddressMap> ElfUnloadQuiescence::RegisteredImage(Uptr metadata)
{
    auto& maps = ImageMaps();
    std::lock_guard<std::mutex> lock(maps.mutex);
    for (const auto& image : maps.images) {
        if (image->metadata == metadata) { return image; }
    }
    return nullptr;
}

std::shared_ptr<const ElfUnloadQuiescence::ImageAddressMap> ElfUnloadQuiescence::RegisteredImageForAddress(Uptr address)
{
    auto& maps = ImageMaps();
    std::lock_guard<std::mutex> lock(maps.mutex);
    for (const auto& image : maps.images) {
        if (image->Contains(address)) {
            LinkedAddressSlot(address).store(address, std::memory_order_release);
            return image;
        }
    }
    return nullptr;
}

void ElfUnloadQuiescence::ImageAddressMap::SortFunctionDescriptors(std::vector<Function>& entries)
{
    std::sort(entries.begin(), entries.end(),
              [](const Function& a, const Function& b) {
                  return a.startPC != b.startPC ? a.startPC < b.startPC : a.descriptor < b.descriptor;
              });
}

template<typename Entry>
static Uptr LookupExactDescriptor(const std::vector<Entry>& entries, Uptr startPC, Uptr hintDescriptor)
{
    Entry key {};
    key.startPC = startPC;
    const auto range = std::equal_range(
        entries.begin(), entries.end(), key,
        [](const Entry& a, const Entry& b) { return a.startPC < b.startPC; });
    if (range.first == range.second) {
        return 0;
    }
    if (hintDescriptor != 0) {
        for (auto it = range.first; it != range.second; ++it) {
            if (it->descriptor == hintDescriptor) {
                return hintDescriptor;
            }
        }
    }
    return range.first->descriptor;
}

Uptr ElfUnloadQuiescence::ImageAddressMap::LookupFunctionDescriptor(
    const std::vector<Function>& entries, Uptr startPC, Uptr hintDescriptor)
{
    return LookupExactDescriptor(entries, startPC, hintDescriptor);
}

void ElfUnloadQuiescence::ImageAddressMap::BuildFunctionRanges(std::vector<Function>& functions)
{
    SortFunctionDescriptors(functions);
    functionRanges.clear();
    maxPC = 0;
    functionRanges.reserve(functions.size());
    for (const auto& function : functions) {
        // MFuncDesc::codeSize (offset sizeof(U32)) is the exact
        // .Lfunc_end - .Lfunc_begin emitted for every gc "cangjie"
        // function. Without it the extent is unknown: never bridge to
        // the next map entry, which may sit after native code.
        if (function.startPC == 0 || function.descriptor == 0 ||
            !ContainsRange(function.descriptor, sizeof(MFuncDesc))) {
            continue;
        }
        U32 size = 0;
        std::memcpy(&size, reinterpret_cast<const void*>(function.descriptor + sizeof(U32)), sizeof(size));
        if (size == 0 || function.startPC > ~static_cast<Uptr>(0) - size ||
            !ContainsRange(function.startPC, size, true, false)) {
            continue;
        }
        if (!functionRanges.empty() && functionRanges.back().startPC == function.startPC &&
            functionRanges.back().descriptor == function.descriptor) {
            continue;
        }
        functionRanges.push_back({ function.startPC, function.startPC + size, function.descriptor });
        maxPC = std::max(maxPC, function.startPC + size);
    }
    functionRanges.shrink_to_fit();
    BuildFunctionBuckets();
}

void ElfUnloadQuiescence::ImageAddressMap::BuildFunctionBuckets()
{
    funcBuckets.clear();
    if (functionRanges.size() < FUNC_BUCKET_MIN_FUNCS || functionRanges.size() > UINT32_MAX) { return; }
    const Uptr minPC = functionRanges.front().startPC;
    const size_t count = ((maxPC - 1 - minPC) >> FUNC_BUCKET_SHIFT) + 1;
    if (count > FUNC_BUCKET_MAX_BUCKETS) { return; }
    funcBuckets.resize(count);

    // Each boundary points at the first record of its predecessor group.
    // Walk starts once, even if many boundaries share a large duplicate group.
    size_t cursor = 0;
    U32 groupStart = 0;
    Uptr offset = 0;
    for (auto& bucket : funcBuckets) {
        for (size_t s = 0; s < std::size(bucket.subbuckets); ++s) {
            while (cursor + 1 < functionRanges.size() && functionRanges[cursor + 1].startPC - minPC <= offset) {
                ++cursor;
                if (functionRanges[cursor - 1].startPC != functionRanges[cursor].startPC) {
                    groupStart = static_cast<U32>(cursor);
                }
            }
            if (s == 0) { bucket.idx = groupStart; }
            // Saturation keeps a lower bound. A dense page may need a binary search.
            const U32 delta = groupStart - bucket.idx;
            bucket.subbuckets[s] = static_cast<U8>(std::min(delta, 255u));
            offset += 1u << FUNC_SUBBUCKET_SHIFT;
        }
    }
}

// Return the lowest descriptor in the last group starting at or before key.
// Both callers inspect the whole group as needed, even if the next bucket
// also points to its first record.
ALWAYS_INLINE const ElfUnloadQuiescence::ImageAddressMap::FunctionRange*
ElfUnloadQuiescence::ImageAddressMap::FindStartGroup(Uptr key) const
{
    if (functionRanges.empty() || key < functionRanges.front().startPC || key >= maxPC) { return nullptr; }
    const auto* begin = functionRanges.data();
    const auto* it = begin;
    const auto* end = begin + functionRanges.size();
    if (!funcBuckets.empty()) {
        constexpr unsigned LINEAR_LIMIT = 8;
        const Uptr offset = key - begin->startPC;
        const size_t b = offset >> FUNC_BUCKET_SHIFT;
        const auto& bucket = funcBuckets[b];
        const size_t s = (offset >> FUNC_SUBBUCKET_SHIFT) & (std::size(bucket.subbuckets) - 1);
        it += bucket.idx + bucket.subbuckets[s];
        // Include the next anchor: its function may span the boundary.
        if (b + 1 < funcBuckets.size()) { end = begin + funcBuckets[b + 1].idx + 1; }
        for (unsigned step = 0; step < LINEAR_LIMIT && it + 1 < end && it[1].startPC <= key; ++step) {
            ++it;
        }
    }
    if (it + 1 < end && it[1].startPC <= key) {
        it = std::upper_bound(it + 1, end, key,
                              [](Uptr value, const FunctionRange& entry) { return value < entry.startPC; }) - 1;
    }
    while (it != begin && it[-1].startPC == it->startPC) { --it; }
    return it;
}

ALWAYS_INLINE const ElfUnloadQuiescence::ImageAddressMap::FunctionRange*
ElfUnloadQuiescence::ImageAddressMap::FindFunctionRange(Uptr key) const
{
    const auto* it = FindStartGroup(key);
    if (it == nullptr) { return nullptr; }
    const auto* end = functionRanges.data() + functionRanges.size();
    const Uptr startPC = it->startPC;
    do {
        if (key < it->endPC) { return it; }
        ++it;
    } while (it != end && it->startPC == startPC);
    return nullptr;
}

ALWAYS_INLINE Uptr ElfUnloadQuiescence::ImageAddressMap::FindFunctionDescriptor(Uptr startPC, Uptr hintDescriptor) const
{
    const auto* first = FindStartGroup(startPC);
    if (first == nullptr || first->startPC != startPC) { return 0; }
    if (hintDescriptor != 0) {
        const auto* end = functionRanges.data() + functionRanges.size();
        for (auto* it = first; it != end && it->startPC == startPC; ++it) {
            if (it->descriptor == hintDescriptor) { return hintDescriptor; }
        }
    }
    return first->descriptor;
}

Uptr ElfUnloadQuiescence::FindFunctionDescriptor(Uptr startPC, Uptr hintDescriptor)
{
    if constexpr (!RetainsNativeImages()) {
        AssertReaderActive();
    }
    const ManagedCodeIndex* index = managedCodeIndex.load(std::memory_order_acquire);
    Uptr descriptor = 0;
    if (index != nullptr) {
        index->VisitImages(startPC, [&](const ImageAddressMap& image) {
            descriptor = image.FindFunctionDescriptor(startPC, hintDescriptor);
            return descriptor != 0;
        });
    }
    return descriptor;
}

ElfUnloadQuiescence::ResolvedFunction ElfUnloadQuiescence::FindFunctionByPC(Uptr pc, bool isReturnAddress)
{
    if constexpr (!RetainsNativeImages()) {
        AssertReaderActive();
    }
    const Uptr key = (isReturnAddress && pc > 0) ? pc - 1 : pc;
    const ManagedCodeIndex* index = managedCodeIndex.load(std::memory_order_acquire);
    ResolvedFunction resolved { 0, 0 };
    if (index != nullptr) {
        index->VisitImages(key, [&](const ImageAddressMap& image) {
            const auto* range = image.FindFunctionRange(key);
            if (range == nullptr) { return false; }
            resolved = { range->startPC, range->descriptor };
            return true;
        });
    }
    return resolved;
}

Uptr ElfUnloadQuiescence::RegisteredIdentity(Uptr metadata)
{
    const auto image = RegisteredImage(metadata);
    CHECK_DETAIL(image != nullptr, "ELF image metadata was not registered: %p", reinterpret_cast<void*>(metadata));
    return image->identity;
}

void ElfUnloadQuiescence::ReadScope::Enter(ReaderKind kind)
{
    (void)kind;
    // Nested scopes only bump the thread-local depth. Keep that path a small
    // leaf: GetMTable/IsSubType walks enter nested scopes far more often than
    // outermost ones, and the admission protocol below needs a large frame.
    if (readerDepth != 0 || unloadWriter) {
        ++readerDepth;
        return;
    }
    AdmitOutermost();
}

ATTR_NO_INLINE void ElfUnloadQuiescence::ReadScope::AdmitOutermost()
{
    auto& state = State();
    if (ReaderSlot* slot = CurrentReaderSlot()) {
        for (;;) {
            U64 previous = slot->state.exchange(SLOT_ACTIVE, std::memory_order_seq_cst);
            CHECK_DETAIL(previous == SLOT_IDLE, "ELF unload reader slot is already admitted");
            if ((state.load(std::memory_order_seq_cst) & WRITER_BIT) == 0) {
                readerUsesSlot = true;
                readerDepth = 1;
#ifdef MRT_TESTABLE_INTERNALS
                ObserveSlot(SlotEvent::ADMITTED, slot);
#endif
                return;
            }
            ReleaseSlotAdmission(slot);
            while ((state.load(std::memory_order_acquire) & WRITER_BIT) != 0) {
                std::this_thread::yield();
            }
        }
    }
    for (;;) {
        U64 observed = state.load(std::memory_order_acquire);
        if ((observed & WRITER_BIT) != 0) {
            std::this_thread::yield();
            continue;
        }
        CHECK_DETAIL((observed & READER_MASK) != READER_MASK, "ELF unload reader counter overflow");
        if (state.compare_exchange_weak(observed, observed + 1,
                                        std::memory_order_acquire, std::memory_order_relaxed)) {
            readerDepth = 1;
#ifdef MRT_TESTABLE_INTERNALS
            ObserveSlot(SlotEvent::COUNTER_ADMITTED, nullptr);
#endif
            return;
        }
    }
}

void ElfUnloadQuiescence::ReadScope::Exit()
{
    CHECK_DETAIL(readerDepth != 0, "ELF unload reader depth underflow");
    if (--readerDepth != 0 || unloadWriter) {
        return;
    }
    ReleaseOutermost();
}

ATTR_NO_INLINE void ElfUnloadQuiescence::ReadScope::ReleaseOutermost()
{
    if (readerUsesSlot) {
        readerUsesSlot = false;
        ReleaseSlotAdmission(readerSlot);
        return;
    }
    ReleaseCountedAdmission();
}

void ElfUnloadQuiescence::ReleaseCountedAdmission()
{
    U64 previous = State().fetch_sub(1, std::memory_order_release);
    CHECK_DETAIL((previous & READER_MASK) != 0, "ELF unload reader counter underflow");
    if ((previous & READER_MASK) == 1 && (previous & WRITER_BIT) != 0) {
        // Serialize the last reader's wakeup with Synchronize's transition
        // from checking the count to waiting. Otherwise a wakeup in that
        // window leaves the writer asleep after all readers have exited.
        std::lock_guard<std::mutex> lock(DrainMutex());
        DrainCondition().notify_all();
    }
}

void ElfUnloadQuiescence::ReleaseSlotAdmission(void* slotAddress)
{
    auto& slot = *static_cast<ReaderSlot*>(slotAddress);
    // Acquire the writer's COUNTED publication before returning its State()
    // increment. Release also publishes this reader's completed metadata use.
    U64 previous = slot.state.exchange(SLOT_IDLE, std::memory_order_acq_rel);
    if (previous == SLOT_ACTIVE) {
        return;
    }
    CHECK_DETAIL(previous == SLOT_COUNTED, "ELF unload reader slot state is corrupted");
    // UnloadScope moved this reader into State(); hand that count back.
    ReleaseCountedAdmission();
}

void ElfUnloadQuiescence::CountSlotAdmissions()
{
    auto& state = State();
    auto& registry = SlotRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    for (ReaderSlot* slot = registry.head; slot != nullptr; slot = slot->next) {
        if (slot->state.load(std::memory_order_seq_cst) != SLOT_ACTIVE) {
            continue;
        }
        // Count first, so a reader that is handed SLOT_COUNTED can never
        // decrement State() below the readers it accounts for.
        state.fetch_add(1, std::memory_order_relaxed);
        U64 expected = SLOT_ACTIVE;
        if (!slot->state.compare_exchange_strong(expected, SLOT_COUNTED, std::memory_order_acq_rel,
                                                 std::memory_order_acquire)) {
            state.fetch_sub(1, std::memory_order_relaxed);
        }
#ifdef MRT_TESTABLE_INTERNALS
        else {
            ObserveSlot(SlotEvent::COUNTED, slot);
        }
#endif
    }
}

ElfUnloadQuiescence::UnloadScope::UnloadScope(Uptr imageAddress)
    : writerLock(WriterMutex()), imageIdentity(RegisteredIdentity(imageAddress))
{
    CHECK_DETAIL(!RetainsNativeImages(), "ELF unload attempted with process-lifetime image retention");
    CHECK_DETAIL(readerDepth == 0 && !unloadWriter,
                 "ELF unload cannot begin from inside a metadata reader");
    CHECK_DETAIL(imageIdentity != 0, "ELF unload image identity is unavailable for %p",
                 reinterpret_cast<void*>(imageAddress));
    U64 previous = State().fetch_or(WRITER_BIT, std::memory_order_seq_cst);
    CHECK_DETAIL((previous & WRITER_BIT) == 0, "ELF unload writers must be serialized");
    CountSlotAdmissions();
    unloadWriterImage = imageIdentity;
    unloadWriter = true;
}

void ElfUnloadQuiescence::UnloadScope::Synchronize()
{
    std::unique_lock<std::mutex> lock(DrainMutex());
    DrainCondition().wait(lock, []() {
        const U64 readers = State().load(std::memory_order_acquire) & READER_MASK;
#ifdef MRT_TESTABLE_INTERNALS
        ObserveSlot(SlotEvent::DRAIN_CHECK, nullptr, readers);
#endif
        return readers == 0;
    });
#ifdef MRT_TESTABLE_INTERNALS
    ObserveSlot(SlotEvent::DRAINED, nullptr);
#endif
    synchronized = true;
}

void ElfUnloadQuiescence::UnloadScope::OpenAdmission()
{
    CHECK_DETAIL(synchronized, "ELF unload admission cannot open before reader drain");
    U64 previous = State().fetch_and(READER_MASK, std::memory_order_release);
    CHECK_DETAIL((previous & WRITER_BIT) != 0, "ELF unload writer bit was not set");
    admissionOpen = true;
}

ElfUnloadQuiescence::UnloadScope::~UnloadScope()
{
    CHECK_DETAIL(synchronized, "ELF unload must drain readers before purge");
    CHECK_DETAIL(admissionOpen, "ELF unload must reopen lookup admission after purge");
    unloadWriter = false;
    unloadWriterImage = 0;
}

bool ElfUnloadQuiescence::SharedTaskAdmissionScope::TryAcquire(void* scope)
{
    return static_cast<SharedTaskAdmissionScope*>(scope)->admissionLock.try_lock();
}

ElfUnloadQuiescence::SharedTaskAdmissionScope::SharedTaskAdmissionScope()
    : admissionLock(TaskAdmissionMutex(), std::defer_lock)
{
    ScopedEnterSaferegion safe(false);
    if (CJThreadGetHandle() == nullptr) {
        admissionLock.lock();
        return;
    }
    while (!admissionLock.owns_lock()) {
        if (admissionLock.try_lock()) { break; }
        // The callback retries under the queue lock. A release either precedes
        // this retry or wakes the node after it has atomically entered the queue.
        int rc = WaitqueuePark(AdmissionWaiters(), LLONG_MAX, TryAcquire, this, false);
        CHECK_DETAIL(rc == 0 || rc == ERRNO_CALLBACK_RETURN_TRUE, "ELF admission park failed: %d", rc);
    }
}

ElfUnloadQuiescence::PendingTask::PendingTask(Uptr entryAddress)
    : PendingTask(entryAddress, SharedTaskAdmissionScope())
{
}

ElfUnloadQuiescence::PendingTask::PendingTask(Uptr entryAddress, const SharedTaskAdmissionScope& admission)
    : entry(entryAddress)
{
    CHECK_DETAIL(admission.admissionLock.owns_lock(), "ELF task registration requires shared admission");
    image = RegisteredImageForAddress(entry);
    CHECK_DETAIL(image == nullptr || !IsImageClosing(image->metadata),
                 "ELF task registration cannot cross a committed image close");
    std::lock_guard<std::mutex> lock(PendingTaskMutex());
    pending = PendingTasks().insert(this).second;
    CHECK_DETAIL(pending, "ELF pending task must be registered exactly once");
}

ElfUnloadQuiescence::PendingTask::~PendingTask()
{
    {
        std::lock_guard<std::mutex> lock(PendingTaskMutex());
        PendingTasks().erase(this);
        pending = false;
    }
    NotifyActiveFrameProgress();
}

ElfUnloadQuiescence::PendingTask::CompletionScope::CompletionScope(PendingTask& task)
{
    task.MarkCompleted();
}

void ElfUnloadQuiescence::PendingTask::MarkCompleted()
{
    {
        std::lock_guard<std::mutex> lock(PendingTaskMutex());
        CHECK_DETAIL(pending, "ELF task entry must remain registered through managed return");
        size_t erased = PendingTasks().erase(this);
        CHECK_DETAIL(erased == 1, "ELF pending task registry lost an entry");
        pending = false;
    }
    NotifyActiveFrameProgress();
}

ElfUnloadQuiescence::TaskAdmissionScope::TaskAdmissionScope()
    : admissionLock(TaskAdmissionMutex())
{
}

ElfUnloadQuiescence::TaskAdmissionScope::~TaskAdmissionScope()
{
    admissionLock.unlock();
    NotifyActiveFrameProgress();
}

bool ElfUnloadQuiescence::TaskAdmissionScope::HasPendingForImage(Uptr imageAddress) const
{
    const Uptr identity = RegisteredIdentity(imageAddress);
    std::lock_guard<std::mutex> lock(PendingTaskMutex());
    for (const PendingTask* task : PendingTasks()) {
        if (task->image != nullptr && task->image->identity == identity) {
            return true;
        }
    }
    return false;
}

void ElfUnloadQuiescence::TaskAdmissionScope::WaitUntilNoPendingForImage(Uptr imageAddress) const
{
    WaitForPendingTasks(imageAddress);
}

bool ElfUnloadQuiescence::BeginImageClosing(Uptr imageAddress)
{
    const Uptr identity = RegisteredIdentity(imageAddress);
    std::lock_guard<std::mutex> lock(ClosingMutex());
    return ClosingIdentities().insert(identity).second;
}

void ElfUnloadQuiescence::AbortImageClosing(Uptr imageAddress)
{
    const auto image = RegisteredImage(imageAddress);
    if (image == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(ClosingMutex());
    ClosingIdentities().erase(image->identity);
}

void ElfUnloadQuiescence::CommitImageClosing(Uptr imageIdentity)
{
    std::lock_guard<std::mutex> lock(ClosingMutex());
    if (imageIdentity != 0) {
        ClosingIdentities().erase(imageIdentity);
    }
}

bool ElfUnloadQuiescence::IsImageClosing(Uptr imageAddress)
{
    const auto image = RegisteredImage(imageAddress);
    const Uptr identity = image != nullptr ? image->identity : ResolveImageIdentity(imageAddress);
    if (identity == 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(ClosingMutex());
    return ClosingIdentities().count(identity) != 0;
}

void ElfUnloadQuiescence::WaitForPendingTasks(Uptr imageAddress)
{
    Uptr identity = RegisteredIdentity(imageAddress);
    const auto empty = [](Uptr identity) {
        for (const PendingTask* task : PendingTasks()) {
            if (task->image != nullptr && task->image->identity == identity) { return false; }
        }
        return true;
    };
    if (CJThreadGetHandle() == nullptr) {
        std::unique_lock<std::mutex> lock(PendingTaskMutex());
        PendingTaskCondition().wait(lock, [&]() { return empty(identity); });
        return;
    }
    ScopedEnterSaferegion safe(false);
    const auto finished = [](void* address) {
        std::lock_guard<std::mutex> lock(PendingTaskMutex());
        for (const PendingTask* task : PendingTasks()) {
            if (task->image != nullptr && task->image->identity == *static_cast<const Uptr*>(address)) { return false; }
        }
        return true;
    };
    while (!finished(&identity)) {
        const int rc = WaitqueuePark(AdmissionWaiters(), LLONG_MAX, finished, &identity, false);
        CHECK_DETAIL(rc == 0 || rc == ERRNO_CALLBACK_RETURN_TRUE, "ELF pending task park failed: %d", rc);
    }
}

namespace {
std::atomic<uint64_t>& ActiveFrameProgressEpoch()
{
    static std::atomic<uint64_t> epoch { 0 };
    return epoch;
}
} // namespace

void ElfUnloadQuiescence::NotifyActiveFrameProgress()
{
    {
        std::lock_guard<std::mutex> lock(PendingTaskMutex());
        ActiveFrameProgressEpoch().fetch_add(1, std::memory_order_release);
    }
    PendingTaskCondition().notify_all();
    WakeAdmissionWaiters();
}

void ElfUnloadQuiescence::WaitForActiveFrameDrain()
{
    const uint64_t observed = ActiveFrameProgressEpoch().load(std::memory_order_acquire);
    if (CJThreadGetHandle() == nullptr) {
        std::unique_lock<std::mutex> lock(PendingTaskMutex());
        PendingTaskCondition().wait_for(lock, std::chrono::milliseconds(1), [&]() {
            return ActiveFrameProgressEpoch().load(std::memory_order_acquire) != observed;
        });
        return;
    }
    ScopedEnterSaferegion safe(false);
    const auto progressed = [](void* arg) {
        return ActiveFrameProgressEpoch().load(std::memory_order_acquire) != *static_cast<const uint64_t*>(arg);
    };
    uint64_t expected = observed;
    (void)WaitqueuePark(AdmissionWaiters(), 1000000LL, progressed, &expected, false);
}

ElfUnloadQuiescence::PurgeAuthorizationScope::PurgeAuthorizationScope(Uptr imageAddress)
    : imageIdentity(RegisteredIdentity(imageAddress)), previousImageIdentity(purgeAuthorizedImage),
      previousAdmission(purgeAdmission)
{
    CHECK_DETAIL(imageIdentity != 0, "ELF purge authorization image is unavailable for %p",
                 reinterpret_cast<void*>(imageAddress));
    purgeAuthorizedImage = imageIdentity;
}

ElfUnloadQuiescence::PurgeAuthorizationScope::PurgeAuthorizationScope(
    Uptr imageAddress, const TaskAdmissionScope& admission)
    : PurgeAuthorizationScope(imageAddress)
{
    CHECK_DETAIL(purgeAdmission == nullptr, "ELF caller purge protection must not be nested");
    purgeAdmission = &admission;
}

ElfUnloadQuiescence::PurgeAuthorizationScope::~PurgeAuthorizationScope()
{
    CHECK_DETAIL(purgeAuthorizedImage == imageIdentity, "ELF purge authorization changed owner");
    purgeAuthorizedImage = previousImageIdentity;
    purgeAdmission = previousAdmission;
}

#ifdef _WIN64
void ElfUnloadQuiescence::RetainUnpublishedNativeImage(Uptr imageAddress)
{
    void* reference = nullptr;
    CHECK_DETAIL(RetainNativeImage(imageAddress, nullptr, reference),
                 "CJ pending image: native storage retention failed");
}
#endif

namespace {
using ImageMap = ElfUnloadQuiescence::ImageAddressMap;

TableRangeV2 ReadFunctionMapSlot(const ImageMap& image, size_t slot)
{
    const Uptr address = image.metadata + sizeof(CJFileHeaderV2) + slot * sizeof(TableRangeV2);
    TableRangeV2 table {};
    if (address >= image.metadata && image.ContainsRange(address, sizeof(table))) {
        std::memcpy(&table, reinterpret_cast<const void*>(address), sizeof(table));
    }
    return table;
}

template<typename Entry>
bool ValidFunctionMap(const ImageMap& image, TableRangeV2 table)
{
    return table.begin != 0 && table.end > table.begin && table.begin % alignof(Entry) == 0 &&
        (table.end - table.begin) % sizeof(Entry) == 0 && image.ContainsRange(table.begin, table.end - table.begin);
}

void LoadFunctionMaps(ImageMap& image, TableRangeV2 legacy, TableRangeV2 compact)
{
    // An advertised slot supersedes just its own Mach-O fallback, even if
    // empty. Slot 1 never moves when the legacy flag is absent.
    const auto* header = reinterpret_cast<const CJFileHeaderV2*>(image.metadata);
    if (image.ContainsRange(image.metadata, sizeof(*header)) && header->magic == CJ_METADATA_MAGIC &&
        header->version == CJ_METADATA_VERSION_V2) {
        if (header->flags & CJ_HEADER_FLAG_MANAGED_CODE_MAP) {
            legacy = ReadFunctionMapSlot(image, 0);
        }
        if (header->flags & CJ_HEADER_FLAG_COMPACT_FUNC_MAP) {
            compact = ReadFunctionMapSlot(image, 1);
        }
    }

    using Function = ImageMap::Function;
    static_assert(sizeof(Function) == 2 * sizeof(Uptr), "V2 function map ABI");
    std::vector<Function> functions;
    if (ValidFunctionMap<Function>(image, legacy)) {
        const auto* records = reinterpret_cast<const Function*>(legacy.begin);
        functions.assign(records, records + (legacy.end - legacy.begin) / sizeof(Function));
    }
    if (ValidFunctionMap<CompactFuncMapEntryV3>(image, compact)) {
        const auto count = (compact.end - compact.begin) / sizeof(CompactFuncMapEntryV3);
        functions.reserve(functions.size() + count);
        const auto* records = reinterpret_cast<const CompactFuncMapEntryV3*>(compact.begin);
        for (size_t i = 0; i < count; ++i) {
            const auto& entry = records[i];
            if (entry.startRel == 0 && entry.descRel == 0) { continue; }
            const Uptr entryAddr = reinterpret_cast<Uptr>(&entry);
            // Sign-extend before unsigned address arithmetic, including on ARM32.
            const Uptr startPC = entryAddr + static_cast<Uptr>(entry.startRel);
            const Uptr descriptor = entryAddr + static_cast<Uptr>(entry.descRel);
            functions.push_back({ startPC, descriptor });
        }
    }
    image.BuildFunctionRanges(functions);
}
} // namespace

std::shared_ptr<const ElfUnloadQuiescence::ImageAddressMap> ElfUnloadQuiescence::LinkImage(Uptr imageAddress)
{
    return LinkImage(imageAddress, nullptr);
}

std::shared_ptr<const ElfUnloadQuiescence::ImageAddressMap> ElfUnloadQuiescence::LinkImage(
    Uptr imageAddress, NativeImageRetainerV1 retainer)
{
    if (auto existing = RegisteredImage(imageAddress)) { return existing; }
    // Capture once while the image is being registered, before runtime locks.
    // Dependency Begin and pending checks must not call into the platform
    // loader while dlclose is waiting in an image's fini callback.
    auto image = std::make_shared<ImageAddressMap>();
    TableRangeV2 legacy {}, compact {};
    image->metadata = imageAddress;
    if (RetainsNativeImages()) {
        image->retained = RetainNativeImage(imageAddress, retainer, image->nativeReference);
    }
    image->identity = ResolveImageIdentity(imageAddress);
    CHECK_DETAIL(image->identity != 0, "ELF load image identity is unavailable");
    CHECK_DETAIL(!IsImageClosing(imageAddress), "ELF load cannot reopen a closing image generation");
    static std::atomic<U64> nextGeneration { 1 };
    image->generation = nextGeneration.fetch_add(1, std::memory_order_relaxed);
#if defined(_WIN64)
    Uptr cursor = image->identity;
    MEMORY_BASIC_INFORMATION info {};
    constexpr DWORD executable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    while (VirtualQuery(reinterpret_cast<const void*>(cursor), &info, sizeof(info)) != 0 &&
           reinterpret_cast<Uptr>(info.AllocationBase) == image->identity) {
        if (info.State == MEM_COMMIT) {
            image->ranges.push_back({ reinterpret_cast<Uptr>(info.BaseAddress), info.RegionSize,
                                      (info.Protect & executable) != 0,
                                      (info.Protect & (PAGE_GUARD | PAGE_NOACCESS | PAGE_EXECUTE)) == 0 });
        }
        cursor = reinterpret_cast<Uptr>(info.BaseAddress) + info.RegionSize;
    }
#elif defined(__APPLE__)
    for (uint32_t i = 0; i != _dyld_image_count(); ++i) {
        const auto* header = _dyld_get_image_header(i);
        if (reinterpret_cast<Uptr>(header) != image->identity) { continue; }
        const auto slide = _dyld_get_image_vmaddr_slide(i);
        auto* command = reinterpret_cast<const load_command*>(reinterpret_cast<const mach_header_64*>(header) + 1);
        for (uint32_t n = 0; n != header->ncmds; ++n) {
            if (command->cmd == LC_SEGMENT_64) {
                auto* segment = reinterpret_cast<const segment_command_64*>(command);
                if (segment->initprot != 0 && segment->vmsize != 0) {
                    image->ranges.push_back({ static_cast<Uptr>(segment->vmaddr + slide),
                        static_cast<size_t>(segment->vmsize), (segment->initprot & VM_PROT_EXECUTE) != 0,
                        (segment->initprot & VM_PROT_READ) != 0 });
                }
                const auto* sections = reinterpret_cast<const section_64*>(segment + 1);
                for (uint32_t j = 0; j != segment->nsects; ++j) {
                    const auto& section = sections[j];
                    const Uptr begin = section.addr + slide;
                    if (std::strncmp(section.segname, "__CJ_METADATA", sizeof(section.segname)) == 0 &&
                        std::strncmp(section.sectname, "__cjfuncmap", sizeof(section.sectname)) == 0) {
                        legacy = { begin, begin + section.size };
                    } else if (std::strncmp(section.segname, "__DATA_CONST", sizeof(section.segname)) == 0 &&
                               std::strncmp(section.sectname, "__cjfuncmap3", sizeof(section.sectname)) == 0) {
                        compact = { begin, begin + section.size };
                    }
                }
            }
            command = reinterpret_cast<const load_command*>(reinterpret_cast<const char*>(command) + command->cmdsize);
        }
        break;
    }
#else
    dl_iterate_phdr([](dl_phdr_info* loaded, size_t, void* argument) {
        auto& map = *static_cast<ImageAddressMap*>(argument);
        bool containsMetadata = false;
        for (size_t i = 0; i != loaded->dlpi_phnum; ++i) {
            const auto& segment = loaded->dlpi_phdr[i];
            const Uptr start = loaded->dlpi_addr + segment.p_vaddr;
            containsMetadata |= segment.p_type == PT_LOAD && map.metadata >= start &&
                map.metadata - start < segment.p_memsz;
        }
        if (!containsMetadata) { return 0; }
        for (size_t i = 0; i != loaded->dlpi_phnum; ++i) {
            const auto& segment = loaded->dlpi_phdr[i];
            if (segment.p_type == PT_LOAD && segment.p_memsz != 0) {
                map.ranges.push_back({ static_cast<Uptr>(loaded->dlpi_addr + segment.p_vaddr),
                    static_cast<size_t>(segment.p_memsz), (segment.p_flags & PF_X) != 0,
                    (segment.p_flags & PF_R) != 0 });
            }
        }
        return 1;
    }, image.get());
#endif
    CHECK_DETAIL(image->Contains(imageAddress), "registered image must contain its metadata");
    LoadFunctionMaps(*image, legacy, compact);
    auto& maps = ImageMaps();
    std::lock_guard<std::mutex> lock(maps.mutex);
    // Concurrent native registration may have retained the same immutable
    // image while our platform queries ran without runtime catalog locks.
    bool identityLinked = false;
    for (const auto& existing : maps.images) {
        if (existing->metadata == imageAddress) { return existing; }
        identityLinked |= existing->identity == image->identity;
    }
    maps.images.push_back(image);
    PublishManagedCodeIndexLocked(maps.images);
    if (identityLinked) { return image; }
    // One identity slot covers all its metadata owners, even when an earlier
    // slot became free between registrations.
    for (auto& slot : linkedImages) {
        if (slot.load(std::memory_order_relaxed) == 0) {
            slot.store(image->identity, std::memory_order_release);
            return image;
        }
    }
    CHECK_DETAIL(false, "ELF linked-image registry capacity %zu exhausted", MAX_LINKED_IMAGES);
    return image;
}

static std::atomic<U64> unlinkGeneration{1};
U64 ElfUnloadQuiescence::UnlinkGeneration() { return unlinkGeneration.load(std::memory_order_acquire); }

void ElfUnloadQuiescence::UnlinkImage(Uptr imageAddress)
{
    auto& maps = ImageMaps();
    std::lock_guard<std::mutex> lock(maps.mutex);
    auto found = std::find_if(maps.images.begin(), maps.images.end(), [imageAddress](const auto& image) {
        return image->metadata == imageAddress;
    });
    CHECK_DETAIL(found != maps.images.end(), "ELF unload image was not linked");
    const Uptr identity = (*found)->identity;
    maps.images.erase(found);
    PublishManagedCodeIndexLocked(maps.images);
    unlinkGeneration.fetch_add(1, std::memory_order_release);
    for (const auto& image : maps.images) {
        if (image->identity == identity) { return; }
    }
    for (auto& slot : linkedImages) {
        if (slot.load(std::memory_order_acquire) == identity) {
            slot.store(0, std::memory_order_release);
            // zUnload.cpp:126-173: unlink derived lookup state as part of
            // removing the image. Readers never dereference a cached map.
            for (auto& cached : linkedAddresses) { cached.store(0, std::memory_order_release); }
            return;
        }
    }
    CHECK_DETAIL(false, "ELF unload image identity was not linked");
}

bool ElfUnloadQuiescence::IsLinkedAddress(Uptr address)
{
    if (address == 0) { return false; }
    if (LinkedAddressSlot(address).load(std::memory_order_acquire) == address ||
        RegisteredImageForAddress(address) != nullptr) { return true; }
    Uptr identity = ResolveImageIdentity(address);
    if (identity == 0) {
        return false;
    }
    // The dlclose thread is still executing the image's fini callback. Its own
    // frames remain mapped until that callback returns, after this scope ends.
    if (unloadWriter && unloadWriterImage == identity) {
        return true;
    }
    for (auto& slot : linkedImages) {
        if (slot.load(std::memory_order_acquire) == identity) {
            return true;
        }
    }
    return false;
}

bool ElfUnloadQuiescence::IsManagedAddress(Uptr address)
{
    if (address == 0) { return false; }
    const ManagedCodeIndex* index = managedCodeIndex.load(std::memory_order_acquire);
    return index != nullptr && index->VisitImages(address, [address](const ImageAddressMap& image) {
        return image.FindFunctionRange(address) != nullptr;
    });
}

bool ElfUnloadQuiescence::IsAddressInImage(Uptr address, Uptr imageAddress)
{
    const auto image = RegisteredImage(imageAddress);
    return image != nullptr && image->Contains(address);
}

bool ElfUnloadQuiescence::IsPurgeAuthorized(Uptr imageAddress)
{
    return purgeAuthorizedImage != 0 && purgeAuthorizedImage == RegisteredIdentity(imageAddress);
}

bool ElfUnloadQuiescence::HasCallerPurgeProtection()
{
    return purgeAdmission != nullptr;
}

bool ElfUnloadQuiescence::CallerProtectionHasPendingForImage(Uptr imageAddress)
{
    CHECK_DETAIL(purgeAdmission != nullptr, "ELF caller purge protection is unavailable");
    return purgeAdmission->HasPendingForImage(imageAddress);
}

void ElfUnloadQuiescence::CheckReaderActive()
{
    CHECK_DETAIL(readerDepth != 0, "ELF metadata must be consumed inside a reader scope");
}


} // namespace MapleRuntime
