// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zTask.hpp"
#include "Heap/z/zWorkers.inline.hpp"
#include "Heap/z/zIterator.inline.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zUncoloredRoot.inline.hpp"
#include "Mutator/Mutator.inline.h"
#include "Heap/z/zAbort.inline.hpp"
#include "Heap/z/zBreakpoint.hpp"
#include "Common/Mutex.h"
#include "Heap/z/zVerify.hpp"
#include "Heap/z/zResurrection.hpp"
#include "Heap/z/zMark.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <unistd.h>

#include "Concurrency/Concurrency.h"
#include "CangjieRuntime.h"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Heap/z/zRelocationSetSelector.inline.hpp"
#include "Heap/z/zRelocate.hpp"
#include "Heap/z/zJNICritical.hpp"
#include "Heap/z/zPageTable.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zWeakRootsProcessor.hpp"
#include "Common/SuspendibleThreadSet.h"
#include "Sync/Sync.h"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zGeneration.inline.hpp"
#include "Heap/z/zStackWatermark.hpp"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/MArray.inline.h"
#include "UnwindStack/StackFrameCursor.h"
#include "ObjectModel/RefField.inline.h"
#include "Mutator/Handshake.h"
#include "TypeInfoManager.h"
#include "Heap/z/zRelocate.hpp"

