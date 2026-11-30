// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
//
// #1345: ZGC zArguments.cpp:141-144 aliases the legacy collection interval to
// ZCollectionIntervalMajor only; ZCollectionIntervalMinor keeps its independent
// -1 default (z_globals.hpp:62-66).
#include "gc_unittest.hpp"
#if defined(__linux__)
#include <cstdio>
#include <cstdlib>
#include "Cangjie.h"
#include "Heap/z/z_globals.hpp"

using namespace MapleRuntime;

namespace {
void CheckBackupInterval(uint64_t seconds, double expectedMajor)
{
    setenv("cjUncommit", "0", 1);
    unsetenv("cjBackupGCInterval");
    RuntimeParam params {};
    params.heapParam.heapSize = 32 * 1024;
    params.coParam.processorNum = 1;
    // InitCJRuntime scales seconds to nanoseconds (CangjieRuntimeApi.cpp).
    params.gcParam.backupGCInterval = seconds;
    GC_EXPECT_EQ(InitCJRuntime(&params), E_OK);
    const double major = ZCollectionIntervalMajor;
    const double minor = ZCollectionIntervalMinor;
    std::fprintf(stderr, "BACKUP_GC_INTERVAL_TARGET seconds=%llu major=%.3f minor=%.3f\n",
                 static_cast<unsigned long long>(seconds), major, minor);
    GC_EXPECT_TRUE(major == expectedMajor);
    GC_EXPECT_TRUE(minor == -1.0);
}
}

GC_RUNTIME_OTHER_VM_TEST(BackupGCInterval1345, AliasesMajorOnly) { CheckBackupInterval(12, 12.0); }
GC_RUNTIME_OTHER_VM_TEST(BackupGCInterval1345, ZeroDisablesBoth) { CheckBackupInterval(0, -1.0); }
#endif
