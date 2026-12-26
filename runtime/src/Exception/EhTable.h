// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_EH_TABLE_H
#define MRT_EH_TABLE_H

#include <cstddef>

#include "Common/TypeDef.h"

namespace MapleRuntime {
struct ScanResult {
    ScanResult() : typeIndex(0), landingPad(0), isCaught(false) {}

    ScanResult& operator=(const ScanResult& result)
    {
        if (&result == this) {
            return *this;
        }
        typeIndex = result.typeIndex;
        landingPad = result.landingPad;
        isCaught = result.isCaught;
        return *this;
    }

    ScanResult(const ScanResult& result)
    {
        typeIndex = result.typeIndex;
        landingPad = result.landingPad;
        isCaught = result.isCaught;
    }

    uint64_t typeIndex;
    uint64_t landingPad;
    bool isCaught;
};

static_assert(offsetof(ScanResult, typeIndex) == 0, "EH scan type index ABI");
static_assert(offsetof(ScanResult, landingPad) == sizeof(uint64_t), "EH scan landing pad ABI");
static_assert(offsetof(ScanResult, isCaught) == sizeof(uint64_t) * 2, "EH scan caught flag ABI");
static_assert(sizeof(ScanResult) == sizeof(uint64_t) * 3, "EH scan result size ABI");

// language-specific data area
struct EHTable {
    EHTable() = delete;
    EHTable(const uint32_t* pc, const ExceptionWrapper& eWrapper, const uint32_t* startIp, const uint8_t* lsda,
            ScanResult& result);
#ifdef CJCJ_SELFHOST_EH
    ~EHTable() = default;
#else
    explicit EHTable(const uint8_t* lsda) { BuildEHTable(lsda); }

    ~EHTable()
    {
        callSiteTableStart = nullptr;
        callSiteTableEnd = nullptr;
        actionTableStart = nullptr;
        ttypeEncoding = nullptr;
        exceptionTypeStart = nullptr;
    }

    // TType encoding.
    enum class TTypeEncoding {
        ABS_PTR = 0,
        U_DATA_4 = 3,
        INDIR_PC_REL_S_DATA_4 = 155,
        INDIR_PC_REL_S_DATA_8 = 156,
    };

    void BuildEHTable(const uint8_t* lsda);
    void ScanEHTable(const uint32_t* pc, const ExceptionWrapper& eWrapper, const uint32_t* startIp,
                     ScanResult& result) const;
    uint64_t MatchActionTable(uint64_t actionEntryIdx, const ExceptionRef& exceptionRef, uint8_t flag) const;

    static uint64_t ReadULEB128(const uint8_t** data);
#endif
    static bool IsAbnormalEHTable(const uint8_t* lsda)
    {
        return lsda == nullptr;
    }

#ifndef CJCJ_SELFHOST_EH
private:
    static int64_t ReadSLEB128(const uint8_t** data);

    void* ReadAbsPtr(const uint8_t* p) const;
    void* ReadUData4(const uint8_t* p) const;
    void* ReadIndirPcRelSData8(const uint8_t* p) const;
    void* ReadIndirPcRelSData4(const uint8_t* p) const;

    static constexpr uint8_t SHIFT_LENGTH = 0x7;
    static constexpr uint8_t VALUE_MASK = 0x7F;
    static constexpr uint8_t BYTE_MAX_BIT = 0x80;

    const uint8_t* callSiteTableStart{ nullptr };
    const uint8_t* callSiteTableEnd{ nullptr };
    const uint8_t* actionTableStart{ nullptr };
    const uint8_t* ttypeEncoding{ nullptr };
    const uint8_t* exceptionTypeStart{ nullptr };
#endif
};
} // namespace MapleRuntime
#endif // MRT_EH_TABLE_H
