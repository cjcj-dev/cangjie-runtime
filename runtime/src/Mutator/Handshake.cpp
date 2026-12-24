#include "Handshake.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <thread>

#include "Mutator.h"
#include "Mutator.inline.h"
#include "MutatorManager.h"
#include "ThreadLocal.h"
#include "ThreadSMR.h"
#include "VMOperation.h"
#include "Common/Runtime.h"

namespace MapleRuntime {
namespace {
thread_local HandshakeState nativeHandshakeState{nullptr};

}

HandshakeState& Handshake::Current()
{
    Mutator* thread = ThreadLocal::GetMutator();
    return thread != nullptr ? thread->GetHandshakeState() : nativeHandshakeState;
}

HandshakeOperation::HandshakeOperation(HandshakeClosure* cl, Mutator* target)
    : cl_(cl), target_(target), requester_(ThreadLocal::GetMutator()),
      targetIncarnation_(target == nullptr ? 0 : target->Incarnation()) {}

void HandshakeOperation::execute_on(Mutator* thread, Mutator* executor, uint64_t expectedIncarnation)
{
    if (thread == nullptr) {
        prepare(nullptr, executor);
        do_handshake(nullptr);
        return;
    }
    auto lock = thread->LockLifecycle();
    if (!thread->IsGCDetached() && thread->Incarnation() == expectedIncarnation) {
        prepare(thread, executor);
        do_handshake(thread);
    } else {
        pending_.fetch_sub(1, std::memory_order_release);
    }
}

// HotSpot handshake.cpp:316-330: closures may read both target stack oops
// and handles owned by the requester, before either thread resumes.
void HandshakeOperation::prepare(Mutator* target, Mutator* executingThread)
{
    if (target != nullptr && target->IsGCDetached()) { return; }
    if (target != nullptr && target != executingThread) {
        StackWatermarkSet::start_processing(*target);
    }
    if (requester_ != nullptr && requester_ != executingThread) {
        StackWatermarkSet::start_processing(*requester_);
    }
}

void HandshakeOperation::do_handshake(Mutator* thread)
{
    if (thread == nullptr || !thread->IsGCDetached()) { cl_->do_thread(thread); }
    pending_.fetch_sub(1, std::memory_order_release);
}

// HotSpot handshake.cpp:507-513. Every operation here is synchronous and
// owned by its requester, so only the queue nodes are released.
HandshakeState::~HandshakeState()
{
    auto all = [](const Entry&) { return true; };
    while (has_operation()) {
        (void)queue_.pop(all);
    }
}

void HandshakeState::add_operation(HandshakeOperation* op)
{
    // HotSpot handshake.cpp:515-519: adds are done lock free and so is arming.
    const uint64_t incarnation = op->target() != nullptr ? op->target_incarnation() :
        (handshakee_ == nullptr ? 0 : handshakee_->Incarnation());
    enqueue_operation(op, incarnation);
    // UpdatePollValues disarms its poll word, fences, and rereads the queue
    // head. HotSpot's conservative cmpxchg in push ends in a full barrier; the
    // seq_cst compare-exchange here does not order the release store that
    // arms the poll against that fence. With this fence, a reread that misses
    // the push comes first in the seq_cst order, so its disarm comes before
    // the arm below in the poll word's modification order.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    // A logical target may migrate between carriers while the poll is armed.
    ArmAllThreadPolls();
}

bool HandshakeState::operation_pending(HandshakeOperation* op)
{
    std::lock_guard<std::mutex> lock(lock_);
    MatchOp mo(op);
    return queue_.contains(mo);
}

HandshakeOperation* HandshakeState::get_op()
{
    return queue_.peek().op;
}

void HandshakeState::remove_op(HandshakeOperation* op)
{
    MatchOp mo(op);
    const Entry removed = queue_.pop(mo);
    MRT_ASSERT(removed.op == op, "handshake operation was not queued");
    (void)removed;
}

bool HandshakeState::process_by_self()
{
    for (;;) {
        std::lock_guard<std::mutex> lock(lock_);
        const Entry entry = queue_.peek();
        HandshakeOperation* op = entry.op;
        if (op == nullptr) {
            break;
        }
        if (op->target() != nullptr && op->target() != handshakee_) {
            break;
        }
        op->execute_on(handshakee_, handshakee_, entry.expectedIncarnation);
        remove_op(op);
    }
    // All current operations are synchronous; only an asynchronous operation
    // that blocks would require the safepoint loop to recheck (handshake.cpp:640).
    return false;
}

bool HandshakeState::possibly_can_process()
{
    // Rechecked while holding lock_ and after claim_handshake saw a queued
    // operation: an owner whose leave_safe store comes later finds that
    // operation and waits on lock_ before it resumes or migrates into managed
    // execution (HotSpot handshake.cpp:707-709).
    return observed_safe();
}

bool HandshakeState::claim_handshake()
{
    if (!lock_.try_lock()) {
        return false;
    }
    if (queue_.is_empty()) {
        lock_.unlock();
        return false;
    }
    return true;
}

bool HandshakeState::try_process()
{
    if (!has_operation()) {
        return false;
    }
    if (!possibly_can_process()) {
        return false;
    }
    if (!claim_handshake()) {
        return false;
    }
    if (!possibly_can_process()) {
        lock_.unlock();
        return false;
    }
    const Entry entry = queue_.peek();
    HandshakeOperation* op = entry.op;
    if (op == nullptr) {
        lock_.unlock();
        return false;
    }
    if (op->target() != nullptr && op->target() != handshakee_) {
        lock_.unlock();
        return false;
    }
    op->execute_on(handshakee_, ThreadLocal::GetMutator(), entry.expectedIncarnation);
    remove_op(op);
    lock_.unlock();
    return true;
}

// The thread "cannot possibly continue without getting caught by the mutex"
// (HotSpot handshake.cpp:707-709). A handshaker that takes lock_ after this
// returns reads inSafe_ == 0 and declines.
void HandshakeState::leave_safe_slow()
{
    std::lock_guard<std::mutex> lock(lock_);
}

namespace {
// HotSpot handshake.cpp:109-187. While targets keep making progress the
// requester spins; after a bounded spin without any it sleeps, so it stops
// competing for a CPU with the targets it is waiting for.
class HandshakeSpinYield {
public:
    HandshakeSpinYield() : start_(Clock::now()), lastSpinStart_(start_) {}

