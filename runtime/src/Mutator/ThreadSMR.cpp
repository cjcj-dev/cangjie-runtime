// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "ThreadSMR.h"
#include "Mutator.h"
#include <algorithm>
#include <condition_variable>
#include <list>
#include <mutex>
#include <vector>

namespace MapleRuntime {
namespace {
struct SMRState {
    std::mutex mutex;
    std::condition_variable released;
    ThreadsList bootstrap;
    std::atomic<ThreadsList*> current{&bootstrap};
    ThreadsList* retired = nullptr;
    std::list<SMRThread*> executors;
    std::vector<uintptr_t> hazards;
    // HotSpot threadSMR.hpp / threadSMR.cpp:557-567: double-checked fast-path
    // flags avoid acquiring State().mutex on every ThreadsListHandle release.
    std::atomic<size_t> deleteNotify{0};
    std::atomic<bool> hasRetired{false};
};
SMRState& State()
{
    static SMRState state;
    return state;
}
// Trivial TLS identifies the explicitly scoped executor. No TLS destructor
// registration (and therefore no platform loader lock) is needed here.
thread_local SMRThread* currentExecutor = nullptr;
SMRThread& CurrentExecutor()
{
    return *currentExecutor;
}
constexpr uintptr_t TAG = 1;
#if defined(MRT_TESTABLE_INTERNALS)
std::atomic<void (*)()> reclaimScanBreakpoint{nullptr};
#endif
}

SMRThread::SMRThread() : previousExecutor(currentExecutor)
{
    if (previousExecutor != nullptr) { return; }
    currentExecutor = this;
    std::lock_guard<std::mutex> lock(State().mutex);
    State().executors.push_back(this);
}
SMRThread::~SMRThread()
{
    if (previousExecutor != nullptr) { return; }
    CHECK_DETAIL(listPtr == nullptr && hazard.load() == 0, "thread exited with an SMR handle");
    std::lock_guard<std::mutex> lock(State().mutex);
    State().executors.remove(this);
    currentExecutor = nullptr;
}

#if defined(MRT_TESTABLE_INTERNALS)
void ThreadsSMRSupport::SetReclaimScanBreakpoint(void (*callback)())
{
    reclaimScanBreakpoint.store(callback);
}
#endif

// Each leaf describes 64 aligned pointer identities. An internal node
// branches at the highest differing address bit. Updates copy at most one
// node per pointer bit, independent of the number of registered threads.
struct ThreadsList::Node {
    using Ptr = std::shared_ptr<const Node>;
    uintptr_t key;
    uintptr_t split = 0;
    size_t count;
    Ptr children[2];
    uint64_t members = 0;
    std::shared_ptr<std::atomic<uint64_t>> active;

    Node(uintptr_t key, uint64_t members, std::shared_ptr<std::atomic<uint64_t>> active)
        : key(key), count(__builtin_popcountll(members)), members(members), active(std::move(active)) {}
    Node(uintptr_t split, Ptr left, Ptr right)
        : key(left->key), split(split), count(left->count + right->count),
          children{std::move(left), std::move(right)} {}

    const Node* leaf(uintptr_t wanted) const
    {
        auto* node = this;
        while (node->split != 0) { node = node->children[(wanted & node->split) != 0].get(); }
        return node->key == wanted ? node : nullptr;
    }
    static Ptr update(const Ptr& node, uintptr_t key, uint64_t bit, bool add,
                      std::shared_ptr<std::atomic<uint64_t>>& activity)
    {
        if (!node) {
            CHECK(add);
            activity = std::make_shared<std::atomic<uint64_t>>(0);
            return std::make_shared<Node>(key, bit, activity);
        }
        const uintptr_t different = key ^ node->key;
        const uintptr_t split = different == 0 ? 0 :
            uintptr_t{1} << (63 - __builtin_clzll(different));
        if (split > node->split) {
            CHECK(add);
            auto fresh = update(nullptr, key, bit, true, activity);
            return (key & split) ? std::make_shared<Node>(split, node, fresh) :
                                   std::make_shared<Node>(split, fresh, node);
        }
        if (node->split == 0) {
            CHECK(((node->members & bit) == 0) == add);
            activity = node->active;
            const uint64_t members = node->members ^ bit;
            return members ? std::make_shared<Node>(key, members, activity) : nullptr;
        }
        const size_t side = (key & node->split) != 0;
        auto changed = update(node->children[side], key, bit, add, activity);
        const auto& other = node->children[1 - side];
        if (!changed) { return other; }
        return side ? std::make_shared<Node>(node->split, other, changed) :
                      std::make_shared<Node>(node->split, changed, other);
    }

