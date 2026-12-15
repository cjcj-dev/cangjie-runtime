// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#pragma once
#include <atomic>
#if defined(MRT_TESTABLE_INTERNALS)
#include <functional>
#endif
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "Heap/z/zCrossVM.hpp"
#include "Heap/z/zWorkers.hpp"
#include "Heap/z/zWeakRootsProcessor.hpp"
#include "Heap/z/zStat.hpp"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zGenerationId.hpp"
#include "Heap/z/zDriverPort.hpp"
#include "Heap/z/zForwardingTable.hpp"
#include "Heap/z/zRelocationSet.hpp"
#include "Heap/z/zRemembered.hpp"
namespace MapleRuntime {
class ZMark;
class ReferenceDiscoverer;
struct ThreadGCData;
class ZRelocate;
class ZRelocationSetSelector;
enum class zaddress : Uptr;
struct TenuringInputs;
// ZGC zGeneration.hpp:79-80: phase and sequence are generation-owned.
enum class ZGenerationPhase { Mark, MarkComplete, Relocate };
class ScopedStopTheWorld;
class ZGeneration;
class ZGenerationYoung;
class ZGenerationOld;

class ZGeneration {
protected:
    ~ZGeneration();
    static ZGenerationYoung* _young;
    static ZGenerationOld* _old;

public:
    explicit ZGeneration(ZGenerationId generation);
    ZGeneration(const ZGeneration&) = delete;
    ZGeneration& operator=(const ZGeneration&) = delete;
    // ZGC zGeneration.inline.hpp:50-80: hot generation accessors stay inline.
    ZGenerationId id() const { return _id; }
    ZGenerationIdOptional id_optional() const { return static_cast<ZGenerationIdOptional>(_id); }
    bool is_young() const { return _id == ZGenerationId::young; }
    bool is_old() const { return _id == ZGenerationId::old; }
    static ZGenerationYoung* young() { return _young; }
    static ZGenerationOld* old() { return _old; }
    static ZGeneration* generation(ZGenerationId id);
    uint32_t seqnum() const { return _seqnum; }
    ZGenerationPhase phase() const { return _phase; }
    ZMark& Mark() { return *mark; }
    const ZMark& Mark() const { return *mark; }
    ZMark* MarkPtr() { return mark.get(); }
    const ZMark* MarkPtr() const { return mark.get(); }
    using Phase = ZGenerationPhase;
    void set_phase(Phase new_phase);
    void log_phase_switch(Phase from, Phase to);
    virtual bool should_record_stats() = 0;
    size_t freed() const { return _freed.load(std::memory_order_relaxed); }
    void increase_freed(size_t size) { _freed.fetch_add(size, std::memory_order_relaxed); }
    size_t promoted() const { return _promoted.load(std::memory_order_relaxed); }
    void increase_promoted(size_t size) { _promoted.fetch_add(size, std::memory_order_relaxed); }
    size_t compacted() const { return _compacted.load(std::memory_order_relaxed); }
    void increase_compacted(size_t size) { _compacted.fetch_add(size, std::memory_order_relaxed); }
    void reset_statistics()
    {
        _freed.store(0, std::memory_order_relaxed);
        _promoted.store(0, std::memory_order_relaxed);
        _compacted.store(0, std::memory_order_relaxed);
    }
    void set_gc_timer(void* timer) { _gc_timer = timer; }
    void* gc_timer() const { return _gc_timer; }
    void at_collection_start(void* timer = nullptr);
    void at_collection_end();
    bool is_phase_relocate() const { return _phase == Phase::Relocate; }
    bool is_phase_mark() const { return _phase == Phase::Mark; }
    bool is_phase_mark_complete() const { return _phase == Phase::MarkComplete; }
    const char* phase_to_string() const;
    bool IsPhaseMark() const;
    void mark_flush(ThreadGCData& data);
    double FragmentationLimit() const;
    template<bool resurrect, bool gcThread, bool follow, bool finalizable>
    void MarkObject(zaddress address);
    template<bool resurrect, bool gcThread, bool follow, bool finalizable>
    void MarkObjectIfActive(zaddress address);
    // zGeneration.cpp:129 constructs _workers(id, &_stat_workers) by value with
    // the ZYoungGCThreads/ZOldGCThreads budget from zArguments. That budget is
    // computed after this object exists here, so the set is built when the
    // driver starts; StopWorkers is the matching end of that lifetime (see
    // ~WorkerThreads for why a destroy path exists at all).
    void InitializeWorkers();
    void StopWorkers();
    void set_active_workers(uint32_t nworkers);
    ZWorkers* Workers() const { return workers.get(); }
    bool should_worker_resize();
    ZWeakRootsProcessor* WeakRootsProcessor() const { return weakRootsProcessor.get(); }
    ZStatCycle& CycleStats() { return cycleStats; }
    ZStatWorkers* StatWorkers() { return &statWorkers; }
    // zGeneration.hpp: stat_heap() — per-generation heap account.
    ZStatHeap* StatHeap() { return &statHeap; }
    // zGeneration.hpp:137 stat_mark() — per-generation mark account.
    ZStatMark* StatMark() { return &statMark; }
    // zGeneration.hpp:138 stat_relocation() — per-generation relocation account.
    ZStatRelocation* StatRelocation() { return &statRelocation; }
    ZGenerationPhase GcPhase() const { return _phase; }
    uint64_t Sequence() const { return seqnum(); }
    friend class ZGenerationTest;
    ZYoungType YoungType() const { return youngType.load(std::memory_order_acquire); }
    void SetYoungType(ZYoungType type);
    bool IsMajorRoots() const
    {
        return YoungType() == ZYoungType::major_full_roots || YoungType() == ZYoungType::major_partial_roots;
    }
    ZForwardingTable& forwarding_table() { return _forwarding_table; }
    const ZForwardingTable& forwarding_table() const { return _forwarding_table; }
    ZRelocationSet& relocation_set() { return _relocation_set; }
    ZRelocate& relocate() { return *_relocate; }
    ZForwarding* forwarding(zaddress_unsafe addr) const { return _forwarding_table.get(addr); }
    zaddress relocate_or_remap_object(zaddress_unsafe addr);
    zaddress remap_object(zaddress_unsafe addr);
    void mark_free();
    void reset_relocation_set();
    void synchronize_relocation();
    void desynchronize_relocation();
    void free_empty_pages(ZRelocationSetSelector* selector, int bulk);
    void flip_age_pages(const ZRelocationSetSelector* selector);
    void select_relocation_set(bool promote_all);
    // Right before relocate start: final raw-data scan (ZJNICritical).
    void drop_raw_data_held_pages();
protected:
#if defined(MRT_GENERATION_SEQUENCE_FIXTURE)
    friend struct GenerationSequenceFixture;
#endif
    std::unique_ptr<ZMark> mark;
    const ZGenerationId _id;
    std::unique_ptr<ZWorkers> workers;
    std::unique_ptr<ZWeakRootsProcessor> weakRootsProcessor;
    ZStatHeap statHeap;
    // zGeneration.hpp:84 — mark statistics for this generation's mark domain.
    ZStatMark statMark;
    // zGeneration.hpp:85 — relocation statistics (selector snapshot + in-place).
    ZStatRelocation statRelocation;
    ZStatCycle cycleStats;
    // zGeneration.hpp:_stat_workers, constructed before _workers points at it.
    ZStatWorkers statWorkers;
    // ZGeneration::ZGeneration (zGeneration.cpp:137): _seqnum(1). ZLiveMap uses
    // seqnum 0 as "never marked" (zLiveMap.cpp:40, zLiveMap.inline.hpp:37-43),
    // so no generation may ever report sequence 0.
    uint32_t _seqnum = 1;
    std::atomic<ZYoungType> youngType { ZYoungType::none };
    ZGeneration::Phase _phase { ZGeneration::Phase::Relocate };
    std::atomic<size_t> _freed { 0 };
    std::atomic<size_t> _promoted { 0 };
    std::atomic<size_t> _compacted { 0 };
    ZForwardingTable _forwarding_table;
    ZRelocationSet _relocation_set;
    std::unique_ptr<ZRelocate> _relocate;
    void* _gc_timer { nullptr };
};

// zGeneration.cpp:489-497: type is scoped to one young collection.
class YoungTypeSetter {
public:
    YoungTypeSetter(ZGeneration& cycle, ZYoungType type);
    ~YoungTypeSetter();
    YoungTypeSetter(const YoungTypeSetter&) = delete;
    YoungTypeSetter& operator=(const YoungTypeSetter&) = delete;
private:
    ZGeneration& cycle;
};

class ZGenerationYoung : public ZGeneration {
public:
    ZGenerationYoung(ZPageTable* page_table, const ZForwardingTable* old_forwarding_table,
                     RegionManager* page_allocator);
    ZRemembered* remembered() { return &_remembered; }
    const ZRemembered* remembered() const { return &_remembered; }
    void register_with_remset(ZPage* page) { _remembered.register_found_old(page); }

