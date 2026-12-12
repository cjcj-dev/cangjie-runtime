// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
#include "OopStorage.h"
#include <algorithm>
#include <iterator>

namespace MapleRuntime {
OopStorage::OopStorage() : activeArray(std::make_shared<ActiveArray>()) {}

void OopStorage::register_num_dead_callback(NumDeadCallback callback)
{
    CHECK_DETAIL(numDeadCallback == nullptr, "dead-entry callback already registered");
    numDeadCallback = callback;
}

bool OopStorage::should_report_num_dead() const
{
    return numDeadCallback != nullptr;
}

void OopStorage::report_num_dead(size_t numDead) const
{
    if (should_report_num_dead()) {
        numDeadCallback(numDead);
    }
}

OopStorage::~OopStorage()
{
    CHECK_DETAIL(concurrentIterationCount == 0, "storage destroyed during concurrent iteration");
    for (Block* block : activeArray->blocks) { delete block; }
}

static inline unsigned CountTrailingZeros(uintptr_t value)
{
    if constexpr (sizeof(uintptr_t) > sizeof(unsigned long)) {
        return static_cast<unsigned>(__builtin_ctzll(static_cast<unsigned long long>(value)));
    } else {
        return static_cast<unsigned>(__builtin_ctzl(static_cast<unsigned long>(value)));
    }
}

NativeSlot* OopStorage::Block::Allocate()
{
    const uintptr_t mask = allocatedBitmask.load(std::memory_order_relaxed);
    const unsigned index = CountTrailingZeros(~mask);
    allocatedBitmask.fetch_or(uintptr_t(1) << index, std::memory_order_relaxed);
    return &data[index];
}

size_t OopStorage::Block::Iterate(const NativeSlotVisitor& visitor)
{
    // oopStorage.inline.hpp:337: take the bitmap once for this block.
    uintptr_t remaining = allocatedBitmask.load(std::memory_order_relaxed);
    size_t visited = 0;
    while (remaining != 0) {
        const unsigned index = CountTrailingZeros(remaining);
        remaining &= remaining - 1;
        visitor(data[index]);
        ++visited;
    }
    return visited;
}

void OopStorage::EnsureWritableArray()
{
    if (!activeArray.unique()) { activeArray = std::make_shared<ActiveArray>(*activeArray); }
}

NativeSlot* OopStorage::Allocate()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (allocationHead == nullptr) {
        std::unique_ptr<Block> block(new Block());
        EnsureWritableArray();
        auto& blocks = activeArray->blocks;
        // Grow before indexing the block so neither insertion can leave a dangling pointer.
        if (blocks.size() == blocks.capacity()) {
            blocks.reserve(std::max(size_t{1}, blocks.size() * 2));
        }
        block->activeIndex = blocks.size();
        blocksBySlotAddress.emplace(reinterpret_cast<uintptr_t>(block->data.data()), block.get());
        blocks.push_back(block.get());
        AddAllocationBlock(*block.release());
    }
    Block& block = *allocationHead;
    NativeSlot* slot = block.Allocate();
    if (block.IsFull()) { RemoveAllocationBlock(block); }
    ++allocationCount;
    return slot;
}

void OopStorage::Release(NativeSlot* slot)
{
    // oopStorage.cpp:774-776: release does not write the slot. The caller has
    // already published null through the store barrier. zCollectedHeap.cpp:334-336
    // contains_null is is_null_any, which accepts a coloured null and rejects a live oop.
    CHECK_DETAIL(slot != nullptr, "Releasing null");
    CHECK_DETAIL(is_null_any(slot->GetFieldValue()), "Releasing uncleared entry");
    std::lock_guard<std::mutex> lock(mutex);
    const uintptr_t address = reinterpret_cast<uintptr_t>(slot);
    // Retiring a batch of weak handles usually releases adjacent slots.
    // A formerly full block moves to the allocation head on its first release.
    auto contains = [address](Block* block) {
        const uintptr_t start = reinterpret_cast<uintptr_t>(block->data.data());
        return address - start < sizeof(block->data);
    };
    Block* block = allocationHead;
    if (block == nullptr || !contains(block)) {
        auto found = blocksBySlotAddress.upper_bound(address);
        CHECK_DETAIL(found != blocksBySlotAddress.begin(), "native slot belongs to another storage");
        block = std::prev(found)->second;
        CHECK_DETAIL(contains(block), "native slot belongs to another storage");
    }
    const uintptr_t start = reinterpret_cast<uintptr_t>(block->data.data());
    const uintptr_t bit = uintptr_t(1) << ((address - start) / sizeof(Slot));
    const uintptr_t previous = block->allocatedBitmask.fetch_and(~bit, std::memory_order_relaxed);
    CHECK_DETAIL((previous & bit) != 0, "release of inactive native slot");
    --allocationCount;
    if (previous == ~uintptr_t(0)) { AddAllocationBlock(*block); }
    if (previous == bit && concurrentIterationCount == 0) {
        EnsureWritableArray();
        DeleteEmptyBlock(block);
    }
}

