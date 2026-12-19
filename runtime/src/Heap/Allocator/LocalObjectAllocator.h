// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_LOCAL_OBJECT_ALLOCATOR_H
#define MRT_LOCAL_OBJECT_ALLOCATOR_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

#include "Common/BaseObject.h"
#include "Common/TypeDef.h"
#include "ObjectModel/RefField.h"

namespace MapleRuntime {
struct FrameAddress;
class Mutator;

// Metadata exposed to inspection/debugging clients while a local region is
// stopped-the-world.  The dump layer must not depend on a concrete allocator
// region type, so only stable ownership and layout information is exported.
struct LocalObjectInfo {
    Mutator* ownerMutator = nullptr;
    FrameAddress* ownerFrame = nullptr;
    MAddress regionBase = 0;
    size_t regionSize = 0;
    bool isLargeRegion = false;
    // Used only by VisitLocalRoots.  VisitLocalObjects leaves this at
    // LOCAL_OBJECT.  Keeping the root source kind in the allocator metadata
    // prevents the dump layer from confusing stack roots with registry roots.
    enum class RootKind : uint8_t {
        LOCAL_OBJECT,
        FINALIZER,
    } rootKind = RootKind::LOCAL_OBJECT;
    // Finalizer state is meaningful only when rootKind == FINALIZER.
    // Values are PENDING=0, RUNNING=1, DONE=2.
    uint8_t finalizerState = 0;
};

using LocalObjectVisitor = std::function<void(Mutator&, BaseObject*, const LocalObjectInfo&)>;

// Allocates objects in mutator-local regions backed by native memory chunks.
// A local region is a lifetime boundary. A backend may allocate one or more
// non-contiguous backing blocks/arenas inside the same local region, and
// EndRegion must reclaim all allocations made since the matching StartRegion.
class LocalObjectAllocator {
public:
    static LocalObjectAllocator& Instance();
    static BaseObject* InitializeObject(MAddress address, const TypeInfo* klass);

    explicit LocalObjectAllocator(size_t memoryLimit);
    ~LocalObjectAllocator();
    LocalObjectAllocator(const LocalObjectAllocator&) = delete;
    LocalObjectAllocator& operator=(const LocalObjectAllocator&) = delete;

    // Starts a local allocation region for the mutator. The backend owns any
    // region metadata it stores in Mutator. Failure to create the region
    // metadata is fatal; this method never returns a failure status.
    void StartRegion(Mutator& mutator, FrameAddress* ownerFA);

    // Ends the current local allocation region and releases all local objects
    // allocated in that region.
    void EndRegion(Mutator& mutator, FrameAddress* ownerFA);

    // Ends all local allocation regions owned by a managed frame during exception unwind.
    void EndRegionsForFrame(Mutator& mutator, FrameAddress* ownerFA);
    // Called under the owning mutator's stack-grow watermark lock.
    void RebaseFrames(Mutator& mutator, intptr_t offset);
    bool Contains(const Mutator& mutator, MAddress address) const;

    // Allocates an object payload block in the current local region. Returns 0 on
    // allocation failure. Native backing chunks across all mutators share the
    // cjLocalRegionMaxSize capacity budget, including unused chunk tails.
    MAddress Allocate(Mutator& mutator, size_t size);

    // Returns the memory accounted to active local regions across all mutators.
    // Native-backed regions report the full capacity of chunks that are no
    // longer allocation frontiers and the used [base, top) prefix of each
    // mutator's current chunk. This is the value reported by the memory info
    // API (getAllocatedLocalObjectSize) and is not part of getAllocatedHeapSize.
    size_t GetAllocatedObjectBytes() const;

    // Registers an object whose finalizer should run before the current local
    // region is reclaimed.
    void AddFinalizer(Mutator& mutator, BaseObject* obj);

    // Finalizes and removes a registered object when the compiler determines
    // that its local live range has ended. Locate its owning active frame even
    // when an inner region is currently active.
    void RemoveFinalizer(Mutator& mutator, BaseObject* obj);

    // Registers one local-to-heap reference slot. The root visitor updates the
    // slot in place when its heap target moves.
    void AddLocalRoot(Mutator& mutator, BaseObject* obj, RootSlot* field);

    // Visits registered local-to-heap reference fields directly.
    void VisitLocalObjectRefFields(Mutator& mutator, const RootVisitor& visitor);

    // Releases all per-mutator resources (regions, caches, metadata) when the
    // mutator is destroyed or reset. Regions still alive at this point (e.g.
    // abnormal thread exit) are reclaimed without running finalizers, because
    // running user code during teardown can re-enter the runtime.
    void OnMutatorExit(Mutator& mutator);
    // Visits every object currently allocated in local regions.
    void VisitLocalObjects(const LocalObjectVisitor& visitor) const;

    // Visits objects registered as local roots/finalizers.  This is separate
    // from VisitLocalObjects because the registry is not an object inventory.
    void VisitLocalRoots(const LocalObjectVisitor& visitor) const;
    bool HasLocalObjects() const { return true; }

private:
    // Region storage is a doubly-linked chunk list per mutator; region lifetime
    // is an explicit frame snapshot (top chunk + bump pointer), so ending a
    // nested region only rolls back the suffix allocated after its snapshot.
    // The layouts stay private to LocalObjectAllocator.cpp.
    struct RegionChunk;
    struct RegionFrame;
    struct MutatorData;
    struct SharedState;

    MutatorData* GetData(const Mutator& mutator) const;
    MutatorData* CreateData(Mutator& mutator);
    RegionChunk* AllocateChunk(size_t alignedSize);
    void ReleaseChunk(RegionChunk* chunk);
    void ReleaseChunkList(RegionChunk* head);
    static void RetireChunkListLocked(MutatorData& data, RegionChunk* detachedHead);
    void ReleaseVisitorPin(Mutator& mutator, MutatorData* data);
    void AppendActiveChunk(Mutator& mutator, MutatorData& data, RegionChunk* chunk);
    RegionChunk* DetachActiveSuffixLocked(MutatorData& data, RegionChunk* snapshotChunk);
    void VisitObjectsInFrame(Mutator& mutator, const MutatorData& data, const RegionFrame& frame,
                             const RegionFrame* child, const LocalObjectVisitor& visitor) const;
    void VisitObjectsInChunk(Mutator& mutator, const RegionFrame& frame, const RegionChunk& chunk,
                             MAddress begin, MAddress end,
                             const LocalObjectVisitor& visitor) const;
    RegionFrame* FindFrameOfObject(MutatorData& data, BaseObject* obj) const;
    void VisitRootsInFrame(MutatorData& data, RegionFrame& frame, const LocalObjectVisitor& visitor) const;
    MAddress TryAllocate(RegionChunk* chunk, size_t alignedSize);
    void RunFinalizers(Mutator& mutator, RegionFrame& frame);
    void EndTopFrame(Mutator& mutator, MutatorData& data);

    // Cross-mutator bookkeeping (active per-mutator data list and the shared
    // cjLocalRegionMaxSize budget). Only touched on slow paths.
    std::unique_ptr<SharedState> shared;
};
} // namespace MapleRuntime

#endif // MRT_LOCAL_OBJECT_ALLOCATOR_H