#include "Heap/z/z_globals.hpp"
#include "Heap/z/zGCIdPrinter.hpp"
namespace MapleRuntime {
// ZGC zGeneration.cpp:161-163.
void ZGeneration::mark_flush(ThreadGCData& data)
{
    mark->Flush(data);
}


// ZGC zGeneration.cpp:69-76: one generation timer per young collection type.
static const ZStatPhaseGeneration ZPhaseGenerationYoung[] {
    {"Young Generation", ZGenerationId::young},
    {"Young Generation (Promote All)", ZGenerationId::young},
    {"Young Generation (Collect Roots)", ZGenerationId::young},
    {"Young Generation", ZGenerationId::young}
};
static const ZStatPhaseGeneration ZPhaseGenerationOld("Old Generation", ZGenerationId::old);

// ZGC zGeneration.cpp:78-98: phase identity is selected at the VM operation or concurrent entry.
static const ZStatPhasePause ZPhasePauseMarkStartYoung("Pause Mark Start", ZGenerationId::young);
static const ZStatPhasePause ZPhasePauseMarkStartYoungAndOld("Pause Mark Start (Major)", ZGenerationId::young);
static const ZStatPhasePause ZPhasePauseMarkEndYoung("Pause Mark End", ZGenerationId::young);
static const ZStatPhasePause ZPhasePauseRelocateStartYoung("Pause Relocate Start", ZGenerationId::young);
static const ZStatPhasePause ZPhasePauseMarkEndOld("Pause Mark End", ZGenerationId::old);
static const ZStatPhasePause ZPhasePauseRelocateStartOld("Pause Relocate Start", ZGenerationId::old);
static const ZStatPhaseConcurrent ZPhaseConcurrentMarkYoung("Concurrent Mark", ZGenerationId::young);
static const ZStatPhaseConcurrent ZPhaseConcurrentMarkContinueYoung("Concurrent Mark Continue", ZGenerationId::young);
static const ZStatPhaseConcurrent ZPhaseConcurrentMarkFreeYoung("Concurrent Mark Free", ZGenerationId::young);
static const ZStatPhaseConcurrent ZPhaseConcurrentResetRelocationSetYoung("Concurrent Reset Relocation Set", ZGenerationId::young);
static const ZStatPhaseConcurrent ZPhaseConcurrentSelectRelocationSetYoung("Concurrent Select Relocation Set", ZGenerationId::young);
static const ZStatPhaseConcurrent ZPhaseConcurrentRelocateYoung("Concurrent Relocate", ZGenerationId::young);
static const ZStatPhaseConcurrent ZPhaseConcurrentMarkOld("Concurrent Mark", ZGenerationId::old);
static const ZStatPhaseConcurrent ZPhaseConcurrentMarkContinueOld("Concurrent Mark Continue", ZGenerationId::old);
static const ZStatPhaseConcurrent ZPhaseConcurrentMarkFreeOld("Concurrent Mark Free", ZGenerationId::old);
static const ZStatPhaseConcurrent ZPhaseConcurrentResetRelocationSetOld("Concurrent Reset Relocation Set", ZGenerationId::old);
static const ZStatPhaseConcurrent ZPhaseConcurrentSelectRelocationSetOld("Concurrent Select Relocation Set", ZGenerationId::old);
static const ZStatPhaseConcurrent ZPhaseConcurrentRelocateOld("Concurrent Relocate", ZGenerationId::old);
static const ZStatPhaseConcurrent ZPhaseConcurrentProcessNonStrongOld("Concurrent Process Non-Strong", ZGenerationId::old);
static const ZStatPhaseConcurrent ZPhaseConcurrentRemapRootsOld("Concurrent Remap Roots", ZGenerationId::old);

static const ZStatSubPhase ZSubPhaseConcurrentMarkFollowYoung("Concurrent Mark Follow", ZGenerationId::young);
static const ZStatSubPhase ZSubPhaseConcurrentMarkRootsYoung("Concurrent Mark Roots", ZGenerationId::young);
static const ZStatSubPhase ZSubPhaseConcurrentMarkRootsOld("Concurrent Mark Roots", ZGenerationId::old);
static const ZStatSubPhase ZSubPhaseConcurrentMarkFollowOld("Concurrent Mark Follow", ZGenerationId::old);
static const ZStatSubPhase ZSubPhaseConcurrentRemapRootsColoredOld("Concurrent Remap Roots Colored", ZGenerationId::old);
static const ZStatSubPhase ZSubPhaseConcurrentRemapRootsUncoloredOld("Concurrent Remap Roots Uncolored", ZGenerationId::old);
static const ZStatSubPhase ZSubPhaseConcurrentRemapRememberedOld("Concurrent Remap Remembered", ZGenerationId::old);
ZGenerationYoung* ZGeneration::_young = nullptr;
ZGenerationOld* ZGeneration::_old = nullptr;

ZGenerationYoung::ZGenerationYoung(ZPageTable* page_table, const ZForwardingTable* old_forwarding_table,
                                     RegionManager* page_allocator)
    : ZGeneration(ZGenerationId::young), _remembered(page_table, old_forwarding_table, page_allocator)
{
    _young = this;
}
ZGenerationOld::ZGenerationOld() : ZGeneration(ZGenerationId::old)
{
    _old = this;
}

ZGenerationId ZGeneration::id() const { return _id; }

ZGenerationIdOptional ZGeneration::id_optional() const
{
    return static_cast<ZGenerationIdOptional>(id());
}

bool ZGeneration::is_young() const { return id() == ZGenerationId::young; }
bool ZGeneration::is_old() const { return id() == ZGenerationId::old; }
ZGenerationYoung* ZGeneration::young() { return _young; }
ZGenerationOld* ZGeneration::old() { return _old; }
ZGeneration* ZGeneration::generation(ZGenerationId id)
{
    return id == ZGenerationId::young ? static_cast<ZGeneration*>(_young) : static_cast<ZGeneration*>(_old);
}

ZGeneration::ZGeneration(ZGenerationId generation)
    : mark(std::make_unique<ZMark>(ZMarkStripesMax,
          generation == ZGenerationId::young ? MarkingStacks::MarkingGeneration::YOUNG
                                                 : MarkingStacks::MarkingGeneration::MAJOR)),
      _id(generation == ZGenerationId::young ? ZGenerationId::young : ZGenerationId::old),
      statHeap(),
      _relocation_set(this),
      _relocate(std::make_unique<ZRelocate>(this))
{
}

ZGeneration::~ZGeneration()
{
    StopWorkers();
}

// ZGC zGeneration.cpp:197-207: select policy at the generation boundary.
static double fragmentation_limit(ZGenerationId generation)
{
    if (generation == ZGenerationId::old) {
        return ZFragmentationLimit;
    } else {
        return ZYoungCompactionLimit;
    }
}
double ZGeneration::FragmentationLimit() const
{
    return fragmentation_limit(_id);
}



bool ZGenerationOld::active_remset_is_current() const
{
    ASSERT(_young_seqnum_at_reloc_start != 0);
    const uint32_t seqnum = ZGeneration::young()->Sequence();
    const uint32_t seqnumDiff = seqnum - _young_seqnum_at_reloc_start;
    return (seqnumDiff & 1U) == 0;
}


// ZGeneration::mark_object, zGeneration.inline.hpp:119-123.


class VM_ZOperation : public VMOperation {
private:
    const uint64_t gcId;
    [[maybe_unused]] const GCReason gcCause;
    bool success = false;
public:
    explicit VM_ZOperation(GCReason cause) : gcId(GCIdMark::Current()), gcCause(cause) {}
    virtual ~VM_ZOperation() = default;
    virtual bool do_operation() = 0;
    const char* name() const override = 0;
    bool skip_thread_oop_barriers() const override { return true; }
    bool is_gc_operation() const override { return true; }
    // ZGC 5b2d6991 zGeneration.cpp: VM_ZOperation's caller holds Heap_lock
    // across the pause, excluding Reference pending-list transfers.
    bool doit_prologue() override
    {
        HeapMonitor().lock();
        return true;
    }
    void doit_epilogue() override { HeapMonitor().unlock(); }
    void doit() override
    {
        GCIdMark gcIdMark(gcId);
        ZVerify::BeforeZOperation();
        success = do_operation();
    }
    bool pause()
    {
        // ZGC zGeneration.cpp:474-485 blocks JNI critical regions around mark
        // start and relocate start. No pause waits for raw-data holders here: a
        // raw pointer is a decoded address that a colour change cannot invalidate,
        // and ZJNICritical keeps the page of every held array out of the
        // relocation set (ZGeneration::select_relocation_set).
        VMThread::execute(this);
        return success;
    }
};

// Closes a generation's raw-data selection once its relocate-start pause has
// run, or when the cycle is abandoned before it (ZJNICritical).
class ZRawDataSelectionScope {
public:
    explicit ZRawDataSelectionScope(ZGenerationId generation) : id(generation) {}
    ~ZRawDataSelectionScope() { close(); }
    ZRawDataSelectionScope(const ZRawDataSelectionScope&) = delete;
    ZRawDataSelectionScope& operator=(const ZRawDataSelectionScope&) = delete;
    void close()
    {
        if (!closed) {
            closed = true;
            ZJNICritical::close_selection(id);
        }
    }
private:
    const ZGenerationId id;
    bool closed = false;
};

class VM_ZYoungOperation : public VM_ZOperation {
private:
    static ZDriver* driver()
    {
        return ZGeneration::young()->YoungType() == ZYoungType::minor ?
            static_cast<ZDriver*>(ZDriver::minor()) : static_cast<ZDriver*>(ZDriver::major());
    }
public:
    VM_ZYoungOperation() : VM_ZOperation(driver()->gc_cause()) {}
};

class VM_ZMarkStartYoung : public VM_ZYoungOperation {
public:
    const char* name() const override { return ZPhasePauseMarkStartYoung.Name(); }
    bool do_operation() override
    {
        ZStatTimerYoung timer(ZPhasePauseMarkStartYoung);
        ZCollectedHeap::heap()->increment_total_collections();
        ZGeneration::young()->mark_start();
        return true;
    }
};

class VM_ZMarkStartYoungAndOld : public VM_ZOperation {
public:
    VM_ZMarkStartYoungAndOld() : VM_ZOperation(ZDriver::major()->gc_cause()) {}
    const char* name() const override { return ZPhasePauseMarkStartYoungAndOld.Name(); }
    bool do_operation() override
    {
        ZStatTimerYoung timer(ZPhasePauseMarkStartYoungAndOld);
        ZCollectedHeap::heap()->increment_total_collections();
        ZGeneration::young()->mark_start();
        ZGeneration::old()->mark_start();
        return true;
    }
};

class VM_ZMarkEndYoung : public VM_ZYoungOperation {
public:
    const char* name() const override { return ZPhasePauseMarkEndYoung.Name(); }
    bool do_operation() override
    {
        ZStatTimerYoung timer(ZPhasePauseMarkEndYoung);
        return ZGeneration::young()->mark_end();
    }
};

class VM_ZRelocateStartYoung : public VM_ZYoungOperation {
public:
    const char* name() const override { return ZPhasePauseRelocateStartYoung.Name(); }
    bool do_operation() override
    {
        ZStatTimerYoung timer(ZPhasePauseRelocateStartYoung);
        ZGeneration::young()->relocate_start();
        return true;
    }
};

class VM_ZMarkEndOld : public VM_ZOperation {
public:
    VM_ZMarkEndOld() : VM_ZOperation(ZDriver::major()->gc_cause()) {}
    const char* name() const override { return ZPhasePauseMarkEndOld.Name(); }
    bool do_operation() override
    {
        ZStatTimerOld timer(ZPhasePauseMarkEndOld);
        return ZGeneration::old()->mark_end();
    }
};

class VM_ZRelocateStartOld : public VM_ZOperation {
public:
    VM_ZRelocateStartOld() : VM_ZOperation(ZDriver::major()->gc_cause()) {}
    const char* name() const override { return ZPhasePauseRelocateStartOld.Name(); }
    bool do_operation() override
    {
        ZStatTimerOld timer(ZPhasePauseRelocateStartOld);
        ZGeneration::old()->relocate_start();
        return true;
    }
};

class VM_ZVerifyOld : public VMOperation {
public:
    bool skip_thread_oop_barriers() const override { return true; }
    const char* name() const override { return "Verify Old"; }
    void doit() override { ZVerify::AfterWeakProcessing(); }
    void pause()
    {
        VMThread::execute(this);
    }
};


void ZGeneration::at_collection_start(void* timer)
{
    set_gc_timer(timer);
    CycleStats().AtStart(TimeUtil::NanoSeconds());
    // zGeneration.cpp:380-385: the heap account opens at collection start.
    statHeap.AtCollectionStart(
        Heap::GetHeap().page_allocator().Stats(this));
    Workers()->set_active();
}

void ZGeneration::at_collection_end()
{
    Workers()->set_inactive();
    // ZGC zStat.cpp:1247: warmup accounting reads the major driver cause.
    const GCReason reason = ZDriver::major()->gc_cause();
    CycleStats().AtEnd(TimeUtil::NanoSeconds(), StatWorkers(),
                       reason == GC_REASON_WARMUP, should_record_stats());
    set_gc_timer(nullptr);
}

// ZGC zGeneration.cpp:514-532: collection state belongs to the scope.
class ZGenerationCollectionScopeYoung {
private:
    YoungTypeSetter _type_setter;
    ZStatTimer _stat_timer;

public:
    ZGenerationCollectionScopeYoung(ZYoungType type, void* gc_timer)
        : _type_setter(*ZGeneration::young(), type),
          _stat_timer(ZPhaseGenerationYoung[static_cast<int>(type)])
    {
        ZGeneration::young()->at_collection_start(gc_timer);
    }

