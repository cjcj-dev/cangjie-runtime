// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
#include "Heap/z/zStackWatermark.hpp"
#include "Heap/z/zAddress.hpp"
#include "Heap/z/zGeneration.hpp"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Heap/z/zThreadLocalData.hpp"
#include "Heap/z/zUncoloredRoot.inline.hpp"
#include "Mutator/Mutator.h"
#include "Mutator/ThreadSMR.h"
#include "Mutator/VMOperation.h"
#include "Loader/ElfUnloadQuiescence.h"
#include "StackMap/StackMap.h"
#include "UnwindStack/StackFrameCursor.h"

#include <unordered_set>

#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
// Pure-Cangjie rt_zgc_cycle. No entry returns void: a Cangjie Unit result takes a hidden sret pointer.
extern "C" uint64_t CJCJ_ZRootsWatermarkReset(void* marks, uint64_t storeBad);
extern "C" uint64_t CJCJ_ZRootsWatermarkColor(const void* marks, uint64_t newest, uint64_t sp);
extern "C" uint64_t CJCJ_ZRootsWatermarkSave(void* marks, uint64_t newest, uint64_t color, uint64_t watermark);
extern "C" uint64_t CJCJ_ZRootsWatermarkShift(void* marks, uint64_t newest, uint64_t offset);
#endif

namespace MapleRuntime {

// Payload of the private, synchronous StackWatermark::process callback.
struct WatermarkFrameContext {
    void* roots;
    HeapReferenceMap* heapMap;
};

// runtime/stackWatermark.cpp:44-153. The stream owns its register locations,
// and caller/callee identify the two processed frames guarding the frontier.
class StackWatermarkFramesIterator {
public:
    explicit StackWatermarkFramesIterator(StackWatermark& owner)
        : owner(owner), cursor(owner.owner.GetUnwindContext()) {}
    bool has_next() const { return !cursor.Done(); }
    uintptr_t caller() const { return callerSP; }
    uintptr_t callee() const { return calleeSP; }
    void process_one(void* context)
    {
        uintptr_t stackTarget = 0;
        while (has_next()) {
            const FrameInfo frame = *cursor.CurrentFrame();
            const bool barrier = process_frame(frame, context, &stackTarget);
            if (barrier) {
                set_watermark(frame.mFrame.GetSP());
                if (covers_stack_target(stackTarget)) { break; }
            }
        }
        if (!has_next()) { owner.close_stack(context); }
    }
    void process_all(void* context)
    {
        unsigned processed = 0;
        uintptr_t stackTarget = 0;
        while (has_next()) {
            const FrameInfo frame = *cursor.CurrentFrame();
            const bool barrier = process_frame(frame, context, &stackTarget);
            if (barrier) {
                set_watermark(frame.mFrame.GetSP());
                if (++processed >= 5 && covers_stack_target(stackTarget)) {
                    processed = 0;
                    owner.yield_processing();
                }
            }
        }
        if (!has_next()) { owner.close_stack(context); }
    }
    // continuationFreezeThaw.cpp:595-598 flushes every frame that the copy will
    // publish. yield_processing (stackWatermark.cpp:225) would let a concurrent
    // watermark write land between the healed slot and the bytes that are copied.
    void process_all_no_yield(void* context)
    {
        while (has_next()) {
            const FrameInfo frame = *cursor.CurrentFrame();
            const bool barrier = process_frame(frame, context, nullptr);
            if (barrier) {
                set_watermark(frame.mFrame.GetSP());
            }
        }
        if (!has_next()) { owner.close_stack(context); }
    }
    void rebase(intptr_t offset)
    {
        if (callerSP != 0) { callerSP += offset; }
        if (calleeSP != 0) { calleeSP += offset; }
        cursor.Rebase(offset);
    }
private:
    // HotSpot stackWatermark.cpp:96-110,205-220 protects exposed frames and
    // their callers. Cangjie value-type sret arguments can name a more distant
    // caller frame: close over those live stack pointers before exposing it.
    bool process_frame(const FrameInfo& frame, void* context, uintptr_t* stackTarget)
    {
        const FrameType type = frame.GetFrameType();
        if (type != FrameType::MANAGED) {
            // A return stub publishes its saved registers before root processing.
            const bool returning = type == FrameType::RETURN_SAFEPOINT;
            if (returning) { cursor.Advance(); }
            WatermarkFrameContext call { context, nullptr };
            owner.process(frame, cursor.RegMap(), &call);
            // Only these stubs' managed senders have full-register-save statepoints.
            const bool savesRegisters = type == FrameType::SAFEPOINT || type == FrameType::STACKGROW;
            if (stackTarget != nullptr && !savesRegisters) { scan_raw_stack_targets(frame, *stackTarget); }
            if (!returning) { cursor.Advance(); }
            return false;
        }

        ElfUnloadQuiescence::ReadScope metadataReader;
        const auto descriptor = StackMapBuilder::GetFrameDescriptor(frame);
        const bool precise = descriptor != nullptr && descriptor->HasPreciseStackPtrMap() &&
            CangjieRuntime::HasStackPointerMap();
        const bool visitTargets = stackTarget != nullptr && (!precise || descriptor->MayHoldStackOutPtr());
        FrameSlotRows slotRows;
        const auto entry = descriptor == nullptr ? StackMapEntry(false) :
            StackMapBuilder::GetFrameEntry(frame, descriptor, &slotRows);
#if MRT_HAS_RETURN_POLL_CALLER_SP
        const bool barrier = descriptor != nullptr && descriptor->HasReturnPoll();
#else
        const bool barrier = false;
#endif
        const auto base = reinterpret_cast<uintptr_t>(frame.mFrame.GetFA());
        auto heapMap = entry.IsValid() ? HeapReferenceMap(base, entry, slotRows) : HeapReferenceMap(base);
        WatermarkFrameContext call { context, &heapMap };
        owner.process(frame, cursor.RegMap(), &call);
        if (visitTargets) {
            if (!precise || !entry.IsValid()) { scan_raw_stack_targets(frame, *stackTarget); }
            if (entry.IsValid()) {
                scan_stack_pointers(frame, entry, heapMap, slotRows.stack, *stackTarget);
            }
        }
        // Next publishes this frame's prologue only after both root passes.
        cursor.Advance();
        return barrier;
    }

