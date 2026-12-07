// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#ifndef MRT_GC_UNIT_STACK_MAP_CONFIG_SCOPE_HPP
#define MRT_GC_UNIT_STACK_MAP_CONFIG_SCOPE_HPP

#include "CangjieRuntime.h"

namespace MapleRuntime::GcUnit {
class StackMapConfigScope {
public:
    StackMapConfigScope() = default;
    explicit StackMapConfigScope(StackGrowConfig grow)
    {
        CangjieRuntime::stackGrowConfig = grow;
        CangjieRuntime::stackPtrMapConfig = grow == StackGrowConfig::STACK_GROW_ON
            ? StackPtrMapConfig::STACK_PTR_MAP_ON : StackPtrMapConfig::STACK_PTR_MAP_OFF;
    }
    ~StackMapConfigScope()
    {
        CangjieRuntime::stackGrowConfig = savedGrow;
        CangjieRuntime::stackPtrMapConfig = savedMap;
    }

    StackMapConfigScope(const StackMapConfigScope&) = delete;
    StackMapConfigScope& operator=(const StackMapConfigScope&) = delete;

private:
    const StackGrowConfig savedGrow = CangjieRuntime::stackGrowConfig;
    const StackPtrMapConfig savedMap = CangjieRuntime::stackPtrMapConfig;
};
} // namespace MapleRuntime::GcUnit

#endif
