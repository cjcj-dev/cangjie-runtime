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
    std::lock_guard<std::mutex> locker(basePointerLock);
    lastProcessedColor = color;
    lastInstalledColor = color;
    detached = false;
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    CJCJ_ZStoreBarrierBufferLiveInstallColor(reinterpret_cast<const uint8_t*>(this), color);
#endif
}

void StoreBarrierBuffer::OnDetach()
{
    std::lock_guard<std::mutex> locker(basePointerLock);
    CHECK(IsEmpty());
    detached = true;
}

void StoreBarrierBuffer::clear()
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    CJCJ_ZStoreBarrierBufferLiveClear(reinterpret_cast<const uint8_t*>(this));
#else
    current = BufferSizeBytes;
#endif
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
    // OpenJDK zStoreBarrierBuffer.inline.hpp:46-57 and zStackWatermark.cpp:203-206.
    // A parked owner can be claimed by a handshaker. Re-entry publishes
    // its watermark before compiled code can append. A leaf has no frame anchor.
    if (mutator->InSaferegion()) { return nullptr; }
    DCHECK(mutator->GetStackWatermark().processing_started());
    return mutator->GetGCData().storeBarrierBuffer;
}

void StoreBarrierBuffer::install_base_pointers_inner()
{
    ASSERT(ZPointer::remap_bits(lastInstalledColor) == ZPointer::remap_bits(lastProcessedColor));
    ASSERT((ZPointer::remap_bits(lastProcessedColor) & ZPointerRemappedYoungMask) == 0 ||
           (ZPointer::remap_bits(lastProcessedColor) & ZPointerRemappedOldMask) == 0);

    for (size_t i = Current(); i < kStoreBarrierBufferLength; ++i) {
        const StoreBarrierEntry& entry = buffer[i];
        const zaddress_unsafe pUnsafe = to_zaddress_unsafe(entry.p);
        const zpointer ptr = ZAddress::color(pUnsafe, lastProcessedColor);
        ZGeneration* generation = ZBarrier::remap_generation(ptr);
        ZForwarding* forwarding = generation->forwarding(pUnsafe);
        if (forwarding != nullptr) {
            basePointers[i] = forwarding->page()->find_base(entry.p);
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
    if (detached) {
        return;
    }
    // OpenJDK zStoreBarrierBuffer.cpp:109-119. Claim this remap exactly once.
    if (ZPointer::remap_bits(lastInstalledColor) != ZPointerRemapped) {
        install_base_pointers_inner();
    }
    lastInstalledColor = ::g_cjStoreGoodMask;
}

static volatile zpointer* RemapBufferedField(volatile zpointer* p, zaddress_unsafe pBase, uintptr_t color)
{
    ASSERT(!is_null(pBase));
    const uintptr_t offset = untype(to_zaddress_unsafe(p)) - untype(pBase);
    ZUncoloredRoot::process_no_keepalive(&pBase, color);
    const zaddress remapped = safe(pBase);
    ASSERT(offset < to_object(remapped)->GetSize());
    return reinterpret_cast<volatile zpointer*>(untype(remapped + offset));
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
    volatile zpointer* const p = buffer[i].p;
    if (Heap::page(p)->IsYoungRegion()) {
        return;
    }
    const uintptr_t lastMarkYoung = lastProcessedColor & (ZPointerMarkedYoung0 | ZPointerMarkedYoung1);
    if (lastMarkYoung != ZPointerMarkedYoung) {
        // ZGC zStoreBarrierBuffer.cpp:173-182: the young-mark flip already
        // published the previous remembered set. A buffered old slot is too
        // late for that bitmap, so scan it now and remember it for the next.
        ZGeneration::young()->scan_remembered_field(p);
    } else {
        ZGeneration::young()->remember(p);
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
    volatile zpointer* const p = entry.p;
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
    lastProcessedColor = ::g_cjStoreGoodMask;
}

void StoreBarrierBuffer::check_live_slot(size_t i) const
{
    CHECK_DETAIL(Heap::page(buffer[i].p) != nullptr,
        "store barrier slot %p has no page: buffer=%p owner=%p detached=%d lastProcessedColor=%#zx "
        "lastInstalledColor=%#zx currentColor=%#zx basePointer=%#zx",
        buffer[i].p, this, owner, owner != nullptr && owner->IsGCDetached(), lastProcessedColor,
        lastInstalledColor, ZPointerStoreGoodMask, untype(basePointers[i]));
}

void StoreBarrierBuffer::Flush()
{
    // OpenJDK zStoreBarrierBuffer.cpp:270-284. The handshake prepares
    // the watermark before consuming current-phase entries.
    const size_t start = Current();
    if (start >= kStoreBarrierBufferLength) {
        clear();
        return;
    }
    const bool youngMark = ZGeneration::young()->is_phase_mark();
    const bool oldMark = ZGeneration::old()->is_phase_mark();
    const bool anyMark = youngMark || oldMark;

    ZPage* slotPages[kStoreBarrierBufferLength];
    for (size_t i = start; i < kStoreBarrierBufferLength; ++i) {
        if (ENABLE_DEBUG_CHECKS) { check_live_slot(i); }
        ZPage* const slotPage = Heap::page(buffer[i].p);
        slotPages[i] = slotPage;
        if (!slotPage->IsYoungRegion()) {
            slotPage->prefetch_remset_current(buffer[i].p);
        }
        if (anyMark && !is_null_any(buffer[i].prev)) {
            const zpointer prev = buffer[i].prev;
            if (LIKELY(ZPointer::is_load_good_or_null(prev))) {
                const zaddress addr = ZPointer::uncolor(prev);
                if (!is_null(addr) && Heap::IsHeapAddress(to_object(addr))) {
                    ZPage* const targetPage = Heap::page(addr);
                    if ((targetPage->IsYoungRegion() && youngMark) ||
                        (!targetPage->IsYoungRegion() && oldMark)) {
                        targetPage->prefetch_livemap(addr);
                    }
                }
            }
        }
    }

    for (size_t i = start; i < kStoreBarrierBufferLength; ++i) {
        const StoreBarrierEntry& entry = buffer[i];
        if (anyMark && !is_null_any(entry.prev)) {
            const zaddress addr = ZBarrier::make_load_good(entry.prev);
            if (!is_null(addr)) {
                ZBarrier::Mark<false, false, true, false>(addr);
            }
        }
        ZPage* const slotPage = slotPages[i];
        if (!slotPage->IsYoungRegion()) {
            slotPage->remember(entry.p);
        }
    }
    clear();
}

bool StoreBarrierBuffer::is_in(volatile zpointer* p)
{
    if (!kBufferStoreBarriers) { return false; }
    bool found = false;
    // Cangjie's attached mutators are the Java-thread population in ZGC.
    MutatorManager::Instance().VisitAllMutators([&](Mutator& mutator) {
        const StoreBarrierBuffer* buffer = mutator.GetGCData().storeBarrierBuffer;
        const uintptr_t lastRemap = ZPointer::remap_bits(buffer->lastProcessedColor);
        const bool needsRemap = lastRemap != ZPointerRemapped;
        for (size_t i = buffer->Current(); i < kStoreBarrierBufferLength; ++i) {
            volatile zpointer* entryP = buffer->buffer[i].p;
            if (needsRemap && !is_null(buffer->basePointers[i])) {
                entryP = RemapBufferedField(entryP, buffer->basePointers[i], buffer->lastProcessedColor);
            }
            if (entryP == p) { found = true; return; }
        }
    });
    return found;
}

} // namespace MapleRuntime

#include "Heap/z/zStoreBarrierBuffer.inline.hpp"

namespace MapleRuntime {
bool StoreBarrierBuffer::IsEmpty() const
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return CJCJ_ZStoreBarrierBufferLiveCurrent(reinterpret_cast<const uint8_t*>(this)) >= BufferSizeBytes;
#else
    return current == BufferSizeBytes;
#endif
}
}
