// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
#pragma once

#include <cstddef>
#include <vector>

namespace MapleRuntime {
// Short-lived GC traversal storage. Only entries beyond Capacity use the heap.
template<typename T, size_t Capacity>
class InlineBuffer {
public:
    size_t size() const { return count; }
    bool empty() const { return count == 0; }
    const T& operator[](size_t i) const { return i < Capacity ? local[i] : overflow[i - Capacity]; }
    void push_back(T value)
    {
        if (count < Capacity) {
            local[count] = value;
        } else {
            overflow.push_back(value);
        }
        ++count;
    }
    T pop_back()
    {
        T value = (*this)[count - 1];
        if (--count >= Capacity) { overflow.pop_back(); }
        return value;
    }
private:
    T local[Capacity];
    std::vector<T> overflow;
    size_t count = 0;
};
} // namespace MapleRuntime
