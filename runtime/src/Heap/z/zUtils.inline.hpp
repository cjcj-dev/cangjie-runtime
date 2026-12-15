// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// gc/z/zUtils.inline.hpp:24-112
#pragma once
#include "Heap/z/zUtils.hpp"

#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>
#if defined(_WIN32)
#include <malloc.h>
#endif

#include "Base/Copy.h"
#include "Common/BaseObject.h"
#include "Common/PageAllocator.h"
#include "Base/Globals.h"
#include "Base/Log.h"
#include "Heap/z/zAddress.inline.hpp"
#if defined(CANGJIE_TSAN_SUPPORT)
#include "Sanitizer/SanitizerInterface.h"
#endif

namespace MapleRuntime {
// zUtils.inline.hpp:37-50
inline uintptr_t ZUtils::alloc_aligned_unfreeable(size_t alignment, size_t size)
{
    assert(alignment != 0 && (alignment & (alignment - 1)) == 0);
    const size_t eff_align = alignment < sizeof(void*) ? sizeof(void*) : alignment;
    const size_t alloc_size = size == 0 ? 1 : size;
    void* aligned_addr = nullptr;
#if defined(_WIN32)
    aligned_addr = _aligned_malloc(alloc_size, eff_align);
    if (aligned_addr == nullptr) {
        LOG(RTLOG_FATAL, "ZGC alloc_aligned_unfreeable _aligned_malloc failed (%zu bytes, align %zu)",
            alloc_size, eff_align);
    }
    if (size > 0) {
        memset(aligned_addr, 0, size);
    }
#else
    if (eff_align <= alignof(std::max_align_t)) {
        aligned_addr = std::calloc(1, alloc_size);
        if (aligned_addr == nullptr) {
            LOG(RTLOG_FATAL, "ZGC alloc_aligned_unfreeable calloc failed (%zu bytes)", alloc_size);
        }
    } else {
        const int rc = posix_memalign(&aligned_addr, eff_align, alloc_size);
        if (rc != 0 || aligned_addr == nullptr) {
            LOG(RTLOG_FATAL, "ZGC alloc_aligned_unfreeable posix_memalign failed (%zu bytes, align %zu, rc=%d)",
                alloc_size, eff_align, rc);
        }
        if (size > 0) {
            memset(aligned_addr, 0, size);
        }
    }
#endif
    // As in ZGC, the returned storage is intentionally not freeable.
    return reinterpret_cast<uintptr_t>(aligned_addr);
}

// zUtils.inline.hpp:61-63. Inline the non-array fast path (BaseObject.inline.h:12-22)
// without pulling MArray.inline.h into zHeap.hpp's include cycle.
inline size_t ZUtils::object_size(zaddress address)
{
    const BaseObject* const obj = to_object(address);
    const TypeInfo* const kls = obj->GetTypeInfo();
    if (LIKELY(!kls->IsArrayType())) {
        return AlignUp<size_t>(kls->GetInstanceSize() + TYPEINFO_PTR_SIZE, AllocatorUtils::ALLOC_ALIGNMENT);
    }
    return obj->GetSize();
}

// zUtils.inline.hpp:65-67 (Copy::aligned_disjoint_words)
inline void ZUtils::object_copy_disjoint(zaddress from, zaddress to, size_t size)
{
    memcpy(reinterpret_cast<void*>(untype(to)), reinterpret_cast<const void*>(untype(from)), size);
#if defined(CANGJIE_TSAN_SUPPORT)
    // I17 (PLAN §5): TSAN shadow follows the relocated object; HotSpot has no TSAN heap.
    Sanitizer::TsanFixShadow(reinterpret_cast<void*>(untype(from)), reinterpret_cast<void*>(untype(to)), size);
#endif
}

// zUtils.inline.hpp:69-73 (Copy::aligned_conjoint_words)
inline void ZUtils::object_copy_conjoint(zaddress from, zaddress to, size_t size)
{
    if (from != to) {
        memmove(reinterpret_cast<void*>(untype(to)), reinterpret_cast<const void*>(untype(from)), size);
#if defined(CANGJIE_TSAN_SUPPORT)
        Sanitizer::TsanFixShadow(reinterpret_cast<void*>(untype(from)), reinterpret_cast<void*>(untype(to)), size);
#endif
    }
}

// zUtils.inline.hpp:75-80
inline void ZUtils::object_copy_disjoint_atomic(zaddress from, zaddress to, size_t offset, size_t size)
{
    const uintptr_t from_addr = untype(from) + offset;
    const uintptr_t to_addr = untype(to) + offset;

    assert((size & (sizeof(uintptr_t) - 1)) == 0);
    Copy::disjoint_words_atomic(reinterpret_cast<const uintptr_t*>(from_addr),
                                reinterpret_cast<uintptr_t*>(to_addr), size / sizeof(uintptr_t));
}

// zUtils.inline.hpp:82-85
template <typename T>
inline void ZUtils::copy_disjoint(T* dest, const T* src, size_t count)
{
    memcpy(dest, src, sizeof(T) * count);
}

// zUtils.inline.hpp:87-92
template <typename T>
inline void ZUtils::copy_disjoint(T* dest, const T* src, int count)
{
    assert(count >= 0);

    copy_disjoint(dest, src, static_cast<size_t>(count));
}

// zUtils.inline.hpp:94-103
template <typename T, typename Comparator>
inline void ZUtils::sort(T* array, size_t count, Comparator comparator)
{
    using SortType = int(const void*, const void*);
    using ComparatorType = int(const T*, const T*);

    ComparatorType* const comparator_fn_ptr = comparator;

    // We rely on ABI compatibility between ComparatorType and SortType
    qsort(array, count, sizeof(T), reinterpret_cast<SortType*>(comparator_fn_ptr));
}

// zUtils.inline.hpp:105-110
template <typename T, typename Comparator>
inline void ZUtils::sort(T* array, int count, Comparator comparator)
{
    assert(count >= 0);

    sort(array, static_cast<size_t>(count), comparator);
}
} // namespace MapleRuntime
