#include "Heap/z/zGeneration.inline.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#include "Heap/z/zStoreBarrierBuffer.hpp"

#include "Heap/z/zUncoloredRoot.inline.hpp"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zBarrier.inline.hpp"
#include "Heap/z/zCollectedHeap.hpp"
#include "Heap/z/zForwarding.hpp"
#include "Heap/z/zGeneration.inline.hpp"
#include "Heap/z/zGenerationId.hpp"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zRememberedSet.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/MutatorManager.h"
#include "Mutator/ThreadLocal.h"
#include "ObjectModel/RefField.h"

namespace MapleRuntime {
StoreBarrierBuffer::StoreBarrierBuffer()
    : lastProcessedColor(::g_cjStoreGoodMask),
      lastInstalledColor(::g_cjStoreGoodMask),
      current(kBufferStoreBarriers ? BufferSizeBytes : 0) {}

void StoreBarrierBuffer::Initialize(uintptr_t color)
{
    lastProcessedColor = color;
    lastInstalledColor = color;
}

void StoreBarrierBuffer::clear()
{
    current = BufferSizeBytes;
}

StoreBarrierBuffer* StoreBarrierBuffer::buffer_for_store(bool heal)
{
    if (heal) {
        return nullptr;
    }
    // A scheduler identity can still exist after unbind. Only the mutator
    // actually bound to this carrier can append under its watermark.
    Mutator* const mutator = ThreadLocal::GetMutator();
    if (!kBufferStoreBarriers || IsGcThread() || mutator == nullptr || mutator->IsGCDetached()) {
        return nullptr;
    }
    // A leaf barrier has no published managed frame anchor. Use the direct
    // barrier until the watermark has finished processing the old entries.
    auto* buffer = mutator->GetGCData().storeBarrierBuffer;
    if (buffer == nullptr || __atomic_load_n(&buffer->lastProcessedColor, __ATOMIC_ACQUIRE) != ZPointerStoreGoodMask) {
        return nullptr;
    }
    return buffer;
}

void StoreBarrierBuffer::install_base_pointers_inner()
{
    ASSERT(ZPointer::remap_bits(lastInstalledColor) == ZPointer::remap_bits(lastProcessedColor));
    ASSERT((ZPointer::remap_bits(lastProcessedColor) & ZPointerRemappedYoungMask) == 0 ||
           (ZPointer::remap_bits(lastProcessedColor) & ZPointerRemappedOldMask) == 0);

    for (size_t i = Current(); i < kStoreBarrierBufferLength; ++i) {
        const StoreBarrierEntry& entry = buffer[i];
        const zaddress_unsafe pUnsafe = to_zaddress_unsafe(reinterpret_cast<MAddress>(entry.p));
        const zpointer ptr = ZAddress::color(pUnsafe, lastProcessedColor);
        ZGeneration* generation = ZBarrier::remap_generation(ptr);
        ZForwarding* forwarding = generation->forwarding(untype(pUnsafe));
        if (forwarding != nullptr) {
            basePointers[i] = to_zaddress_unsafe(forwarding->page()->find_base(reinterpret_cast<MAddress>(entry.p)));
        } else {
            basePointers[i] = zaddress_unsafe::null;
        }
    }
}

void StoreBarrierBuffer::install_base_pointers()
{
    if (!kBufferStoreBarriers) {
        return;
    }
    std::lock_guard<std::mutex> locker(basePointerLock);
    if (ZPointer::remap_bits(lastInstalledColor) != ZPointerRemapped && !IsEmpty()) {
        install_base_pointers_inner();
    }
    lastInstalledColor = ::g_cjStoreGoodMask;
}

static volatile zpointer* RemapBufferedField(volatile zpointer* p, zaddress_unsafe pBase, uintptr_t color)
{
    ASSERT(!is_null(pBase));
    const uintptr_t offset = reinterpret_cast<uintptr_t>(p) - untype(pBase);
    ZUncoloredRoot::process_no_keepalive(&pBase, color);
    const zaddress remapped = safe(pBase);
    ASSERT(offset < to_object(remapped)->GetSize());
    return reinterpret_cast<volatile zpointer*>(untype(remapped) + offset);
}

void StoreBarrierBuffer::on_new_phase_relocate(size_t i)
{
    if (ZPointer::remap_bits(lastProcessedColor) == ZPointerRemapped) {
        return;
    }
    const zaddress_unsafe pBase = basePointers[i];
    if (is_null(pBase)) {
        return;
    }
    buffer[i].p = RemapBufferedField(buffer[i].p, pBase, lastProcessedColor);
}

void StoreBarrierBuffer::on_new_phase_remember(size_t i)
{
    const MAddress p = reinterpret_cast<MAddress>(buffer[i].p);
    if (Heap::page(p)->IsYoungRegion()) {
        return;
    }
    const uintptr_t lastMarkYoung = lastProcessedColor & (ZPointerMarkedYoung0 | ZPointerMarkedYoung1);
    if (lastMarkYoung != ZPointerMarkedYoung) {
        // ZGC zStoreBarrierBuffer.cpp:173-182: the young-mark flip already
        // published the previous remembered set. A buffered old slot is too
        // late for that bitmap, so scan it now and remember it for the next.
        ZGeneration::young()->scan_remembered_field(reinterpret_cast<volatile zpointer*>(p));
    } else {
        ZGeneration::young()->remember(reinterpret_cast<volatile zpointer*>(p));
    }
}

bool StoreBarrierBuffer::is_old_mark() const
{
    return ZGeneration::old()->is_phase_mark();
}

bool StoreBarrierBuffer::stored_during_old_mark() const
{
    const uintptr_t lastMarkOld = lastProcessedColor & (ZPointerMarkedOld0 | ZPointerMarkedOld1);
    return lastMarkOld == ZPointerMarkedOld;
}

void StoreBarrierBuffer::on_new_phase_mark(size_t i)
{
    const StoreBarrierEntry& entry = buffer[i];
    if (is_null_any(entry.prev)) {
        return;
    }
    const MAddress p = reinterpret_cast<MAddress>(entry.p);
    if (is_old_mark() && stored_during_old_mark() && Heap::is_old(p)) {
        const zaddress addr = ZBarrier::make_load_good(entry.prev);
        ZUncoloredRoot::mark_object(addr);
    }
}

void StoreBarrierBuffer::on_new_phase()
{
    if (!kBufferStoreBarriers) {
        return;
    }
    install_base_pointers();
    for (size_t i = Current(); i < kStoreBarrierBufferLength; ++i) {
        on_new_phase_relocate(i);
        check_live_slot(i);
        on_new_phase_remember(i);
        on_new_phase_mark(i);
    }
    clear();
    __atomic_store_n(&lastProcessedColor, ::g_cjStoreGoodMask, __ATOMIC_RELEASE);
}

void StoreBarrierBuffer::check_live_slot(size_t i) const
{
    CHECK_DETAIL(Heap::page(reinterpret_cast<MAddress>(buffer[i].p)) != nullptr,
        "store barrier slot %p has no page: buffer=%p owner=%p detached=%d lastProcessedColor=%#zx "
        "lastInstalledColor=%#zx currentColor=%#zx basePointer=%#zx",
        buffer[i].p, this, owner, owner != nullptr && owner->IsGCDetached(), lastProcessedColor,
        lastInstalledColor, ZPointerStoreGoodMask, untype(basePointers[i]));
}

void StoreBarrierBuffer::Flush()
{
    // handshake.cpp:323-328: process the previous epoch before consuming
    // entries on behalf of an owner. Phase processing itself drains them.
    if (lastProcessedColor != ZPointerStoreGoodMask) {
        on_new_phase();
        return;
    }
    for (size_t i = Current(); i < kStoreBarrierBufferLength; ++i) {
        const StoreBarrierEntry& entry = buffer[i];
        check_live_slot(i);
        const zaddress addr = ZBarrier::make_load_good(entry.prev);
        ZBarrier::mark_and_remember(reinterpret_cast<volatile zpointer*>(entry.p), addr);
    }
    clear();
}

bool StoreBarrierBuffer::is_in(MAddress p)
{
    if (!kBufferStoreBarriers) { return false; }
    bool found = false;
    // Cangjie's attached mutators are the Java-thread population in ZGC.
    MutatorManager::Instance().VisitAllMutators([&](Mutator& mutator) {
        const StoreBarrierBuffer* buffer = mutator.GetGCData().storeBarrierBuffer;
        const uintptr_t lastRemap = ZPointer::remap_bits(buffer->lastProcessedColor);
        const bool needsRemap = lastRemap != ZPointerRemapped;
        for (size_t i = buffer->Current(); i < kStoreBarrierBufferLength; ++i) {
            MAddress entryP = reinterpret_cast<MAddress>(buffer->buffer[i].p);
            if (needsRemap && !is_null(buffer->basePointers[i])) {
                entryP = reinterpret_cast<MAddress>(RemapBufferedField(
                    buffer->buffer[i].p, buffer->basePointers[i], buffer->lastProcessedColor));
            }
            if (entryP == p) { found = true; return; }
        }
    });
    return found;
}

} // namespace MapleRuntime

#include "Heap/z/zStoreBarrierBuffer.inline.hpp"

namespace MapleRuntime {
bool StoreBarrierBuffer::IsEmpty() const { return current == BufferSizeBytes; }
}