    ~ZGenerationCollectionScopeYoung()
    {
        ZGeneration::young()->at_collection_end();
    }
};

void ZGenerationYoung::collect(ZYoungType type, void* timer)
{
    ZGenerationCollectionScopeYoung scope(type, timer);
    pause_mark_start();
    // ZGC zGeneration.cpp:538-576: young keeps the driver lock throughout;
    // only the old collection scope releases it (zGeneration.cpp:995).
    concurrent_mark();
    abortpoint();
    while (!pause_mark_end()) {
        concurrent_mark_continue();
        abortpoint();
    }
    concurrent_mark_free();
    abortpoint();
    concurrent_reset_relocation_set();
    abortpoint();
    ZRawDataSelectionScope rawDataSelection(ZGenerationId::young);
    concurrent_select_relocation_set();
    abortpoint();
    drop_raw_data_held_pages();
    pause_relocate_start();
    rawDataSelection.close();
    concurrent_relocate();
}

void ZGenerationYoung::pause_mark_start()
{
    if (IsMajorRoots()) {
        VM_ZMarkStartYoungAndOld op;
        (void)op.pause();
    } else {
        VM_ZMarkStartYoung op;
        (void)op.pause();
    }
}

bool ZGenerationYoung::pause_mark_end()
{
    VM_ZMarkEndYoung op;
    return op.pause();
}

void ZGenerationYoung::mark_start()
{
    CHECK(_id == ZGenerationId::young);
    ZGlobalsPointers::flip_young_mark_start();
    ZVerify::OnColorFlip();

    Heap::GetHeap().reset_tlab_used();
    Heap::GetHeap().object_allocator().retire_pages(kPageAgeRangeYoung);
    reset_statistics();
    _seqnum++;
    set_phase(Phase::Mark);
    Mark().BindWorkers(Workers());
    Mark().Start();
    {
        _remembered.flip();
    }

    // zGeneration.cpp:880-885: mark-start sample (also resets the
    // collection's used high/low trackers, zPageAllocator.cpp:1332-1346).
    statHeap.AtMarkStart(
        Heap::GetHeap().page_allocator().UpdateAndStats(this));

}

void ZGenerationYoung::produceYoungRoots()
{
    ZStatTimerYoung timer(ZSubPhaseConcurrentMarkRootsYoung);
    // ZGC zMark.cpp:932-936: the root task publishes its worker stacks.
    ZMark::VisitMinorRoots();
}

void ZGenerationYoung::mark_follow()
{
    // ZGC zGeneration.cpp:891-895: scan remembered slots and follow root
    // work in the same worker task, including on mark-end continuation.
    ZStatTimerYoung timer(ZSubPhaseConcurrentMarkFollowYoung);
    _remembered.scan_and_follow(MarkPtr());
}

void ZGenerationYoung::concurrent_mark()
{
    ZStatTimerYoung timer(ZPhaseConcurrentMarkYoung);
    // ZGC zGeneration.cpp:665-669: roots, then combined scan and follow.
    produceYoungRoots();
    mark_follow();
}

bool ZGenerationYoung::mark_end()
{
    const bool markEndSucceeded = Mark().End();
    if (markEndSucceeded) {
        Heap::GetHeap().young().set_phase(ZGeneration::Phase::MarkComplete);
        // zGeneration.cpp:906-911: mark-end sample.
        statHeap.AtMarkEnd(
            Heap::GetHeap().page_allocator().Stats(this));
        return true;
    }

    return false;
}

void ZGenerationYoung::concurrent_mark_continue()
{
    ZStatTimerYoung timer(ZPhaseConcurrentMarkContinueYoung);
    // ZGC zGeneration.cpp:689-692 uses the same combined follow path.
    mark_follow();
}

void ZGeneration::mark_free()
{
    Mark().Free();
}

void ZGenerationYoung::concurrent_mark_free()
{
    ZStatTimerYoung timer(ZPhaseConcurrentMarkFreeYoung);
    mark_free();

}

void ZGenerationYoung::concurrent_reset_relocation_set()
{
    ZStatTimerYoung timer(ZPhaseConcurrentResetRelocationSetYoung);
    reset_relocation_set();
}

void ZGenerationYoung::concurrent_select_relocation_set()
{
    ZStatTimerYoung timer(ZPhaseConcurrentSelectRelocationSetYoung);
    select_relocation_set(YoungType() == ZYoungType::major_full_preclean);
}

void ZGenerationYoung::pause_relocate_start()
{
    VM_ZRelocateStartYoung op;
    (void)op.pause();
}

// ZGC zGeneration.cpp:650-654.
void ZGenerationYoung::flip_relocate_start()
{
    ZGlobalsPointers::flip_young_relocate_start();
    ZVerify::OnColorFlip();
}

// ZGC zGeneration.cpp:918-931: publish the phase and activate its queue
// before the relocate-start pause releases mutators.
void ZGenerationYoung::relocate_start()
{
    CHECK_DETAIL(MutatorManager::Instance().WorldStopped(), "Should be at safepoint");
    flip_relocate_start();
    set_phase(Phase::Relocate);
    StatHeap()->AtRelocateStart(
        Heap::GetHeap().page_allocator().Stats(this));
    ZRelocate::StartRelocationTasks(ZGenerationId::young);
}

void ZGenerationYoung::concurrent_relocate()
{
    ZStatTimerYoung timer(ZPhaseConcurrentRelocateYoung);
    Relocate();
}

} // namespace MapleRuntime

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zVerify.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zMark.hpp"

