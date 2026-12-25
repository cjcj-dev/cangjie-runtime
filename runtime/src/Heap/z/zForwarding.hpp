// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_Z_FORWARDING_H
#define MRT_Z_FORWARDING_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <condition_variable>
#include <mutex>
#include <limits>
#include <memory>
#include <new>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Base/Panic.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zForwardingEntry.hpp"
#include "Heap/z/zPageAge.hpp"
#include "Heap/z/zForwardingAllocator.hpp"
#include "Heap/z/zAttachedArray.hpp"

#include "Heap/z/zGeneration.hpp"

namespace MapleRuntime {
class BaseObject;

class ZLiveMap;
class ZRelocateQueue;

// zForwarding.hpp:44-110 — one off-heap object per relocated page.
// _entries is a ZAttachedArray sitting after this object (zAttachedArray.inline.hpp:44-54).
// Source-page retention: _ref_count / _ref_lock / _done (zForwarding.cpp:34-194).
// Forwarding storage belongs to the generation relocation set.
class ZForwarding {
public:
    using AttachedArray = ZAttachedArray<ZForwarding, ZForwardingEntry>;

    static constexpr uint32_t kAlignShift = 3;

    static size_t nentries(size_t objectCountUpperBound);
    static uint32_t nentries(const ZPage* page);
    static ZForwarding* alloc(ZForwardingAllocator* allocator, ZPage* page, PageAge to_age);

    zoffset start() const;
    size_t size() const;
    size_t regionSize() const { return _size; }
    size_t object_alignment_shift() const { return _object_alignment_shift; }
    PageAge from_age() const { return _from_age; }
    PageAge to_age() const { return _to_age; }
    bool is_promotion() const { return _from_age != PageAge::old && _to_age == PageAge::old; }
    ZPage* page() const;
    void verify() const;
    size_t length() const { return _entries.length(); }

    bool covers(zoffset offset) const { return offset >= start() && offset - start() < size(); }

    uintptr_t index(zoffset from) const;

    ZForwardingEntry* entries() const;

    ForwardingEntry at(ForwardingCursor* cursor) const;

    ForwardingEntry first(uintptr_t fromIndex, ForwardingCursor* cursor) const;

    ForwardingEntry next(ForwardingCursor* cursor) const;

    // zForwarding.inline.hpp:230-245 plus a bound: our nentries estimate can undersize
    // (REPORT-fwdentries). A miss is a state every caller already handles.
    ForwardingEntry find_index(uintptr_t fromIndex, ForwardingCursor* cursor) const;

    // zForwarding.inline.hpp:248-252 — miss is null, never geometry.
    zaddress find(zaddress_unsafe from) const;
    zaddress find(zaddress_unsafe from, ForwardingCursor* cursor) const;
    zaddress find(zaddress from, ForwardingCursor* cursor) const;
    void prefetch_entry(zaddress_unsafe from, bool for_write = false) const;
    void prefetch_entry(zaddress from, bool for_write = false) const;

    template<typename Fn>
    void for_each_from(Fn&& fn) const
    {
        for (size_t i = 0; i < _entries.length(); ++i) {
            ForwardingCursor cursor = i;
            const ForwardingEntry entry = at(&cursor);
            if (entry.populated()) {
                fn(ZOffset::address_unsafe(start() + (entry.from_index() << object_alignment_shift())));
            }
        }

    }

    zoffset insert_index(uintptr_t fromIndex, zoffset toOffset, ForwardingCursor* cursor);
    zaddress insert(zaddress from, zaddress to, ForwardingCursor* cursor);

    enum class ZPublishState : int8_t {
        none,
        published,
        reject,
        accept,
    };

    void relocated_remembered_fields_register(volatile zpointer* field);

    bool relocated_remembered_fields_is_concurrently_scanned() const;

    // zForwarding.cpp:relocated_remembered_fields_published_contains.
    // Verification is observational; unlike apply_to_published it never clears.
    bool relocated_remembered_fields_published_contains(volatile zpointer* field);

    void relocated_remembered_fields_after_relocate();

    void relocated_remembered_fields_publish();

    void relocated_remembered_fields_notify_concurrent_scan_of();

    template<typename Function>
    void relocated_remembered_fields_apply_to_published(Function function);

    // zForwarding.cpp:51-53 / :86-194. Source-page ownership only.
    bool claim();
    bool is_claimed() const;
    bool in_place() const;
    void set_in_place();
    bool retain_page(ZRelocateQueue* queue);
    void release_page();
    ZPage* detach_page();
    void mark_done();
    bool is_done() const;
    void in_place_relocation_claim_page();
    void in_place_relocation_start(zoffset relocated_watermark);
    void in_place_relocation_finish();
    bool in_place_relocation_is_below_top_at_start(zoffset offset) const;


private:
    // zForwarding.inline.hpp:59-76
    ZForwarding(ZPage* page, zoffset start, size_t regionSize, size_t nentries,
                PageAge from_age, PageAge to_age, size_t object_alignment_shift);

    zaddress find(zoffset from, ForwardingCursor* cursor) const;

    const zoffset _start;
    const size_t _size;
    const size_t _object_alignment_shift;
    const AttachedArray _entries;
    ZPage* const _page;
    const PageAge _from_age;
    const PageAge _to_age;
    std::atomic<bool> _claimed;
    std::atomic<bool> _in_place;
    zoffset_end _in_place_top_at_start;
    std::atomic<std::thread::id> _in_place_thread;
    mutable std::mutex _ref_lock;
    std::condition_variable _ref_changed;
    std::atomic<int32_t> _ref_count;
    std::atomic<bool> _done;
    std::atomic<ZPublishState> _relocated_remembered_fields_state;
    std::vector<volatile zpointer*> _relocated_remembered_fields_array;
    uint32_t _relocated_remembered_fields_publish_young_seqnum;
};

// Attached-entry spelling used by existing consumers.
using ForwardingEntries = ZForwarding;

} // namespace MapleRuntime

#include "Heap/z/zForwarding.inline.hpp"

#endif // MRT_Z_FORWARDING_H
