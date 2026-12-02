#include "Handshake.h"

#include <mutex>
#include <thread>
#include <unordered_set>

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
std::mutex g_cpuProfilePendingLock;
std::unordered_set<Mutator*> g_cpuProfilePending;
std::atomic<bool> g_hasPendingCpuProfile{false};

// HotSpot handshake.cpp:495-497.
bool all_ops_filter(HandshakeOperation*) { return true; }
}

HandshakeState& Handshake::Current()
{
    Mutator* thread = ThreadLocal::GetMutator();
    return thread != nullptr ? thread->GetHandshakeState() : nativeHandshakeState;
}

HandshakeOperation::HandshakeOperation(HandshakeClosure* cl, Mutator* target)
    : cl_(cl), target_(target), requester_(ThreadLocal::GetMutator()) {}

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
    while (has_operation()) {
        (void)queue_.pop(all_ops_filter);
    }
}

void HandshakeState::add_operation(HandshakeOperation* op)
{
    // HotSpot handshake.cpp:515-519: adds are done lock free and so is arming.
    enqueue_operation(op);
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

HandshakeOperation* HandshakeState::get_op_for_self()
{
    return queue_.peek();
}

HandshakeOperation* HandshakeState::get_op()
{
    return get_op_for_self();
}

void HandshakeState::remove_op(HandshakeOperation* op)
{
    MatchOp mo(op);
    HandshakeOperation* removed = queue_.pop(mo);
    MRT_ASSERT(removed == op, "handshake operation was not queued");
    (void)removed;
}

bool HandshakeState::process_by_self()
{
    for (;;) {
        std::lock_guard<std::mutex> lock(lock_);
        HandshakeOperation* op = get_op_for_self();
        if (op == nullptr) {
            break;
        }
        if (op->target() != nullptr && op->target() != handshakee_) {
            break;
        }
        op->prepare(handshakee_, handshakee_);
        op->do_handshake(handshakee_);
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
    HandshakeOperation* op = get_op();
    if (op == nullptr) {
        lock_.unlock();
        return false;
    }
    if (op->target() != nullptr && op->target() != handshakee_) {
        lock_.unlock();
        return false;
    }
    op->prepare(handshakee_, ThreadLocal::GetMutator());
    op->do_handshake(handshakee_);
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
void WaitHandshakeOperation(HandshakeOperation& op, const ThreadsListHandle& threads)
{
    Mutator* current = ThreadLocal::GetMutator();
    while (!op.is_completed()) {
        for (size_t i = 0; i < threads.length(); ++i) {
            Mutator* target = threads.thread_at(i);
            if (op.target() != nullptr && target != op.target()) { continue; }
            if (target == current) {
                ProcessSafepointIfRequested(ThreadLocal::GetThreadLocalData());
            } else {
                (void)target->GetHandshakeState().try_process();
            }
        }
        if (!op.is_completed()) { std::this_thread::yield(); }
    }
}
} // namespace

namespace {
// HotSpot handshake.cpp:245-314: global handshakes are concurrent VM ops.
class VM_HandshakeAllThreads final : public VMOperation {
public:
    explicit VM_HandshakeAllThreads(HandshakeOperation* op) : op_(op) {}
    const char* name() const override { return op_->closure()->name(); }
    bool evaluate_at_safepoint() const override { return false; }
    void doit() override
    {
        ThreadsListHandle threads;
        size_t issued = 0;
        for (size_t i = 0; i < threads.length(); ++i) {
            threads.thread_at(i)->GetHandshakeState().enqueue_operation(op_);
            ++issued;
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (issued == 0) { return; }
        ArmAllThreadPolls();
        // handshake.cpp:274-280: count after arming; pending starts at one.
        op_->add_target_count(issued - 1);
        do {
            for (size_t i = 0; i < threads.length(); ++i) {
                (void)threads.thread_at(i)->GetHandshakeState().try_process();
            }
            if (!op_->is_completed()) { std::this_thread::yield(); }
        } while (!op_->is_completed());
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
    target->GetHandshakeState().add_operation(&op);
    WaitHandshakeOperation(op, threads);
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

void PublishCpuProfileRequest(Mutator* mutator)
{
    if (mutator == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_cpuProfilePendingLock);
    mutator->SetSuspensionFlag(Mutator::SUSPENSION_FOR_CPU_PROFILE);
    g_cpuProfilePending.insert(mutator);
    g_hasPendingCpuProfile.store(true, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    ArmAllThreadPolls();
}

void ConsumeCpuProfileRequest(Mutator* mutator)
{
    if (mutator == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_cpuProfilePendingLock);
    g_cpuProfilePending.erase(mutator);
    g_hasPendingCpuProfile.store(!g_cpuProfilePending.empty(), std::memory_order_release);
    mutator->ClearSuspensionFlag(Mutator::SUSPENSION_FOR_CPU_PROFILE);
    mutator->SetCpuProfileState(Mutator::FINISH_CPUPROFILE);
}

bool ClaimCpuProfileRequest(Mutator* mutator)
{
    if (mutator == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_cpuProfilePendingLock);
    const bool queued = g_cpuProfilePending.erase(mutator) != 0;
    g_hasPendingCpuProfile.store(!g_cpuProfilePending.empty(), std::memory_order_release);
    Mutator::CpuProfileState state = mutator->GetCpuProfileState();
    if (!queued && state != Mutator::NEED_CPUPROFILE) {
        return false;
    }
    mutator->SetCpuProfileState(Mutator::IN_CPUPROFILING);
    return true;
}

void CompleteCpuProfileRequest(Mutator* mutator)
{
    if (mutator == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_cpuProfilePendingLock);
    if (g_cpuProfilePending.find(mutator) == g_cpuProfilePending.end()) {
        mutator->ClearSuspensionFlag(Mutator::SUSPENSION_FOR_CPU_PROFILE);
        mutator->SetCpuProfileState(Mutator::FINISH_CPUPROFILE);
    }
}

bool CpuProfileRequestQueued(const Mutator* mutator)
{
    if (mutator == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_cpuProfilePendingLock);
    return g_cpuProfilePending.find(const_cast<Mutator*>(mutator)) != g_cpuProfilePending.end();
}

bool HasPendingCpuProfileRequest()
{
    return g_hasPendingCpuProfile.load(std::memory_order_acquire);
}

bool GlobalPoll()
{
    if (Runtime::CurrentRef() == nullptr) {
        return HasPendingCpuProfileRequest();
    }
    return HasPendingCpuProfileRequest() || MutatorManager::Instance().SyncTriggered();
}

bool HasPendingSafepoint(ThreadLocalData* tls)
{
    if (GlobalPoll()) {
        return true;
    }
    HandshakeState* state = tls != nullptr && tls->mutator != nullptr
        ? &tls->mutator->GetHandshakeState() : nullptr;
    if (state != nullptr && state->has_operation()) {
        return true;
    }
    if (tls != nullptr && tls->mutator != nullptr &&
        tls->mutator->HasSuspensionRequest(Mutator::SUSPENSION_FOR_CPU_PROFILE)) {
        return true;
    }
    if (Runtime::CurrentRef() == nullptr) {
        return false;
    }
    return MutatorManager::Instance().TlsHasMarkFlushPending(tls);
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