#include <algorithm>
#include "Base/CString.h"
#include "Common/Runtime.h"
#include "Concurrency/Concurrency.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zMark.hpp"
#include "ObjectModel/RefField.inline.h"


namespace MapleRuntime {
// ZGeneration's rendezvous only waits for in-flight mutator accesses. It
// must not start another root scan after old marking has completed
// (zGeneration.cpp:114-122,1343-1353).
class ZRendezvousHandshakeClosure final : public HandshakeClosure {
public:
    ZRendezvousHandshakeClosure() : HandshakeClosure("ZRendezvous") {}
    void do_thread(Mutator*) override {}
};

// Publish deterministic wait state under _driver_handoff_mutex before acquiring
// DriverLocker so ZDirector and direct allocation-stall dispatchers serialize
// minor admission against old-generation DriverLocker acquisitions
// (ZGC zGeneration.cpp:999,1055,1165; zDirector.cpp:607; zPageAllocator.cpp:1443,2334).
class ZMajorDriverLockWaitScope {
public:
    explicit ZMajorDriverLockWaitScope(ZGenerationOld& old_gen) : _old_gen(old_gen), _active(true)
    {
        _old_gen.begin_driver_lock_wait();
    }
    void acquired()
    {
        if (_active) {
            _old_gen.end_driver_lock_wait();
            _active = false;
        }
    }
    ~ZMajorDriverLockWaitScope() { acquired(); }

private:
    ZGenerationOld& _old_gen;
    bool _active;
};

void ZGenerationOld::process_non_strong_references()
{
    CHECK_DETAIL(Heap::GetHeap().old().is_phase_mark_complete(),
                 "non-strong references require completed old marking");
    if (Heap::GetHeap().cross_vm().export_roots().RootStorage().AllocationCount() != 0) {
        // A minor collection may run during old reference processing. Keep the
        // raw traversal stack in one relocation epoch until its results become
        // minor roots. Mutators continue to run throughout the walk.
        ZMajorDriverLockWaitScope wait(*this);
        DriverLocker locker;
        wait.acquired();
        Heap::GetHeap().cross_vm().ProcessExportRoots();
    }
    ZBreakpoint::AtAfterReferenceProcessingStarted();
    // Finalizable graphs were followed during mark discovery. This phase
    // only classifies the final strong/live state (zReferenceProcessor.cpp:285).
    ZMark::ProcessFinalizers();
    Heap::GetHeap().old().WeakRootsProcessor()->process_weak_roots();
    // zGeneration.cpp:1344-1373: finish in-flight weak loads before unblocking.
    ZRendezvousHandshakeClosure rendezvous;
    Handshake::execute(&rendezvous);
    // ZGC zGeneration.cpp:1355-1361: synchronize GC threads on VMThread,
    // leaving mutators running, then unblock resurrection.
    ZRendezvousGCThreads gcRendezvous;
    VMThread::execute(&gcRendezvous);
    ZResurrection::unblock();
    Heap::GetHeap().GetFinalizerProcessor().EnqueueReferences();
    PostTrace();
    // ZGC zGeneration.cpp:1361-1372: publish non-strong work after
    // resurrection is unblocked, before resetting the relocation set.
    Heap::GetHeap().cross_vm().PostResolveCycleTask();
}


} // namespace MapleRuntime

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zVerify.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zMark.hpp"

#include <algorithm>
#include "Base/CString.h"
#include "Common/Runtime.h"
#include "Concurrency/Concurrency.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zMark.hpp"
#include "ObjectModel/RefField.inline.h"


namespace MapleRuntime {


// Managed FinalReference carriers own registration; the external pending
// chain is rooted by FinalizerProcessor until the managed handler transfers it.


} // namespace MapleRuntime

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zVerify.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zMarkStack.hpp"
#include "Heap/z/zMark.hpp"

#include <algorithm>
#include "Base/CString.h"
#include "Common/Runtime.h"
#include "Concurrency/Concurrency.h"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zMark.hpp"
#include "ObjectModel/RefField.inline.h"


namespace MapleRuntime {
} // namespace MapleRuntime

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zCollectedHeap.hpp"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#include "Base/Log.h"
#include "Base/LogFile.h"
#include "Heap/z/zStat.hpp"
#include "Common/BaseObject.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zGeneration.inline.hpp"
#include "Common/StateWord.h"
#include "Heap/z/zForwardingTable.hpp"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zDriver.hpp"
#include "Heap/z/zHeap.hpp"
#include "Mutator/Mutator.h"
#include "TypeInfoManager.h"