    // One round over the targets: how many still hold an operation, and
    // whether this thread executed one of them.
    void process(size_t pending, bool executed)
    {
        const auto now = Clock::now();
        if (executed || pending != lastPending_) {
            lastPending_ = pending;
            lastSpinStart_ = now;
            return;
        }
        if (now - lastSpinStart_ > SpinTime()) {
            // handshake.cpp:120-128: naps of 10us for the first millisecond.
            if (now - start_ < std::chrono::milliseconds(1)) {
                std::this_thread::sleep_for(std::chrono::microseconds(10));
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            lastSpinStart_ = Clock::now();
        }
    }

private:
    using Clock = std::chrono::steady_clock;

    // 5us for each other CPU, at most 100us, and zero on a uniprocessor.
    static std::chrono::microseconds SpinTime()
    {
        static const std::chrono::microseconds spinTime(
            std::min(100U, 5U * (std::max(1U, std::thread::hardware_concurrency()) - 1U)));
        return spinTime;
    }

    const Clock::time_point start_;
    Clock::time_point lastSpinStart_;
    size_t lastPending_ = 0;
};

// The wait loop of handshake.cpp:284-302 and 426-445. A target whose queue is
// empty has run its operation, because the operation is removed only after it
// ran. Drop that target rather than polling it again in every later round.
void WaitForCompletion(const HandshakeOperation& op, HandshakeState** targets, size_t count)
{
    HandshakeSpinYield spinYield;
    while (!op.is_completed()) {
        bool executed = false;
        size_t pending = 0;
        for (size_t i = 0; i < count; ++i) {
            HandshakeState* const state = targets[i];
            executed = state->try_process() || executed;
            if (state->has_operation()) { targets[pending++] = state; }
        }
        count = pending;
        if (op.is_completed()) { break; }
        spinYield.process(pending, executed);
    }
}

// HotSpot handshake.cpp:394-446. A native requester cannot participate in
// safepoints, so let the VM thread help the target between safepoint operations.
class VM_HandshakeOneThread final : public VMOperation {
public:
    explicit VM_HandshakeOneThread(HandshakeOperation& op) : op_(op) {}
    const char* name() const override { return op_.closure()->name(); }
    bool evaluate_at_safepoint() const override { return false; }
    void doit() override
    {
        HandshakeState& state = op_.target()->GetHandshakeState();
        state.add_operation(&op_);
        HandshakeState* target = &state;
        WaitForCompletion(op_, &target, 1);
    }
private:
    HandshakeOperation& op_;
};

// HotSpot handshake.cpp:245-314: global handshakes are concurrent VM ops.
class VM_HandshakeAllThreads final : public VMOperation {
public:
    explicit VM_HandshakeAllThreads(HandshakeOperation* op) : op_(op) {}
    const char* name() const override { return op_->closure()->name(); }
    bool evaluate_at_safepoint() const override { return false; }
    void doit() override
    {
        ThreadsListHandle threads;
        // Keep the SMR handle alive while retrying the issued handshakes.
        // Indexed lookup walks the snapshot tree and also visits parked,
        // GC-detached carriers that received no operation.
        std::vector<HandshakeState*> targets;
        const size_t count = threads.length();
        targets.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            Mutator* thread = threads.thread_at(i);
            auto lock = thread->LockLifecycle();
            if (thread->IsGCDetached()) { continue; }
            auto& state = thread->GetHandshakeState();
            state.enqueue_operation(op_, thread->Incarnation());
            targets.push_back(&state);
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (targets.empty()) { return; }
        ArmAllThreadPolls();
        // handshake.cpp:274-280: count after arming; pending starts at one.
        op_->add_target_count(targets.size() - 1);
        WaitForCompletion(*op_, targets.data(), targets.size());
    }
private:
    HandshakeOperation* const op_;
};
} // namespace

void Handshake::execute(HandshakeClosure* cl)
{
    if (cl == nullptr) { return; }
    HandshakeOperation op(cl, nullptr);
    VM_HandshakeAllThreads handshake(&op);
    VMThread::execute(&handshake);
}

void Handshake::execute(HandshakeClosure* cl, Mutator* target)
{
    if (cl == nullptr || target == nullptr) { return; }
    ThreadsListHandle threads;
    if (!threads.includes(target)) { return; }
    HandshakeOperation op(cl, target);
    VM_HandshakeOneThread handshake(op);
    if (VMThread::is_VM_thread()) {
        handshake.doit();
    } else {
        VMThread::execute(&handshake);
    }
}

void ArmThreadPoll(ThreadLocalData* tls)
{
    if (tls != nullptr) {
        tls->SetPollWord(ThreadLocalData::PollBit);
    }
}

void ArmAllThreadPolls()
{
    MutatorManager::Instance().ForEachMarkFlushTls([](ThreadLocalData* tls) { ArmThreadPoll(tls); });
}

bool GlobalPoll()
{
    return Runtime::CurrentRef() != nullptr && MutatorManager::Instance().SyncTriggered();
}

bool HasPendingSafepoint(ThreadLocalData* tls)
{
    return GlobalPoll() || (tls != nullptr && tls->mutator != nullptr &&
                            tls->mutator->GetHandshakeState().has_operation());
}

void UpdatePollValues(ThreadLocalData* tls)
{
    if (tls == nullptr || tls != ThreadLocal::GetThreadLocalData()) {
        return;
    }
    // OpenJDK safepointMechanism.inline.hpp:66-82 and
    // safepointMechanism.cpp:94-128. A carrier may update its poll while
    // the logical owner is parked. Recheck the epoch across disarm as well
    // as the safepoint requests, so a racing flip keeps the poll armed.
    const auto needsPoll = [tls] {
        return HasPendingSafepoint(tls) ||
               (tls->mutator != nullptr && !tls->mutator->GetStackWatermark().processing_started());
    };
    for (;;) {
        const bool armed = needsPoll();
        const uintptr_t watermark = tls->mutator == nullptr ? 0 :
            StackWatermarkSet::lowest_watermark(*tls->mutator);
        // HotSpot safepointMechanism.cpp:81-94: same word, three states.
        const uintptr_t pollWord = armed ? ThreadLocalData::PollBit :
            (watermark == 0 ? ThreadLocalData::DisarmedPollWord : watermark);
        tls->SetPollWord(pollWord);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (!armed && needsPoll()) {
            continue;
        }
        break;
    }
}
} // namespace MapleRuntime
