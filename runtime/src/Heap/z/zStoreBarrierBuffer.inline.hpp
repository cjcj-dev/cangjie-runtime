// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.

#pragma once
#include "Heap/z/zStoreBarrierBuffer.hpp"
namespace MapleRuntime {
inline void StoreBarrierBuffer::add(volatile zpointer* p, zpointer prev)
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    if (CJCJ_ZStoreBarrierBufferLiveTryPush(reinterpret_cast<const uint8_t*>(this),
                                             reinterpret_cast<uint64_t>(p), static_cast<uint64_t>(prev)) == 0) {
        Flush();
        (void)CJCJ_ZStoreBarrierBufferLiveTryPush(reinterpret_cast<const uint8_t*>(this),
                                                  reinterpret_cast<uint64_t>(p), static_cast<uint64_t>(prev));
    }
#else
    if (current == 0) {
        Flush();
    }
    current -= sizeof(StoreBarrierEntry);
    buffer[Current()] = { p, prev };
#endif
}

inline size_t StoreBarrierBuffer::Current() const
{
#if defined(CJCJ_SELFHOST_ZGC_HEAP)
    return static_cast<size_t>(CJCJ_ZStoreBarrierBufferLiveCurrent(reinterpret_cast<const uint8_t*>(this)) /
                               sizeof(StoreBarrierEntry));
#else
    return current / sizeof(StoreBarrierEntry);
#endif
}
}