namespace MapleRuntime {
void ZGeneration::log_phase_switch(Phase from, Phase to)
{
    const char* const str[] = {
        "Young Mark Start",
        "Young Mark End",
        "Young Relocate Start",
        "Old Mark Start",
        "Old Mark End",
        "Old Relocate Start"
    };
    size_t index = 0;
    if (is_old()) {
        index += 3;
    }
    if (to == Phase::Relocate) {
        index += 2;
    }
    if (from == Phase::Mark && to == Phase::MarkComplete) {
        index += 1;
    }
    (void)str;
    (void)index;
}

bool ZGenerationYoung::should_record_stats()
{
    return YoungType() == ZYoungType::minor || YoungType() == ZYoungType::major_partial_roots;
}

bool ZGenerationOld::should_record_stats()
{
    return true;
}

void ZGeneration::set_phase(Phase new_phase)
{
    log_phase_switch(_phase, new_phase);
    _phase = new_phase;
}

const char* ZGeneration::phase_to_string() const
{
    switch (_phase) {
        case Phase::Mark:
            return "Mark";
        case Phase::MarkComplete:
            return "MarkComplete";
        case Phase::Relocate:
            return "Relocate";
    }
    return "Unknown";
}


}

namespace MapleRuntime {
void ZGeneration::InitializeWorkers()
{
    CHECK(workers == nullptr);
    workers = std::make_unique<ZWorkers>(_id, &statWorkers);
    mark->BindWorkers(workers.get());
    if (_id == ZGenerationId::old) {
        weakRootsProcessor = std::make_unique<ZWeakRootsProcessor>(workers.get());
        Heap::GetHeap().GetFinalizerProcessor().GetReferenceProcessor().set_workers(workers.get());
    }
}

// ZGC zGeneration.cpp:153-155.
void ZGeneration::set_active_workers(uint32_t nworkers)
{
    Workers()->set_active_workers(nworkers);
}

void ZGeneration::StopWorkers()
{
    mark->BindWorkers(nullptr);
    weakRootsProcessor.reset();
    workers.reset();
}
}

namespace MapleRuntime {


// ZGC zGeneration.inline.hpp:170-172. The native finalizer owner stores
// the old generation's existing reference processor.
ReferenceDiscoverer* ZGenerationOld::reference_discoverer()
{
    return &Heap::GetHeap().GetFinalizerProcessor().GetReferenceProcessor();
}

// ZGC zGeneration.cpp:1296-1302: policy access belongs to the old generation.
void ZGenerationOld::set_soft_reference_policy(bool clear)
{
    Heap::GetHeap().GetFinalizerProcessor().GetReferenceProcessor().set_soft_reference_policy(clear);
}

bool ZGenerationOld::uses_clear_all_soft_reference_policy() const
{
    return Heap::GetHeap().GetFinalizerProcessor().GetReferenceProcessor()
        .uses_clear_all_soft_reference_policy();
}

void ZGenerationOld::mark_start()
{
    // zGeneration.cpp:1248
    _total_collections_at_start = ZCollectedHeap::heap()->total_collections();
    CHECK(_id == ZGenerationId::old);
    ZGlobalsPointers::flip_old_mark_start();
    ZVerify::OnColorFlip();
    Heap::GetHeap().object_allocator().retire_pages(kPageAgeRangeOld);
    reset_statistics();
    _seqnum++;
    set_phase(Phase::Mark);
    // zReferenceProcessor.cpp:347-359, zGeneration.cpp:1228: owner-cycle reset.
    Heap::GetHeap().GetFinalizerProcessor().GetReferenceProcessor().reset_statistics();
    Mark().BindWorkers(Workers());
    Mark().Start();
    // zGeneration.cpp:1238-1242: old mark-start sample.
    statHeap.AtMarkStart(
        Heap::GetHeap().page_allocator().UpdateAndStats(this));
}

bool ZGenerationOld::mark_end()
{
    // ZGenerationOld::pause_mark_end / ZMark::end: a single pause attempt.

    const bool ended = Mark().End();

    if (!ended) {

        return false;
    }
    set_phase(ZGeneration::Phase::MarkComplete);
    // zGeneration.cpp:1275-1278: old mark-end sample.
    statHeap.AtMarkEnd(
        Heap::GetHeap().page_allocator().Stats(this));
    ZVerify::AfterMark();
    ZResurrection::block();

    return true;
}

#if defined(MRT_TESTABLE_INTERNALS)
namespace {
std::mutex g_testBeforeEpilogueMutex;
std::function<void()> g_testBeforeEpilogueLock;

void InvokeTestBeforeEpilogueLock()
{
    std::function<void()> hook;
    {
        std::lock_guard<std::mutex> lock(g_testBeforeEpilogueMutex);
        hook = std::move(g_testBeforeEpilogueLock);
    }
    if (hook) {
        hook();
    }
}
} // namespace

void ZWave1GenerationTestAccess::SetTestBeforeEpilogueLock(std::function<void()> callback)
{
    std::lock_guard<std::mutex> lock(g_testBeforeEpilogueMutex);
    g_testBeforeEpilogueLock = std::move(callback);
}
#endif

void ZGenerationOld::begin_driver_lock_wait()
{
    std::lock_guard<std::mutex> lock(_driver_handoff_mutex);
    _waiting_for_driver_lock.store(true, std::memory_order_release);
}

void ZGenerationOld::end_driver_lock_wait()
{
    std::lock_guard<std::mutex> lock(_driver_handoff_mutex);
    _waiting_for_driver_lock.store(false, std::memory_order_release);
}

bool ZGenerationOld::dispatch_minor_unless_major_waiting(const ZDriverRequest& request)
{
    ZGenerationOld* const old_gen = ZGeneration::old();
    if (old_gen == nullptr) {
        ZDriver::minor()->collect(request);
        return true;
    }
    std::lock_guard<std::mutex> lock(old_gen->_driver_handoff_mutex);
    if (old_gen->_waiting_for_driver_lock.load(std::memory_order_acquire)) {
        return false;
    }
    ZDriver::minor()->collect(request);
    return true;
}

// Declared immediately before DriverUnlocker in ZGenerationCollectionScopeOld
// so begin_wait() publishes waiting state before ~DriverUnlocker() calls
// ZDriver::lock(), and ~ZMajorDriverLockReacquireGuard() clears it right after.
class ZMajorDriverLockReacquireGuard {
public:
    void begin_wait()
    {
        if (!_waiting) {
            ZGeneration::old()->begin_driver_lock_wait();
            _waiting = true;
        }
    }
    ~ZMajorDriverLockReacquireGuard()
    {
        if (_waiting) {
            ZGeneration::old()->end_driver_lock_wait();
        }
    }

private:
    bool _waiting = false;
};

// ZGC zGeneration.cpp:993-1010: the destructor body deactivates workers and
// publishes the major lock-wait state before _unlocker reacquires DriverLocker.
class ZGenerationCollectionScopeOld {
private:
    ZStatTimer _stat_timer;
    ZMajorDriverLockReacquireGuard _reacquire_guard;
    DriverUnlocker _unlocker;

public:
    ZGenerationCollectionScopeOld(void* gc_timer)
        : _stat_timer(ZPhaseGenerationOld), _reacquire_guard(), _unlocker()
    {
        ZGeneration::old()->at_collection_start(gc_timer);
    }