    // zGeneration.hpp:199,244-246 — tenuring threshold is young-generation
    // state, selected after select_relocation_set (zGeneration.cpp:250).
    uint32_t tenuring_threshold() { return _tenuring_threshold; }
    void remember(volatile zpointer* p);
    bool is_remembered(volatile zpointer* p) const;
    void scan_remembered_field(volatile zpointer* p);
    friend class ZGenerationTest;
    void flip_promote(ZPage* from_page, ZPage* to_page);
    void in_place_relocate_promote(ZPage* from_page, ZPage* to_page);
    void register_in_place_relocate_promoted(ZPage* page);
    void register_flip_promoted(const ZArray<ZPage*>& pages);
    void SelectTenuringThreshold(const TenuringInputs& inputs);
    void Relocate();
    bool should_record_stats() override;
    void collect(ZYoungType type, void* timer = nullptr);
    void mark_start();
    void pause_mark_start();
    void produceYoungRoots();
    void mark_follow();
    void concurrent_mark();
    bool mark_end();
    bool pause_mark_end();
    void concurrent_mark_continue();
    void concurrent_mark_free();
    void concurrent_reset_relocation_set();
    void concurrent_select_relocation_set();
    void relocate_start();
    void pause_relocate_start();
    void concurrent_relocate();
private:
    void flip_relocate_start();
    // gc index 0 or 1 is used to distinguish previous gc and current gc.
    uint32_t _tenuring_threshold = 0;
    ZRemembered _remembered;
};

class ZGenerationOld final : public ZGeneration {
    friend class RelocationReceiptTest;
public:
    ZGenerationOld();
    ReferenceDiscoverer* reference_discoverer();
    // zGeneration.cpp:1248,1526: young-count snapshot at major start.
    uint32_t total_collections_at_start() const { return _total_collections_at_start; }
    void set_soft_reference_policy(bool clear);
    bool uses_clear_all_soft_reference_policy() const;
    void PostTrace();
    bool should_record_stats() override;
    void collect(void* timer = nullptr);
    void mark_start();
    void mark_roots();
    void mark_follow();
    void concurrent_mark();
    bool mark_end();
    bool pause_mark_end();
    void concurrent_mark_continue();
    void concurrent_mark_free();
    void concurrent_process_non_strong_references();
    void process_non_strong_references();
    void concurrent_reset_relocation_set();
    void pause_verify();
    void concurrent_select_relocation_set();
    void remap_young_roots();
    void concurrent_remap_young_roots();
    void flip_relocate_start();
    void relocate_start();
    void Relocate();
    bool active_remset_is_current() const;
    void pause_relocate_start();
    void concurrent_relocate();
    bool is_waiting_for_driver_lock() const
    {
        return _waiting_for_driver_lock.load(std::memory_order_acquire);
    }
    void begin_driver_lock_wait();
    void end_driver_lock_wait();
    static bool is_any_waiting_for_driver_lock()
    {
        ZGenerationOld* const old_gen = ZGeneration::old();
        return old_gen != nullptr && old_gen->is_waiting_for_driver_lock();
    }
    // Atomically check _waiting_for_driver_lock and enqueue an async minor
    // collection under _driver_handoff_mutex so no minor request can be
    // submitted after major publishes a driver-lock wait.
    static bool dispatch_minor_unless_major_waiting(const ZDriverRequest& request);
private:
    uint32_t _young_seqnum_at_reloc_start = 0;
    uint32_t _total_collections_at_start = 0;
    std::mutex _driver_handoff_mutex;
    std::atomic<bool> _waiting_for_driver_lock{ false };
    // zGeneration.hpp:274: discovered references belong to their generation.
    // Foreign ownership discovery is performed only by the old cycle.
};

inline ZGeneration* ZGeneration::generation(ZGenerationId id)
{
    return id == ZGenerationId::young ? static_cast<ZGeneration*>(_young) : static_cast<ZGeneration*>(_old);
}

#if defined(MRT_TESTABLE_INTERNALS)
struct ZWave1GenerationTestAccess {
    static void SetTestBeforeEpilogueLock(std::function<void()> callback);
};
#endif

}
