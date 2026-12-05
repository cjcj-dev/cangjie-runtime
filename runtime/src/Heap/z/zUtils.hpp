// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// gc/z/zUtils.hpp:31-61
#pragma once
#include <cstddef>
#include <cstdint>
#include "Heap/z/zAddress.hpp"

namespace MapleRuntime {
class ZUtils {
public:
    // Thread
    static const char* thread_name();

    // Allocation
    static uintptr_t alloc_aligned_unfreeable(size_t alignment, size_t size);

    // Object
    static size_t object_size(zaddress address);
    static void object_copy_disjoint(zaddress from, zaddress to, size_t size);
    static void object_copy_conjoint(zaddress from, zaddress to, size_t size);
    static void object_copy_disjoint_atomic(zaddress from, zaddress to, size_t offset, size_t size);

    // Memory
    static void fill(uintptr_t* addr, size_t count, uintptr_t value);
    template <typename T>
    static void copy_disjoint(T* dest, const T* src, size_t count);
    template <typename T>
    static void copy_disjoint(T* dest, const T* src, int count);

    // Sort
    template <typename T, typename Comparator>
    static void sort(T* array, size_t count, Comparator comparator);
    template <typename T, typename Comparator>
    static void sort(T* array, int count, Comparator comparator);
};
} // namespace MapleRuntime