    ~ZGenerationCollectionScopeOld()
    {
#if defined(MRT_TESTABLE_INTERNALS)
        InvokeTestBeforeEpilogueLock();
#endif
        ZGeneration::old()->at_collection_end();
        _reacquire_guard.begin_wait();
    }
};

void ZGenerationOld::collect(void* timer)
{
    ZGenerationCollectionScopeOld scope(timer);
    concurrent_mark();
    abortpoint();
    while (!pause_mark_end()) {
        concurrent_mark_continue();
        abortpoint();
    }
    concurrent_mark_free();
    abortpoint();
    concurrent_process_non_strong_references();
    abortpoint();
    concurrent_reset_relocation_set();
    abortpoint();
    pause_verify();
    ZRawDataSelectionScope rawDataSelection(ZGenerationId::old);
    concurrent_select_relocation_set();
    abortpoint();
    {
        ZMajorDriverLockWaitScope wait_scope(*this);
        DriverLocker locker;
        wait_scope.acquired();
        // OpenJDK zGeneration.cpp:1056-1065. Complete managed root remap
        // under the driver lock before starting the old relocation epoch.
        concurrent_remap_young_roots();
        abortpoint();
        drop_raw_data_held_pages();
        pause_relocate_start();
    }
    Heap::GetHeap().page_allocator().HandleAllocStallingForYoung();
    rawDataSelection.close();
    concurrent_relocate();
}

void ZGenerationOld::mark_roots()
{
    ZStatTimerOld timer(ZSubPhaseConcurrentMarkRootsOld);
    ZMark::DoEnumeration();
}

void ZGenerationOld::mark_follow()
{
    ZStatTimerOld timer(ZSubPhaseConcurrentMarkFollowOld);
    Mark().MarkFollow();
}

void ZGenerationOld::concurrent_mark()
{
    ZStatTimerOld timer(ZPhaseConcurrentMarkOld);
    ZBreakpoint::AtAfterMarkingStarted();
    mark_roots();
    mark_follow();
    ZBreakpoint::AtBeforeMarkingCompleted();
}

bool ZGenerationOld::pause_mark_end()
{
    VM_ZMarkEndOld op;
    return op.pause();
}

void ZGenerationOld::concurrent_mark_continue()
{
    ZStatTimerOld timer(ZPhaseConcurrentMarkContinueOld);
    mark_follow();
}
void ZGenerationOld::concurrent_mark_free()
{
    ZStatTimerOld timer(ZPhaseConcurrentMarkFreeOld);
    mark_free();
}

void ZGenerationOld::concurrent_process_non_strong_references()
{
    ZStatTimerOld timer(ZPhaseConcurrentProcessNonStrongOld);
    process_non_strong_references();
}

void ZGenerationOld::concurrent_reset_relocation_set()
{
    ZStatTimerOld timer(ZPhaseConcurrentResetRelocationSetOld);
    reset_relocation_set();
}

void ZGenerationOld::pause_verify()
{
    // ZGC zGeneration.cpp:1155-1168: exclude young collections while verifying
    // old fields, so store barrier buffer lookup cannot race with base pointer installation.
    if (ZVerifyRoots || ZVerifyObjects) {
        {
            ZMajorDriverLockWaitScope wait_scope(*this);
            DriverLocker locker;
            wait_scope.acquired();
            VM_ZVerifyOld op;
            (void)op.pause();
        }
        Heap::GetHeap().page_allocator().HandleAllocStallingForYoung();
    }
}

void ZGenerationOld::concurrent_select_relocation_set()
{
    ZStatTimerOld timer(ZPhaseConcurrentSelectRelocationSetOld);
    select_relocation_set(false);
}

// ZGC zGeneration.cpp:1428-1459: remap carrier roots with process, then disarm.
class ZRemapNMethodClosure {
public:
    void DoNMethod(CJThreadRoot& root)
    {
        if (!root.is_armed()) { return; }
        ZUncoloredRootProcessOopClosure closure(root.saved_color());
        OopClosure& process = closure;
        root.oops_do([&](RootSlot& slot) { process.do_oop(&HeapSlotAt<>(static_cast<void*>(&slot))); });
        root.guard_with(ZPointerStoreGoodMask);
    }
};

// zGeneration.cpp:1470-1527: shared iterators, one worker task, then restore
// the old generation's active worker budget. Native stack/record expansion is
// the Cangjie adapter for the ZGC uncolored-root closure.
class ZRemapYoungRootsTask final : public ZTask {
    ZRemsetTableIterator remset;
    RootsIteratorAllColored colored;
    RootsIteratorAllUncolored uncolored;
    ZRemapNMethodClosure carrierClosure;
public:
    explicit ZRemapYoungRootsTask(unsigned workers)
        : ZTask("ZRemapYoungRootsTask"), remset(&Heap::GetHeap().remembered(), false),
          colored(workers, ZGenerationIdOptional::old), uncolored(ZGenerationIdOptional::old) {}
    void work() override
    {
        {
            ZStatTimerWorker timer(ZSubPhaseConcurrentRemapRootsColoredOld);
            colored.Apply([](NativeSlot& root) { (void)to_object(ZBarrier::load_barrier_on_oop_field(root.AsZPointer())); });
        }
        {
            ZStatTimerWorker timer(ZSubPhaseConcurrentRemapRootsUncoloredOld);
            uncolored.Apply([&](Mutator& mutator) {
                // ZGC ZRemapThreadClosure (zGeneration.cpp:1419-1424).
                StackWatermarkSet::finish_processing(mutator);
            }, [&](CJThreadRoot& root) { carrierClosure.DoNMethod(root); });
        }
        {
            ZStatTimerWorker timer(ZSubPhaseConcurrentRemapRememberedOld);
            Heap::GetHeap().remembered().remap_current(&remset);
        }
    }
};

void ZGenerationOld::remap_young_roots()
{
    ZWorkers& workers = *Workers();
    const uint32_t previous = workers.active_workers();
    const uint32_t requested = std::min(std::max(Heap::GetHeap().young().Workers()->active_workers() + previous,
                                                    uint32_t{1}), ZOldGCThreads);
    workers.set_active_workers(requested);
    SuspendibleThreadSetJoiner joiner;
    ZRemapYoungRootsTask task(workers.active_workers());
    workers.run(&task);
    workers.set_active_workers(previous);
}

void ZGenerationOld::concurrent_remap_young_roots()
{
    ZStatTimerOld timer(ZPhaseConcurrentRemapRootsOld);
    remap_young_roots();
}

void ZGenerationOld::flip_relocate_start()
{
    ZGlobalsPointers::flip_old_relocate_start();
    ZVerify::OnColorFlip();
}

void ZGenerationOld::relocate_start()
{
    ASSERT(MutatorManager::Instance().WorldStopped());
    flip_relocate_start();
    set_phase(Phase::Relocate);
    StatHeap()->AtRelocateStart(
        Heap::GetHeap().page_allocator().Stats(this));
    _young_seqnum_at_reloc_start = ZGeneration::young()->Sequence();
    ZRelocate::StartRelocationTasks(ZGenerationId::old);
}

void ZGenerationOld::pause_relocate_start()
{
    VM_ZRelocateStartOld op;
    (void)op.pause();
}

void ZGenerationOld::concurrent_relocate()
{
    ZStatTimerOld timer(ZPhaseConcurrentRelocateOld);
    Relocate();
}

void ZGenerationOld::Relocate()
{
    relocate().relocate(&relocation_set());
    Heap::GetHeap().cross_vm().MergeResurrectExportObjects(Generation::Old);
    statHeap.AtRelocateEnd(
        Heap::GetHeap().page_allocator().Stats(this),
        should_record_stats());
}

}