    void scan_stack_pointers(const FrameInfo& frame, const StackMapEntry& entry, const HeapReferenceMap& map,
                             const StackPtrSlotRow& stackSlots, uintptr_t& stackTarget)
    {
        StackPtrVisitor visit = [&](ObjectRef& slot) {
            const uintptr_t target = raw(slot.LoadPlain());
            if (owner.owner.IsStackAddr(target) && target > stackTarget) { stackTarget = target; }
        };
        if (!map.VisitStackPointers(entry, visit, cursor.RegMap(), stackSlots)) {
            LOG(RTLOG_FATAL, "wrong stack pointer register info at %p", frame.mFrame.GetIP());
        }
    }
    // Legacy maps can omit an addrspace(0) out-pointer to an ancestor's stack.
    // Scan saved registers and full words in [SP, FA), excluding the FP chain.
    // A managed frame on this stack whose bounds cannot be verified must close
    // the whole stack before exposing a callee that might write through it.
    static constexpr uintptr_t kMaxRawFrameScanBytes = uintptr_t(1) << 20;
    static constexpr uintptr_t kCloseWholeStack = ~uintptr_t(0);
    void scan_raw_stack_targets(const FrameInfo& frame, uintptr_t& stackTarget)
    {
#if defined(MRT_TESTABLE_INTERNALS)
        if (StackWatermark::rawStackScanDisabledForTest) { return; }
#endif
        constexpr uintptr_t kWord = sizeof(uintptr_t);
        const uintptr_t fa = reinterpret_cast<uintptr_t>(frame.mFrame.GetFA());
        const uintptr_t sp = frame.mFrame.GetSP();
        if (fa < kWord) { return; }
        const bool mustCover = frame.GetFrameType() == FrameType::MANAGED && owner.owner.IsStackAddr(fa);
        auto consider = [&](uintptr_t target) {
            if (target > fa && target > stackTarget && (target & (kWord - 1)) == 0 &&
                owner.owner.IsStackAddr(target)) {
                stackTarget = target;
            }
        };
        const RegSlotsMap& registers = cursor.RegMap();
        for (RegisterNum reg = 0; reg < REGISTERS_COUNT; ++reg) {
#if defined(__x86_64__)
            if (reg == Register::RBP || reg == Register::RSP) { continue; }
#elif defined(__aarch64__)
            if (reg == Register::X29) { continue; }
#endif
            if (!registers.HasReg(reg)) { continue; }
            const uintptr_t slot = reinterpret_cast<uintptr_t>(registers.addrMap[reg]);
            if (slot == 0 || (slot & (kWord - 1)) != 0 || !owner.owner.IsStackAddr(slot) ||
                !owner.owner.IsStackAddr(slot + kWord - 1)) {
                continue;
            }
            consider(*reinterpret_cast<const uintptr_t*>(slot));
        }
        if (sp == 0 || sp > fa || fa - sp > kMaxRawFrameScanBytes || !owner.owner.IsStackAddr(sp)) {
            if (mustCover) { stackTarget = kCloseWholeStack; }
            return;
        }
        // A frame outside this stack cannot own a slot that consider() accepts.
        if (!owner.owner.IsStackAddr(fa)) { return; }
        for (uintptr_t word = (sp + kWord - 1) & ~(kWord - 1); word + kWord <= fa; word += kWord) {
            consider(*reinterpret_cast<const uintptr_t*>(word));
        }
    }
    bool covers_stack_target(uintptr_t stackTarget) const
    {
        if (!has_next()) { return true; }
        // A segment ends only after every owner of a pending field had its turn.
        if (owner.has_pending_fields()) { return false; }
        return stackTarget == 0 || cursor.CurrentFrame()->mFrame.GetSP() > stackTarget;
    }
    void set_watermark(uintptr_t sp)
    {
        if (!has_next()) { return; }
        if (calleeSP == 0) { calleeSP = sp; }
        else if (callerSP == 0) { callerSP = sp; }
        else { calleeSP = callerSP; callerSP = sp; }
    }
    StackWatermark& owner;
    StackFrameCursor cursor;
    uintptr_t callerSP = 0;
    uintptr_t calleeSP = 0;
};

#if defined(MRT_TESTABLE_INTERNALS)
bool StackWatermark::rawStackScanDisabledForTest = false;

void StackWatermark::SetRawStackScanDisabledForTest(bool disabled)
{
    rawStackScanDisabledForTest = disabled;
}
#endif

uint32_t StackWatermark::epoch_id()
{
    return __atomic_load_n(ZPointerStoreGoodMaskLowOrderBitsAddr, __ATOMIC_ACQUIRE);
}

StackWatermark::StackWatermark(Mutator& thread) : owner(thread), state(PackState(epoch_id(), true)) {}
StackWatermark::~StackWatermark() = default;

void StackWatermark::Reset()
{
    iterator.reset();
    waterMark.store(0, std::memory_order_relaxed);
    state.store(PackState(epoch_id(), true), std::memory_order_relaxed);
}

void StackWatermark::OnStackGrow(intptr_t offset)
{
    if (offset == 0) { return; }
    if (iterator != nullptr) { iterator->rebase(offset); }
    const uintptr_t old = watermark();
    if (old != 0) { waterMark.store(old + offset, std::memory_order_release); }
}

void StackWatermark::BeginGrowFlush()
{
    lock.lock();
    if (!processing_started()) {
        start_processing_impl(nullptr);
    }
    if (!IsDone() && iterator != nullptr) {
        iterator->process_all_no_yield(nullptr);
        update_watermark();
    }
}

void StackWatermark::EndGrowFlush()
{
    lock.unlock();
}

void StackWatermark::ShiftForGrow(intptr_t offset)
{
    OnStackGrow(offset);
}

uintptr_t StackWatermark::last_processed_raw() const
{
    return iterator == nullptr ? 0 : iterator->caller();
}

void StackWatermark::update_watermark()
{
    if (iterator != nullptr && iterator->has_next()) {
        waterMark.store(iterator->callee(), std::memory_order_release);
        state.store(PackState(epoch_id(), false), std::memory_order_release);
    } else {
        waterMark.store(0, std::memory_order_release);
        state.store(PackState(epoch_id(), true), std::memory_order_release);
    }
}

void StackWatermark::start_processing_impl(void* context)
{
    iterator.reset();
    if (owner.IsManagedContext()) {
        iterator.reset(new StackWatermarkFramesIterator(*this));
        // runtime/stackWatermark.cpp:205-228: callee, caller, unwind margin.
        iterator->process_one(context);
        iterator->process_one(context);
        iterator->process_one(context);
    }
    update_watermark();
}

void StackWatermark::yield_processing()
{
    update_watermark();
    lock.unlock();
    lock.lock();
}

void StackWatermark::start_processing()
{
    if (processing_started()) { return; }
    lock.lock();
    if (!processing_started()) { start_processing_impl(nullptr); }
    lock.unlock();
}

void StackWatermark::finish_processing(void* context)
{
    lock.lock();
    if (!processing_started()) { start_processing_impl(context); }
    if (!IsDone()) {
        iterator->process_all(context);
        update_watermark();
    }
    lock.unlock();
}

void StackWatermark::restore_saved_top(const FrameInfo& savedTop)
{
    lock.lock();
    if (processing_started() && !IsDone() && iterator != nullptr) {
        iterator->process_all(nullptr);
        update_watermark();
        // Retire the drained boundary before another epoch can install one.
        // A carrier poll may have been armed since PreparedToRun.
        ThreadLocalData* tls = ThreadLocal::GetThreadLocalData();
        if (tls != nullptr && tls->mutator == &owner && IsDone(epoch_id())) {
            tls->ClearReturnPoll();
        }
    }
    owner.GetUnwindContext().frameInfo = savedTop;
    lock.unlock();
}

void StackWatermark::process_one()
{
    lock.lock();
    if (!processing_started()) { start_processing_impl(nullptr); }
    else if (!IsDone()) {
        iterator->process_one(nullptr);
        update_watermark();
    }
    lock.unlock();
}

// runtime/stackWatermark.cpp:178-197: the predicate is private to a locked
// assertion; the iterator must not be reset while its frontier is inspected.
#if (defined(MRT_DEBUG) && (MRT_DEBUG == 1)) || defined(MRT_PRODUCT_TESTABLE_INTERNALS)
void StackWatermark::assert_is_frame_safe(const FrameInfo& frame)
{
    std::lock_guard<std::mutex> guard(lock);
    CHECK(is_frame_safe(frame));
}
#endif

bool StackWatermark::is_frame_safe(const FrameInfo& frame) const
{
    if (!processing_started()) { return false; }
    if (IsDone()) { return true; }
    return frame.mFrame.GetSP() < iterator->caller();
}

void StackWatermark::ensure_safe(const FrameInfo& frame)
{
    CHECK_DETAIL(processing_started(), "Processing should already have started");
    if (IsDone(epoch_id())) { return; }
    // real_fp in HotSpot is the sender's SP, not the machine frame pointer.
    const uintptr_t senderSP = frame.CallerSP();
    const uintptr_t boundary = watermark();
    if (boundary != 0 && senderSP > boundary) { process_one(); }
}

void StackWatermark::on_safepoint() { start_processing(); }

namespace {
bool HasExposableFrame(Mutator& owner)
{
    if (!owner.IsManagedContext()) {
        return false;
    }
    const MachineFrame& top = owner.GetUnwindContext().frameInfo.mFrame;
    return top.GetFA() != nullptr && top.GetIP() != nullptr;
}
}

void StackWatermark::before_unwind()
{
    // stackWatermark.inline.hpp:86-106. Processing was started by on_safepoint
    // (javaThread.cpp:1112). A finished watermark has nothing to expose, and a
    // runtime leave has no Java frame: do not classify it.
    CHECK_DETAIL(processing_started(), "Processing should already have started");
    if (IsDone() || !HasExposableFrame(owner)) {
        return;
    }
    // stackWatermark.inline.hpp:90-93 walks with RegisterMap::UpdateMap::skip:
    // the exposed sender is identified only by frame type and CallerSP, which
    // the unwinder derives without save locations. Processing (process_one)
    // keeps its own fully mapped cursor.
    StackFrameStream frames(&owner.GetUnwindContext(), StackFrameStream::UpdateMap::SKIP);
    frames.Start();
    while (!frames.IsDone() && frames.Current().GetFrameType() != FrameType::MANAGED) { frames.Next(); }
    if (frames.IsDone()) { return; }
    frames.Next();
    while (!frames.IsDone() && frames.Current().GetFrameType() != FrameType::MANAGED) { frames.Next(); }
    if (!frames.IsDone()) { ensure_safe(frames.Current()); }
}

void StackWatermark::after_unwind()
{
    // stackWatermark.inline.hpp:109-124.
    CHECK_DETAIL(processing_started(), "Processing should already have started");
    if (IsDone() || !HasExposableFrame(owner)) {
        return;
    }
    StackFrameStream frames(&owner.GetUnwindContext());
    frames.Start();
    while (!frames.IsDone() && frames.Current().GetFrameType() != FrameType::MANAGED) { frames.Next(); }
    if (!frames.IsDone()) { ensure_safe(frames.Current()); }
}

// stackWatermark.inline.hpp:70-71,127-131: on_iteration assumes processing has
// already been started before a frame is exposed.
void StackWatermark::on_iteration(const FrameInfo& frame)
{
    CHECK_DETAIL(processing_started(), "Processing should already have started");
    if (IsDone()) { return; }
    // Unlike before/after_unwind, the walker supplies the exposed frame here.
    // A synchronous throw on Linux walks the live stack with a RELIABLE (empty)
    // saved UW context. Requiring that context would skip both EH traversal and
    // register restoration, leaving the persistent cursor in retired frames.
    // HotSpot stackWatermark.inline.hpp:127-131 also uses the supplied frame.
    ensure_safe(frame);
}

StackWatermarkProcessOopClosure::RootFunction StackWatermarkProcessOopClosure::select_function(void* context)
{
    return context == nullptr ? ZUncoloredRoot::process : reinterpret_cast<RootFunction>(context);
}
StackWatermarkProcessOopClosure::StackWatermarkProcessOopClosure(void* context, uintptr_t color)
    : function(select_function(context)), color(color) {}
void StackWatermarkProcessOopClosure::do_root(zaddress_unsafe* p) { function(p, color); }

#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
static_assert(sizeof(ZColorWatermark) == 16 && offsetof(ZColorWatermark, color) == 0 &&
              offsetof(ZColorWatermark, watermark) == 8, "ZColorWatermark layout is shared with rt_zgc_cycle");
#endif
#if !defined(CJCJ_SELFHOST_ZGC_CYCLE) || defined(MRT_TESTABLE_INTERNALS)
bool ZColorWatermark::covers(const ZColorWatermark& other) const
{
    if (watermark == 0) { return true; }
    if (other.watermark == 0) { return false; }
    return watermark >= other.watermark;
}
#endif

ZStackWatermark::ZStackWatermark(Mutator& owner) : StackWatermark(owner) { Reset(); }
void ZStackWatermark::Reset()
{
    StackWatermark::Reset();
    pendingFields.clear();
    processedEnd = 0;
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    static_assert(OldWatermarksMax == 3, "OldWatermarksMax is shared with rt_zgc_cycle");
    newest = static_cast<int>(CJCJ_ZRootsWatermarkReset(oldWatermarks, ZPointerStoreBadMask));
#else
    oldWatermarks[0] = { ZPointerStoreBadMask, 1 };
    oldWatermarks[1] = {};
    oldWatermarks[2] = {};
    newest = 0;
#endif
    allocStats = TLABStatistics{};
}
uintptr_t ZStackWatermark::prev_head_color() const { return oldWatermarks[newest].color; }
uintptr_t ZStackWatermark::prev_frame_color(const FrameInfo& frame) const
{
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    // HotSpot zStackWatermark.cpp:83-93. All ones means that no interval holds the frame.
    const uint64_t color = CJCJ_ZRootsWatermarkColor(oldWatermarks, newest, frame.mFrame.GetSP());
    if (color != UINT64_MAX) { return color; }
#else
    for (int i = newest; i >= 0; --i) {
        if (oldWatermarks[i].watermark == 0 || frame.mFrame.GetSP() <= oldWatermarks[i].watermark) {
            return oldWatermarks[i].color;
        }
    }
#endif
    LOG(RTLOG_FATAL, "Found no matching previous color for the frame");
    return 0;
}

void ZStackWatermark::save_old_watermark()
{
    const uintptr_t previousColor = GetEpoch();
    if (previousColor == prev_head_color()) { return; }
    const ZColorWatermark previous { previousColor, IsDone() ? 0 : last_processed_raw() };
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    // HotSpot zStackWatermark.cpp:64-77, :95-134.
    newest = static_cast<int>(CJCJ_ZRootsWatermarkSave(oldWatermarks, newest, previous.color, previous.watermark));
    CHECK_DETAIL(newest < OldWatermarksMax, "Unexpected amount of old watermarks");
#else
    int replace = -1;
    for (int i = 0; i <= newest; ++i) {
        if (previous.covers(oldWatermarks[i])) { replace = i; break; }
    }
    newest = replace == -1 ? newest + 1 : replace;
    CHECK_DETAIL(newest < OldWatermarksMax, "Unexpected amount of old watermarks");
    oldWatermarks[newest] = previous;
#endif
}

// oopMap.inline.hpp:89-110 (OopMapDo::iterate_oops_do) hands each oop
// location of a frame to the closure exactly once; ZUncoloredRoot::barrier
// (zUncoloredRoot.inline.hpp:34-70) then requires that location to still hold
// an address coloured by the frame colour. Cangjie stack maps may reach one
// physical heap slot several times in a frame: through two stack-map slots
// naming the same stack object and through a direct entry for that object's
// field. After the first heal the slot holds a load-good address, and an
// in-place relocated target can still lie inside the old forwarding range
// with no entry of its own, so reinterpreting it as an old-colour from
// address is not a legal barrier input. Heal each physical slot once per turn.
//
// A map root is healed in the turn of the frame whose map names it (its logical
// provenance), even when it lies physically in another frame: incoming stack
// arguments and callee-save areas. A field reached only by expanding a stack
// object (value-type sret, struct arguments) is healed in the turn of the
// managed frame that physically holds it, [.., ManagedFrameEnd), with that
// frame's colour and after its derived entries captured their bases. Fields of
// a frame not yet processed wait in pendingFields. A field that head roots
// reach and that no managed frame holds (below a managed frame's SP when that
// is known, or past the last one) is held by native code: the head heals it
// with the head colour, as it heals the native roots themselves. A field that
// a frame reaches and no frame holds, or one below a processed frame, is fatal.
class HealedSlots {
public:
    bool insert(const void* slot)
    {
        // Keep the common frame entirely on the stack. Do not copy those
        // keys to the overflow set: the prefix remains searchable.
        for (size_t i = 0; i < used; ++i) {
            if (slots[i] == slot) { return false; }
        }
        if (used < sizeof(slots) / sizeof(slots[0])) {
            slots[used++] = slot;
            return true;
        }
        return overflow.insert(slot).second;
    }
private:
    const void* slots[8];
    size_t used = 0;
    std::unordered_set<const void*> overflow;
};

static void HealOnce(StackWatermarkProcessOopClosure& closure, HealedSlots& healed, RootSlot& slot)
{
    if (!healed.insert(&slot)) {
        return;
    }
    static_cast<OopClosure&>(closure).do_oop(&HeapSlotAt<>(static_cast<void*>(&slot)));
}

void ZStackWatermark::assign_field(void* slot, uintptr_t end, bool head)
{
    const uintptr_t at = reinterpret_cast<uintptr_t>(slot);
    if (at < processedEnd) {
        LOG(RTLOG_FATAL, "stack field %p lies below processed managed frame end %p", slot,
            reinterpret_cast<void*>(processedEnd));
    }
    if (at >= end) { pendingFields.push_back(PendingField { slot, head }); }
}

void ZStackWatermark::close_stack(void* context)
{
    StackWatermarkProcessOopClosure closure(context, prev_head_color());
    HealedSlots healed;
    for (const PendingField& field : pendingFields) {
        if (!field.head) {
            LOG(RTLOG_FATAL, "expanded stack field %p has no managed owner frame", field.slot);
        }
        HealOnce(closure, healed, *static_cast<RootSlot*>(field.slot));
    }
    pendingFields.clear();
}

void ZStackWatermark::process_head(void* context)
{
    StackWatermarkProcessOopClosure closure(context, prev_head_color());
    HealedSlots healed;
    // Head roots have no frame: every expanded field belongs to a managed frame
    // of this stack and is healed in that frame's turn of the first segment.
    RootVisitor roots = [&](RootSlot& root) {
        owner.VisitHeapRootSlots(root, [&](RootSlot& slot) {
            if (&slot == &root) {
                HealOnce(closure, healed, slot);
            } else {
                assign_field(static_cast<void*>(&slot), 0, true);
            }
        });
    };
    owner.VisitExceptionRoots(roots);
    owner.VisitNativeFrameRoots(roots);
    // zStackWatermark.cpp:169 (oops_do_no_frames): slots in native local
    // regions have the head colour, with no stack frame to assign them to.
    owner.VisitLocalRegionRoots([&](RootSlot& slot) { HealOnce(closure, healed, slot); });
    zaddress_unsafe* invisible = owner.GetGCData().invisible_root();
    if (invisible != nullptr) { ZUncoloredRoot::process_invisible(invisible, prev_head_color()); }
}

void ZStackWatermark::start_processing_impl(void* context)
{
    save_old_watermark();
    pendingFields.clear();
    processedEnd = 0;
    process_head(context);
    owner.GetGCData().InstallMasks(ThreadGCData::PublishedMasks());
    if ((ZGeneration::young() != nullptr && ZGeneration::young()->is_phase_mark()) ||
        (ZGeneration::old() != nullptr && ZGeneration::old()->is_phase_mark())) {
        ZThreadLocalAllocBuffer::retire(owner, allocStats);
    }
    auto* buffer = owner.GetGCData().storeBarrierBuffer;
    // OpenJDK zStackWatermark.cpp:202-206. Publish the epoch after draining.
    if (buffer != nullptr) {
        buffer->on_new_phase();
    }
    StackWatermark::start_processing_impl(context);
    // StackWatermark::start_processing_impl creates no frames iterator outside a
    // managed context, so no managed frame can hold a head field: close now.
    if (!owner.IsManagedContext()) { close_stack(context); }
}

void ZStackWatermark::process(const FrameInfo& frame, const RegSlotsMap& registers, void* frameContext)
{
    const auto& call = *static_cast<const WatermarkFrameContext*>(frameContext);
    void* context = call.roots;
    StackWatermarkProcessOopClosure closure(context, prev_frame_color(frame));
    const uintptr_t end = frame.ManagedFrameEnd();
    HealedSlots healed;
    auto field = [&](RootSlot& slot) {
        assign_field(static_cast<void*>(&slot), end, false);
        if (reinterpret_cast<uintptr_t>(&slot) < end) { HealOnce(closure, healed, slot); }
    };
    RootVisitor roots = [&](RootSlot& root) {
        owner.VisitHeapRootSlots(root, [&](RootSlot& slot) {
            if (&slot == &root) {
                HealOnce(closure, healed, slot);
            } else {
                field(slot);
            }
        });
    };
    // oopMap.cpp:412-421 (ProcessDerivedOop) re-reads the unhealed base for
    // every derived entry, so each derived word is a fresh old-colour input. A
    // stack-object base is expanded like any other: its fields go to their owner.
    RootVisitor derivedRoots = [&](RootSlot& root) {
        owner.VisitHeapRootSlots(root, [&](RootSlot& slot) {
            if (&slot == &root) {
                static_cast<OopClosure&>(closure).do_oop(&HeapSlotAt<>(static_cast<void*>(&slot)));
            } else {
                field(slot);
            }
        });
    };
    DerivedPtrVisitor derived = Mutator::MakeDerivedRootVisitor(derivedRoots);
    if (call.heapMap == nullptr) {
        StackFrameCursor::ProcessFrame(frame, registers, roots, owner, &derived, false);
    } else if (call.heapMap->IsValid()) {
        StackFrameCursor::VisitManagedFrameRoots(*call.heapMap, frame, registers, roots, &derived);
    }
    if (end == 0) { return; }
    // After this frame's derived entries and roots: fields that younger frames
    // or head roots reached inside this frame.
    // The frame's SP, when the unwinder published one, is its lower bound: a
    // head field below it lies in native code between managed frames.
    const uintptr_t low = frame.mFrame.GetSP();
    StackWatermarkProcessOopClosure headClosure(context, prev_head_color());
    HealedSlots headHealed;
    size_t kept = 0;
    for (const PendingField& field : pendingFields) {
        const uintptr_t at = reinterpret_cast<uintptr_t>(field.slot);
        if (at >= end) {
            pendingFields[kept++] = field;
        } else if (field.head && low != 0 && at < low) {
            HealOnce(headClosure, headHealed, *static_cast<RootSlot*>(field.slot));
        } else {
            HealOnce(closure, healed, *static_cast<RootSlot*>(field.slot));
        }
    }
    pendingFields.resize(kept);
    processedEnd = end;
}

void ZStackWatermark::ShiftForGrow(intptr_t offset)
{
    StackWatermark::OnStackGrow(offset);
    if (!pendingFields.empty()) {
        LOG(RTLOG_FATAL, "stack grows with %zu expanded stack fields pending", pendingFields.size());
    }
    if (processedEnd != 0) { processedEnd += offset; }
#if defined(CJCJ_SELFHOST_ZGC_CYCLE)
    CJCJ_ZRootsWatermarkShift(oldWatermarks, newest, offset);
#else
    for (int i = 0; i <= newest; ++i) {
        if (oldWatermarks[i].watermark > 1) { oldWatermarks[i].watermark += offset; }
    }
#endif
}

void ZStackWatermark::OnStackGrow(intptr_t offset)
{
    std::lock_guard<std::mutex> guard(lock);
    ShiftForGrow(offset);
}

// HotSpot runtime/stackWatermarkSet.cpp:163-171.
void StackWatermarkSet::safepoint_synchronize_begin()
{
    if (VMThread::is_VM_thread() && VMThread::vm_operation()->skip_thread_oop_barriers()) { return; }
    ThreadsListHandle threads;
    for (size_t i = 0; i < threads.length(); ++i) {
        Mutator& thread = *threads.thread_at(i);
        auto lock = thread.LockLifecycle();
        if (!thread.IsGCDetached()) { start_processing(thread); }
    }
}

void StackWatermarkSet::on_safepoint(Mutator& mutator) { mutator.GetStackWatermark().on_safepoint(); }
void StackWatermarkSet::start_processing(Mutator& mutator) { mutator.GetStackWatermark().start_processing(); }
void StackWatermarkSet::finish_processing(Mutator& mutator, void* context)
{
    mutator.GetStackWatermark().finish_processing(context);
}
void StackWatermarkSet::before_unwind(Mutator& mutator)
{
    mutator.GetStackWatermark().before_unwind();
    UpdatePollValues(ThreadLocal::GetThreadLocalData());
}
void StackWatermarkSet::after_unwind(Mutator& mutator)
{
    mutator.GetStackWatermark().after_unwind();
    UpdatePollValues(ThreadLocal::GetThreadLocalData());
}
void StackWatermarkSet::on_iteration(Mutator& mutator, const FrameInfo& frame)
{
    mutator.GetStackWatermark().on_iteration(frame);
}
uintptr_t StackWatermarkSet::lowest_watermark(Mutator& mutator) { return mutator.GetStackWatermark().watermark(); }
} // namespace MapleRuntime