void OopStorage::DeleteEmptyBlock(Block* block)
{
    RemoveAllocationBlock(*block);
    blocksBySlotAddress.erase(reinterpret_cast<uintptr_t>(block->data.data()));
    Block* last = activeArray->blocks.back();
    activeArray->blocks[block->activeIndex] = last;
    last->activeIndex = block->activeIndex;
    activeArray->blocks.pop_back();
    delete block;
}

void OopStorage::DeleteEmptyBlocks()
{
    // oopStorage.cpp:981: every concurrent iterator pins the blocks, including
    // empty blocks in an older active array. Cangjie has no ServiceThread;
    // release and the last iteration completion perform deferred cleanup.
    if (concurrentIterationCount != 0) { return; }
    EnsureWritableArray();
    size_t index = 0;
    while (index < activeArray->blocks.size()) {
        Block* block = activeArray->blocks[index];
        if (block->allocatedBitmask.load(std::memory_order_relaxed) != 0) { ++index; continue; }
        DeleteEmptyBlock(block);
    }
}

size_t OopStorage::AllocationCount() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return allocationCount;
}

size_t OopStorage::OopsDo(const NativeSlotVisitor& visitor)
{
    ParState<true> state(*this);
    return state.OopsDo(visitor);
}

OopStorage::BasicParState::BasicParState(OopStorage& storage, unsigned estimatedThreadCount, bool concurrent)
    : storage(storage), blockCount(0), estimatedThreadCount(estimatedThreadCount), concurrent(concurrent)
{
    CHECK_DETAIL(estimatedThreadCount > 0, "iteration requires a positive worker estimate");
    std::lock_guard<std::mutex> lock(storage.mutex);
    activeArray = storage.activeArray;
    if (concurrent) { ++storage.concurrentIterationCount; }
    blockCount = activeArray->blocks.size();
}

OopStorage::BasicParState::~BasicParState()
{
    std::lock_guard<std::mutex> lock(storage.mutex);
    activeArray.reset();
    if (concurrent) { --storage.concurrentIterationCount; }
    storage.DeleteEmptyBlocks();
}

bool OopStorage::BasicParState::ClaimNextSegment(IterationData& data)
{
    data.processed += data.segmentEnd - data.segmentStart;
    size_t start = nextBlock.load(std::memory_order_acquire);
    if (start >= blockCount) { return false; }
    // oopStorage.cpp:1088-1127: bound the claim before fetch-add and clamp
    // overshoot afterwards, so another worker can claim remaining segments.
    const size_t remaining = blockCount - start;
    const size_t step = std::min(size_t(10), 1 + remaining / estimatedThreadCount);
    start = nextBlock.fetch_add(step, std::memory_order_acq_rel);
    if (start >= blockCount) { return false; }
    data.segmentStart = start;
    data.segmentEnd = std::min(start + step, blockCount);
    return true;
}

size_t OopStorage::BasicParState::Iterate(const NativeSlotVisitor& visitor)
{
    IterationData data;
    size_t visited = 0;
    while (ClaimNextSegment(data)) {
        for (size_t index = data.segmentStart; index < data.segmentEnd; ++index) {
            visited += activeArray->blocks[index]->Iterate(visitor);
        }
    }
    return visited;
}

void OopStorage::AddAllocationBlock(Block& block)
{
    block.allocationPrev = nullptr;
    block.allocationNext = allocationHead;
    if (allocationHead != nullptr) { allocationHead->allocationPrev = &block; }
    allocationHead = &block;
}

void OopStorage::RemoveAllocationBlock(Block& block)
{
    if (block.allocationPrev != nullptr) { block.allocationPrev->allocationNext = block.allocationNext; }
    else { allocationHead = block.allocationNext; }
    if (block.allocationNext != nullptr) { block.allocationNext->allocationPrev = block.allocationPrev; }
    block.allocationPrev = block.allocationNext = nullptr;
}

} // namespace MapleRuntime