namespace MapleRuntime {

}

namespace MapleRuntime {
void ZGeneration::SetYoungType(ZYoungType type)
{
    CHECK(_id == ZGenerationId::young);
    youngType.store(type, std::memory_order_release);
}

YoungTypeSetter::YoungTypeSetter(ZGeneration& cycle, ZYoungType type) : cycle(cycle)
{
    CHECK(type != ZYoungType::none);
    CHECK(cycle.YoungType() == ZYoungType::none);
    cycle.SetYoungType(type);
}

YoungTypeSetter::~YoungTypeSetter()
{
    CHECK(cycle.YoungType() != ZYoungType::none);
    cycle.SetYoungType(ZYoungType::none);
}
}

namespace MapleRuntime {
void ZGenerationYoung::flip_promote(ZPage* from_page, ZPage* to_page)
{
    // zGeneration.cpp:941-948: replace + statistics only. The from_page's
    // role handoff happens at the flip fork (zRelocate.cpp
    // ZFlipAgePagesTask::work) before this call, not here.
    Heap::page_table().replace(from_page, to_page);
    Heap::GetHeap().page_allocator().promote_used(from_page, to_page);
    increase_freed(from_page->size());
    increase_promoted(from_page->live_bytes());
}

void ZGenerationYoung::in_place_relocate_promote(ZPage* from_page, ZPage* to_page)
{
    // zGeneration.cpp:950-955: replace + statistics only.
    Heap::page_table().replace(from_page, to_page);
    Heap::GetHeap().page_allocator().promote_used(from_page, to_page);
}

void ZGenerationYoung::register_in_place_relocate_promoted(ZPage* page)
{
    _relocation_set.register_in_place_relocate_promoted(page);
}

void ZGenerationYoung::register_flip_promoted(const ZArray<ZPage*>& pages)
{
    _relocation_set.register_flip_promoted(pages);
}

void ZGenerationYoung::SelectTenuringThreshold(const TenuringInputs& inputs)
{
    // ZGC zGeneration.cpp:704-715: promote-all precedes an explicit override.
    if (inputs.promoteAll) {
        _tenuring_threshold = 0;
    } else if (ZTenuringThreshold != -1) {
        _tenuring_threshold = static_cast<uint32_t>(ZTenuringThreshold);
    } else {
        uint32_t smallPageLimit = 0;
        size_t youngCapacity = 0;
        auto& regions = Heap::GetHeap().page_allocator();
        if (ZHeuristics::use_dynamic_soft_max() && regions.largest_medium_page_size() == 0) {
            const bool explicitLimit = Runtime::CurrentRef() && CangjieRuntime::GetGCParam().maxTenuringThresholdSet;
            smallPageLimit = explicitLimit ? MaxTenuringThreshold : ZHeuristics::tenuring_limit(false);
            const size_t capacity = regions.current_max_capacity();
            const size_t reserved = regions.used_generation(ZGenerationId::old) +
                                    ZHeuristics::collection_headroom(capacity, 0);
            youngCapacity = capacity - std::min(capacity, reserved);
        }
        _tenuring_threshold = ComputeTenuringThreshold(inputs, smallPageLimit, youngCapacity);
    }
}

void ZGeneration::free_empty_pages(ZRelocationSetSelector* selector, int bulk)
{
    if (selector->should_free_empty_pages(bulk)) {
        const size_t freed = Heap::free_empty_pages(id(), selector->empty_pages());
        increase_freed(freed);
        selector->clear_empty_pages();
    }
}

void ZGeneration::flip_age_pages(const ZRelocationSetSelector* selector)
{
    ZWorkers* w = Workers();
    ZRelocate::flip_age_pages(*w, selector->not_selected_small());
    ZRelocate::flip_age_pages(*w, selector->not_selected_medium());
    ZRelocate::flip_age_pages(*w, selector->not_selected_large());
    // ZGC zGeneration.cpp:185-192: finish compiled stores that omitted barriers
    // before making every promoted reference field store-good.
    ZRendezvousHandshakeClosure rendezvous;
    Handshake::execute(&rendezvous);
    ZRelocate::barrier_promoted_pages(*w, _relocation_set.flip_promoted_pages(),
                                     _relocation_set.relocate_promoted_pages());
}

void ZGeneration::drop_raw_data_held_pages()
{
    const bool young = _id == ZGenerationId::young;
    std::vector<ZPage*> held;
    bool all = false;
    ZJNICritical::finish_selection(young ? ZGenerationId::young : ZGenerationId::old, held, all);
    if (!all && held.empty()) {
        return;
    }
    // This cycle's forwardings are not used before its relocate-start pause:
    // nothing has been relocated yet and pointers become remap-bad for them only
    // at that pause (flip_relocate_start). The table is filled before this final
    // scan, so removing a forwarding makes the page not selected for this cycle.
    // Old pages remain old. Young pages dropped here age in place and stay young
    // (ZRelocate::flip_age_dropped_pages). flip_age_pages already ran the
    // promotion barrier for the registered promotion pages. remove_pages
    // cancels their later relocation promotion and clears the allocation-exit
    // guard without undoing the reference-field processing.
    ZArray<ZPage*> dropped;
    _relocation_set.remove_pages(held, all, &_forwarding_table, &dropped);
    if (young && !dropped.is_empty()) {
        ZRelocate::flip_age_dropped_pages(*Workers(), &dropped);
    }
    ZJNICritical::note_late_dropped(static_cast<size_t>(dropped.length()));
}

void ZGeneration::select_relocation_set(bool promote_all)
{
    ZRelocationSetSelector selector(FragmentationLimit());
    const ZGenerationId id = _id == ZGenerationId::young ? ZGenerationId::young : ZGenerationId::old;
    {
        ZGenerationPagesIterator pt_iter(&Heap::page_table(), id, &Heap::GetHeap().page_allocator());
        for (ZPage* page; pt_iter.next(&page);) {
            if (!page->is_relocatable()) {
                continue;
            }
            if (page->is_marked()) {
                selector.register_live_page(page);
            } else {
                selector.register_empty_page(page);
                pt_iter.yield([&]() { free_empty_pages(&selector, 64); });
            }
        }
        free_empty_pages(&selector, 0);
    }
    selector.select();
    // Raw-data holders: publish the selected pages, then send the ones that hold
    // an acquired array down the not-selected path (ZJNICritical). Everything else
    // stays selected, so a holder that blocks in a foreign call costs only its
    // own pages, and nothing waits for it.
    (void)ZJNICritical::open_selection(id, &selector);
    // Compute garbage from this mark's live bytes before selecting an age.
    const ZRelocationSetSelectorStats st = selector.stats();
    statHeap.AtSelectRelocationSet(st);
    if (_id == ZGenerationId::young) {
        TenuringInputs inputs;
        inputs.promoteAll = promote_all;
        inputs.youngGarbage = statHeap.GarbageAtMarkEnd();
        inputs.youngAllocated = statHeap.AllocatedAtMarkEnd();
        inputs.softMaxCapacity = Heap::GetHeap().soft_max_capacity();
        for (PageAge age : kPageAgeRangeAll) {
            inputs.liveByAge[untype(age)] =
                st.small(age).live() + st.medium(age).live() + st.large(age).live();
        }
        ZGeneration::young()->SelectTenuringThreshold(inputs);
    }
    _relocation_set.install(&selector);
    if (_id == ZGenerationId::young) {
        flip_age_pages(&selector);
    }
    ZRelocationSetIterator rs_iter(&_relocation_set);
    for (ZForwarding* forwarding; rs_iter.next(&forwarding);) {
        _forwarding_table.insert(forwarding);
    }
    // ZGC zGeneration.cpp:268-269: publish after installing the set/table.
    statRelocation.AtSelectRelocationSet(st);
}
}

