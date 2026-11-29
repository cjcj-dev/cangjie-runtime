// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#pragma once
#include <cstddef>
// ZGC z_globals.hpp: keep defaults in one flag table.
#define Z_FLAGS(product) \
    product(double, ZAllocationSpikeTolerance, 2.0) \
    product(double, ZFragmentationLimit, 5.0) \
    product(double, ZYoungCompactionLimit, 25.0) \
    product(unsigned, ZIndexDistributorStrategy, 0) \
    product(bool, ZProactive, true) \
    product(bool, ZCollectionIntervalOnly, false)
namespace MapleRuntime {
#if defined(MRT_TESTABLE_INTERNALS)
extern size_t ZFailLargerCommits; // ZGC z_globals.hpp:122 develop flag, bytes.
extern size_t ZFailUncommitLimit; // Develop-only uncommit cap (~size_t{0} disables).
#endif
extern bool UseDynamicNumberOfGCThreads;
// Resolved at startup; explicit soft limits always take precedence.
extern bool ZAutomaticHeapSizing;
extern bool ZSoftMaxExplicitlySet;
constexpr bool ZAutomaticHeapSizingDefault = true;
// ZGC z_globals.hpp:62-66: independent minor/major timer flags, disabled by default.
extern double ZCollectionIntervalMinor;
extern double ZCollectionIntervalMajor;
#define DECLARE_Z_FLAG(type, name, value) constexpr type name = value;
Z_FLAGS(DECLARE_Z_FLAG)
#undef DECLARE_Z_FLAG
}