    Mutator* member(unsigned lane) const
    {
        return reinterpret_cast<Mutator*>(((key << 6) + lane) * slotAlignment);
    }
    void visit(const std::function<void(Mutator&)>& visitor) const
    {
        if (split != 0) {
            children[0]->visit(visitor);
            children[1]->visit(visitor);
            return;
        }
        uint64_t bits = members & active->load(std::memory_order_acquire);
        while (bits != 0) {
            visitor(*member(__builtin_ctzll(bits)));
            bits &= bits - 1;
        }
    }
};

size_t ThreadsList::length() const { return root ? root->count : 0; }

Mutator* ThreadsList::thread_at(size_t i) const
{
    auto* node = root.get();
    while (node->split != 0) {
        const size_t left = node->children[0]->count;
        if (i < left) { node = node->children[0].get(); }
        else { i -= left; node = node->children[1].get(); }
    }
    auto bits = node->members;
    while (i-- != 0) { bits &= bits - 1; }
    return node->member(__builtin_ctzll(bits));
}

bool ThreadsList::includes(const Mutator* thread) const
{
    const auto index = slot(thread);
    const auto* node = root ? root->leaf(index >> 6) : nullptr;
    return node && (node->members & (uint64_t{1} << (index % 64)));
}

void ThreadsList::visit_active(const std::function<void(Mutator&)>& visit) const
{
    if (root) { root->visit(visit); }
}

ThreadsList* ThreadsSMRSupport::get_java_thread_list() { return State().current.load(); }

void ThreadsSMRSupport::add_thread(Mutator* thread)
{
    std::shared_ptr<std::atomic<uint64_t>> activity;
    add_thread(thread, activity);
}

void ThreadsSMRSupport::add_thread(Mutator* thread, std::shared_ptr<std::atomic<uint64_t>>& activity)
{
    std::lock_guard<std::mutex> lock(State().mutex);
    auto* old = get_java_thread_list();
    auto next = std::make_unique<ThreadsList>();
    const auto index = ThreadsList::slot(thread);
    const uint64_t bit = uint64_t{1} << (index % 64);
    next->root = ThreadsList::Node::update(old->root, index >> 6, bit, true, activity);
    activity->fetch_or(bit, std::memory_order_release);
    State().current.store(next.release());
    free_list(old);
}

void ThreadsSMRSupport::remove_thread(Mutator* thread)
{
    std::lock_guard<std::mutex> lock(State().mutex);
    auto* old = get_java_thread_list();
    auto next = std::make_unique<ThreadsList>();
    const auto index = ThreadsList::slot(thread);
    const uint64_t bit = uint64_t{1} << (index % 64);
    std::shared_ptr<std::atomic<uint64_t>> activity;
    next->root = ThreadsList::Node::update(old->root, index >> 6, bit, false, activity);
    activity->fetch_and(~bit, std::memory_order_release);
    State().current.store(next.release());
    free_list(old);
}

// threadSMR.cpp:912: only lists absent from hazards and nested handles can
// be reclaimed. Tagged hazards participate by address, without dereference.
void ThreadsSMRSupport::free_list(ThreadsList* list)
{
    auto& state = State();
    if (list != nullptr && list != &state.bootstrap) {
        list->next = state.retired;
        state.retired = list;
    }
    if (state.retired != nullptr) {
        // Publish before scanning hazards so any concurrent reader clearing its
        // hazard either lets us observe hazard == 0 or observes hasRetired.
        state.hasRetired.store(true, std::memory_order_seq_cst);
    }
    // threadSMR.cpp:932-938: gather every hazard ptr first, then an acquire
    // barrier, and only then read the nested reference counters. Reading the
    // counters before the hazards can miss a nested handoff that bumps the
    // counter after we read it but before we scan the hazard.
    auto& hazards = state.hazards;
    hazards.clear();
    hazards.reserve(state.executors.size());
    for (auto* executor : state.executors) {
        hazards.push_back(executor->hazard.load() & ~TAG);
    }
#if defined(MRT_TESTABLE_INTERNALS)
    if (auto breakpoint = reclaimScanBreakpoint.load()) { breakpoint(); }
#endif
    std::atomic_thread_fence(std::memory_order_acquire);
    for (auto** link = &state.retired; *link != nullptr;) {
        auto* candidate = *link;
        bool protectedList = candidate->nestedHandleCount.load() != 0;
        for (auto hazard : hazards) {
            protectedList |= hazard == reinterpret_cast<uintptr_t>(candidate);
        }
        if (protectedList) {
            link = &candidate->next;
        } else {
            *link = candidate->next;
            delete candidate;
        }
    }
    state.hasRetired.store(state.retired != nullptr, std::memory_order_release);
}

// Called under the registration/deletion lock, as in threadSMR.cpp:985.
bool ThreadsSMRSupport::is_a_protected_JavaThread(Mutator* target)
{
    for (auto* executor : State().executors) {
        uintptr_t hazard = executor->hazard.load();
        if ((hazard & TAG) != 0) {
            // Win against acquisition and invalidate, or observe its verified
            // pointer. An unverified pointer must never be dereferenced.
            if (executor->hazard.compare_exchange_strong(hazard, 0)) { continue; }
        }
        if (hazard != 0 && (hazard & TAG) == 0 &&
            reinterpret_cast<ThreadsList*>(hazard)->includes(target)) { return true; }
    }
    for (auto* list = State().retired; list != nullptr; list = list->next) {
        if (list->nestedHandleCount.load() != 0 && list->includes(target)) { return true; }
    }
    return false;
}

void ThreadsSMRSupport::wait_until_not_protected(Mutator* thread)
{
    auto& state = State();
    std::unique_lock<std::mutex> lock(state.mutex);
    // HotSpot threadSMR.cpp:985,1021: publish deleteNotify before scanning
    // hazards so SafeThreadsListPtr::release_stable_list takes the wakeup path.
    state.deleteNotify.fetch_add(1, std::memory_order_seq_cst);
    state.released.wait(lock, [&] { return !is_a_protected_JavaThread(thread); });
    state.deleteNotify.fetch_sub(1, std::memory_order_release);
}

void ThreadsSMRSupport::smr_delete(Mutator* thread)
{
    wait_until_not_protected(thread);
    delete thread;
}

void ThreadsSMRSupport::release_stable_list_wake_up()
{
    std::lock_guard<std::mutex> lock(State().mutex);
    free_list(nullptr);
    State().released.notify_all();
}

SafeThreadsListPtr::SafeThreadsListPtr() : thread(&CurrentExecutor()) { acquire_stable_list(); }
SafeThreadsListPtr::~SafeThreadsListPtr() { release_stable_list(); }

void SafeThreadsListPtr::acquire_stable_list()
{
    previous = thread->listPtr;
    thread->listPtr = this;
    if (thread->hazard.load() == 0 && previous == nullptr) {
        acquire_stable_list_fast_path();
    } else {
        acquire_stable_list_nested_path();
    }
}

// threadSMR.cpp:433-478: publish tagged, validate current, verify by CAS.
void SafeThreadsListPtr::acquire_stable_list_fast_path()
{
    for (;;) {
        auto* list = ThreadsSMRSupport::get_java_thread_list();
        uintptr_t tagged = reinterpret_cast<uintptr_t>(list) | TAG;
        thread->hazard.store(tagged);
        if (ThreadsSMRSupport::get_java_thread_list() != list) { continue; }
        if (thread->hazard.compare_exchange_strong(tagged, reinterpret_cast<uintptr_t>(list))) {
            heldList = list;
            return;
        }
    }
}

void SafeThreadsListPtr::acquire_stable_list_nested_path()
{
    if (!previous->hasRefCount) {
        previous->heldList->nestedHandleCount.fetch_add(1);
        previous->hasRefCount = true;
    }
    thread->hazard.store(0);
    acquire_stable_list_fast_path();
}

void SafeThreadsListPtr::release_stable_list()
{
    CHECK_DETAIL(thread->listPtr == this, "SMR handles must be released in stack order");
    thread->listPtr = previous;
    thread->hazard.store(0, std::memory_order_seq_cst);
    if (hasRefCount) { heldList->nestedHandleCount.fetch_sub(1, std::memory_order_seq_cst); }
    // HotSpot threadSMR.cpp:557-567: double-check delete_notify (and pending
    // retired lists) before taking the global Thread-SMR lock.
    auto& state = State();
    if (UNLIKELY(state.deleteNotify.load(std::memory_order_seq_cst) != 0 ||
                 state.hasRetired.load(std::memory_order_seq_cst))) {
        ThreadsSMRSupport::release_stable_list_wake_up();
    }
}
} // namespace MapleRuntime