namespace MapleRuntime {

}

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zMark.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "Base/GcLog.h"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zDirector.hpp"
#include "Common/Runtime.h"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/RefField.inline.h"
#include "schedule.h"
#if defined(CANGJIE_TSAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif

namespace MapleRuntime {


} // namespace MapleRuntime

namespace MapleRuntime {
// zGeneration.inline.hpp:131-140: the owning generation qualifies forwarding.
// ZGC zGeneration.inline.hpp:142-151: remapping never starts relocation.
zaddress ZGeneration::remap_object(zaddress_unsafe addr)
{
    ZForwarding* const entry = forwarding(addr);
    return entry == nullptr ? safe(addr) : _relocate->forward_object(entry, addr);
}

zaddress ZGeneration::relocate_or_remap_object(zaddress_unsafe addr)
{
    // Cangjie fields can also contain immortal metadata outside the managed heap.
    if (!Heap::IsHeapAddress(untype(addr))) {
        return safe(addr);
    }
    ZForwarding* const entry = forwarding(addr);
    return entry == nullptr ? safe(addr) : _relocate->relocate_object(entry, addr);
}
}

namespace MapleRuntime {
void ZGenerationYoung::Relocate()
{
    relocate().relocate(&relocation_set());
    Heap::GetHeap().cross_vm().MergeResurrectExportObjects(Generation::Young);
    statHeap.AtRelocateEnd(
        Heap::GetHeap().page_allocator().Stats(this),
        should_record_stats());
}
}

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#include "Heap/z/zVerify.hpp"
#include "Heap/z/zMark.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <unistd.h>

#include "Concurrency/Concurrency.h"
#include "Heap/z/zStoreBarrierBuffer.hpp"
#include "Heap/z/zDirector.hpp"
#include "Heap/z/zMarkPartialArray.hpp"
#include "Heap/z/zRelocationSetSelector.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zMark.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/MArray.inline.h"
#include "UnwindStack/StackFrameCursor.h"
#include "ObjectModel/RefField.inline.h"
#include "TypeInfoManager.h"
#include "Heap/z/zRelocate.hpp"


namespace MapleRuntime {
// ZGC zGeneration.cpp:287-293.
void ZGeneration::synchronize_relocation() { relocate().synchronize(); }
void ZGeneration::desynchronize_relocation() { relocate().desynchronize(); }
} // namespace MapleRuntime

namespace MapleRuntime {
static const ZStatSubPhase PPostTrace("PostTrace", ZGenerationId::old);

void ZGenerationOld::PostTrace()
{
    ZStatTimerOld zstatTimer(PPostTrace);
    // Value-only cycle roots still depend on the preceding relocation receipts.
    // Complete their owner handoff while that authority is queryable.
    // zGeneration.cpp:1261 mark_end does not reset forwarding.
    Heap::GetHeap().cross_vm().PrepareCycleRef();
}

}
