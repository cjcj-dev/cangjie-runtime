// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_CJCJ_MUTATOR_SIG_BRIDGE_H
#define MRT_CJCJ_MUTATOR_SIG_BRIDGE_H

#include <cstdint>

#ifdef CJCJ_SELFHOST_MUTATOR_SIG
// Signal routing and mutator state in cjcj-runtime `rt_api/src/rt_signal_mutator.cj`.
// Pointers travel as uint64_t; see the Cangjie source for each contract.
extern "C" {
int32_t _CN6rt_api10rtSigRouteHi(int32_t signal);
uint64_t _CN6rt_api15rtSigPendingAddHmi(uint64_t table, int32_t signal);
int32_t _CN6rt_api16rtSigPendingTakeHmi(uint64_t table, int32_t last);
uint64_t _CN6rt_api19rtSigMaskDropMarkedHmmmi(uint64_t set, uint64_t marks, uint64_t stride, int32_t nsig);
int32_t _CN6rt_api14rtSigChainPlanHmjim(uint64_t handler, uint32_t flags, int32_t signal, uint64_t mask);
int64_t _CN6rt_api16rtSigHandlerFindHmmmm(uint64_t entries, uint64_t count, uint64_t stride, uint64_t fn);
int32_t _CN6rt_api15rtSigCodeNameIdHii(int32_t signal, int32_t code);
uint64_t _CN6rt_api18rtMutSetSaferegionHmj(uint64_t state, uint32_t value);
bool _CN6rt_api17rtMutInSaferegionHm(uint64_t state);
uint64_t _CN6rt_api17rtMutPublishLeaveHmm(uint64_t handshake, uint64_t state);
uint64_t _CN6rt_api15rtMutSuspendSetHmj(uint64_t flags, uint32_t request);
uint64_t _CN6rt_api17rtMutSuspendClearHmj(uint64_t flags, uint32_t request);
uint32_t _CN6rt_api16rtMutSuspendLoadHm(uint64_t flags);
int32_t _CN6rt_api18rtMutSuspendActionHjb(uint32_t flags, bool preempt);
int32_t _CN6rt_api13rtMutParkNextHbb(bool inSafe, bool hasAnchor);
bool _CN6rt_api23rtMutWatermarkNeedsPollHbmmm(bool started, uint64_t boundary, uint64_t poll, uint64_t pollBit);
uint64_t _CN6rt_api17rtMutEnumYoungSetHmb(uint64_t field, bool young);
bool _CN6rt_api17rtMutEnumYoungGetHm(uint64_t field);
uint64_t _CN6rt_api15rtMgrReaderSlotHmm(uint64_t tls, uint64_t slotMask);
bool _CN6rt_api18rtMgrReadersActiveHmmmm(uint64_t overflow, uint64_t slots, uint64_t count, uint64_t stride);
} // extern "C"

namespace MapleRuntime {
inline uint64_t CjFieldAddr(const volatile void* field) { return reinterpret_cast<uint64_t>(field); }
} // namespace MapleRuntime
#endif // CJCJ_SELFHOST_MUTATOR_SIG

#endif // MRT_CJCJ_MUTATOR_SIG_BRIDGE_H
