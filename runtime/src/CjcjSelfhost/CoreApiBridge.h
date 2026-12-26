// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

#ifndef MRT_CJCJ_CORE_API_BRIDGE_H
#define MRT_CJCJ_CORE_API_BRIDGE_H

#include <cstdint>

#ifdef CJCJ_SELFHOST_CORE_API
extern "C" {

// Hook table registration (`rt_asm`: x86_64.S / aarch64.S)
void cj_api_set_hooks(const void* table);

// Base/SysCall + os/Processor + os/Linux/{LoadAverage,Path} + Base/TimeUtils + Base/MemUtils
int32_t _CN6rt_api13rtApiOsGetPidHv(void);
int32_t _CN6rt_api13rtApiOsGetTidHv(void);
int32_t _CN6rt_api12rtApiOsFutexHmii(uint64_t uaddr, int32_t op, int32_t val);
uint64_t _CN6rt_api18rtApiTimeMonoNanosHv(void);
uint64_t _CN6rt_api19rtApiTimeMonoMicrosHv(void);
uint64_t _CN6rt_api19rtApiTimeMonoMillisHv(void);
uint64_t _CN6rt_api18rtApiTimeSleepNanoHm(uint64_t ns);
bool _CN6rt_api11rtApiMemSetHmmim(uint64_t dest, uint64_t destMax, int32_t c, uint64_t count);
bool _CN6rt_api12rtApiMemCopyHmmmm(uint64_t dest, uint64_t destMax, uint64_t src, uint64_t count);

// Common/NativeAllocator + Common/RunType + Base/SingleWriterSynchronizer
uint64_t _CN6rt_api13rtApiMapPagesHm(uint64_t bytes);
bool _CN6rt_api15rtApiUnmapPagesHmm(uint64_t addr, uint64_t bytes);
bool _CN6rt_api19rtApiInitRunTypeMapHmmmjmj(
    uint64_t typesPtr, uint64_t typeStride, uint64_t sizeFieldOff,
    uint32_t numTypes, uint64_t size2IdxPtr, uint32_t maxTypes);
uint64_t _CN6rt_api19rtApiSwsSynchronizeHmmmm(
    uint64_t enterPtr, uint64_t exitsPtr, uint64_t waitingForPtr, uint64_t semPtr);

// os/{Processor,Linux/LoadAverage,Linux/Path}
uint32_t _CN6rt_api25rtApiOsInitProcessorCountHv(void);
uint32_t _CN6rt_api28rtApiOsInitialProcessorCountHv(void);
uint64_t _CN6rt_api23rtApiOsGetTotalRamBytesHv(void);
int32_t _CN6rt_api21rtApiOsGetLoadAverageHmi(uint64_t outPtr, int32_t nelem);
int64_t _CN6rt_api19rtApiOsPathBaseNameHmmm(uint64_t pathPtr, uint64_t outBuf, uint64_t outCap);

// Base/CString pure search & env config parsers
uint64_t _CN6rt_api12rtApiCStrLenHm(uint64_t cstr);
int64_t _CN6rt_api17rtApiCStrFindCharHmmhm(uint64_t cstr, uint64_t len, uint8_t ch, uint64_t begin);
int64_t _CN6rt_api19rtApiCStrFindSubstrHmmmm(uint64_t hay, uint64_t hayLen, uint64_t needle, uint64_t begin);
int64_t _CN6rt_api20rtApiCStrRFindSubstrHmmm(uint64_t hay, uint64_t hayLen, uint64_t needle);
uint64_t _CN6rt_api21rtApiCStrRemoveSpacesHmmm(uint64_t src, uint64_t srcLen, uint64_t dst);
bool _CN6rt_api16rtApiIsPosNumberHmm(uint64_t cstr, uint64_t len);
bool _CN6rt_api13rtApiIsNumberHmm(uint64_t cstr, uint64_t len);
bool _CN6rt_api21rtApiParseFlagFromEnvHm(uint64_t cstr);
int32_t _CN6rt_api20rtApiParseNumFromEnvHm(uint64_t cstr);
uint64_t _CN6rt_api23rtApiParsePosNumFromEnvHm(uint64_t cstr);
uint64_t _CN6rt_api21rtApiParseSizeFromEnvHm(uint64_t cstr);
uint64_t _CN6rt_api21rtApiParseTimeFromEnvHm(uint64_t cstr);

// Base/Log + Base/LogFile + LogManager state & formatters
int32_t _CN6rt_api18rtApiParseLogLevelHm(uint64_t cstr);
bool _CN6rt_api24rtApiHasCommandInjectionHm(uint64_t cstr);
int64_t _CN6rt_api12rtApiWriteFdHimm(int32_t fd, uint64_t cstr, uint64_t len);
int32_t _CN6rt_api19rtApiLogGetMinLevelHv(void);
int32_t _CN6rt_api19rtApiLogSetMinLevelHi(int32_t level);
bool _CN6rt_api21rtApiLogCheckMinLevelHi(int32_t level);
bool _CN6rt_api21rtApiLogFileIsEnabledHi(int32_t logType);
uint64_t _CN6rt_api22rtApiLogFileSetEnabledHib(int32_t logType, bool enabled);
uint64_t _CN6rt_api22rtApiLogFileGetMaxSizeHi(int32_t logType);
uint64_t _CN6rt_api22rtApiLogFileSetMaxSizeHim(int32_t logType, uint64_t maxSize);
uint64_t _CN6rt_api21rtApiLogFileGetCurPosHi(int32_t logType);
uint64_t _CN6rt_api21rtApiLogFileSetCurPosHim(int32_t logType, uint64_t curPos);
int32_t _CN6rt_api23rtApiLogFileGetLogLevelHv(void);
uint64_t _CN6rt_api23rtApiLogFileSetLogLevelHi(int32_t level);
uint64_t _CN6rt_api20rtApiFormatPrettyU64Hmmm(uint64_t number, uint64_t outBuf, uint64_t outCap);
uint64_t _CN6rt_api26rtApiFormatPrettyOrderInfoHmmmm(uint64_t number, uint64_t unitPtr, uint64_t outBuf, uint64_t outCap);
uint64_t _CN6rt_api30rtApiFormatPrettyOrderMathNanoHmmmm(uint64_t number, uint64_t unitPtr, uint64_t outBuf, uint64_t outCap);

// Command-line args & task-handle slot helpers (`rt_live_api.cj`)
int32_t _CN6rt_api15rtApiCmdArgsSetHim(int32_t argc, uint64_t argv);
uint64_t _CN6rt_api15rtApiCmdArgsGetHv(void);
int32_t _CN6rt_api17rtApiCmdArgsCountHv(void);
uint64_t _CN6rt_api16rtApiCmdArgsFreeHv(void);

uint64_t _CN6rt_api18rtApiTaskSlotGetFnHm(uint64_t slot);
uint64_t _CN6rt_api19rtApiTaskSlotGetArgHm(uint64_t slot);
uint64_t _CN6rt_api23rtApiTaskSlotGetPendingHm(uint64_t slot);
uint64_t _CN6rt_api23rtApiTaskSlotSetPendingHmm(uint64_t slot, uint64_t pendingObj);
uint64_t _CN6rt_api21rtApiTaskSlotCompleteHmm(uint64_t slot, uint64_t resPtr);

} // extern "C"
#endif // CJCJ_SELFHOST_CORE_API

#endif // MRT_CJCJ_CORE_API_BRIDGE_H
