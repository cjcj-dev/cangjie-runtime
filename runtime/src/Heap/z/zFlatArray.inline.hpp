// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#ifndef MRT_Z_FLAT_ARRAY_INLINE_HPP
#define MRT_Z_FLAT_ARRAY_INLINE_HPP

#include "ObjectModel/MArray.inline.h"

namespace MapleRuntime::ZFlatArray {
constexpr size_t PairSize = 2 * sizeof(uintptr_t);
constexpr size_t NoReference = PairSize;

// Return the reference column's byte offset for a two-word inline struct.
inline size_t PairReferenceOffset(const TypeInfo* component)
{
    if (!component->IsStructType() || component->GetComponentSize() != PairSize) {
        return NoReference;
    }
    switch (component->GetGCTib().tag) {
        case SIGN_BIT | 1: return 0;
        case SIGN_BIT | 2: return sizeof(uintptr_t);
        default: return NoReference;
    }
}
}

#endif
