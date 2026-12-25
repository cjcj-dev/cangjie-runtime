// wasm32 view of the Cangjie object model and TypeInfo/GCTib metadata, shared
// by the runtime entry points and the collector. Offsets are those emitted by
// cjcj (CGTypeInfo.cj, %TypeInfo) and the Cangjie LLVM for 32-bit targets.
#ifndef CJ_WASM_OBJECT_MODEL_H
#define CJ_WASM_OBJECT_MODEL_H
#include <stdint.h>
#include "CjWasmRuntime.h"

_Static_assert(CJW_OBJECT_HEADER_SIZE == 8 && CJW_ARRAY_LENGTH_OFFSET == 8 &&
    CJW_ARRAY_HEADER_SIZE == 16, "wasm object and array alignment");

#define CJW_TI_FLAG_OFFSET 5u
#define CJW_TI_FIELDNUM_OFFSET 6u        // u16
#define CJW_TI_GCTIB_OFFSET 12u
// Field layout of TypeInfos instantiated at run time (CjWasmRuntime.c CjwTI, filled like
// TypeInfoManager::FillOffsets): u32 offsets[fieldNum] relative to the payload, TypeInfo* fields[fieldNum],
// and the TypeTemplate they come from.
#define CJW_TI_OFFSETS_OFFSET 24u
#define CJW_TI_SOURCE_GENERIC_OFFSET 28u   // the finalizer itself when typeArgNum is 0
#define CJW_TI_TYPEARGNUM_OFFSET 21u
#define CJW_TT_FINALIZER_OFFSET 20u
#define CJW_TI_FIELDS_OFFSET 36u
#define CJW_FLAG_HAS_REF_FIELD_BIT 0x1u   // runtime/src/ObjectModel/Flags.h:58
#define CJW_FLAG_HAS_FINALIZER_BIT 0x2u

// TypeKind (runtime/src/ObjectModel/Flags.h:17-50); every negative kind is a reference.
#define CJW_KIND_RAWARRAY (-126)
#define CJW_KIND_WEAKREF (-123)
#define CJW_KIND_GENERIC_TI (-1)
#define CJW_KIND_GENERIC_CUSTOM (-2)
#define CJW_KIND_NOTHING 0
#define CJW_KIND_UNIT 1
#define CJW_KIND_VARRAY 20
#define CJW_KIND_TUPLE 21
#define CJW_KIND_STRUCT 22
#define CJW_KIND_ENUM 23

// GCTib on 32-bit targets is always a pointer to { u32 nBytes; u8 bits[nBytes]; }
// (Cangjie LLVM lib/IR/CJStructTypeGCInfo.cpp:152-212: the inline 64-bit word form is
// only used when !isArch32Bit()). Bit i (LSB first within each byte) marks the
// reference slot at byte offset 4*i of the traced region: the payload after the
// eight-byte header for objects, each element for struct arrays.
typedef struct {
    uint32_t nBytes;
    uint8_t bits[];
} CjwGCTib;
#define CJW_GCTIB_SLOT_BYTES 4u

static inline const uint8_t* cjw_obj_ti(const void* obj) { return *(const uint8_t* const*)obj; }
static inline int8_t cjw_ti_kind(const uint8_t* ti) { return *(const int8_t*)(ti + CJW_TI_KIND_OFFSET); }
static inline uint8_t cjw_ti_flag(const uint8_t* ti) { return *(ti + CJW_TI_FLAG_OFFSET); }
static inline uint32_t cjw_ti_size(const uint8_t* ti) { return *(const uint32_t*)(ti + CJW_TI_SIZE_OFFSET); }
static inline const CjwGCTib* cjw_ti_gctib(const uint8_t* ti) { return *(const CjwGCTib* const*)(ti + CJW_TI_GCTIB_OFFSET); }
// super for classes, component for RawArray/VArray TypeInfos.
static inline const uint8_t* cjw_ti_super(const uint8_t* ti) { return *(const uint8_t* const*)(ti + CJW_TI_SUPER_OFFSET); }
static inline int cjw_kind_is_ref(int8_t kind) { return kind < 0; }
static inline int cjw_kind_is_struct(int8_t kind)
{
    return kind == CJW_KIND_STRUCT || kind == CJW_KIND_TUPLE || kind == CJW_KIND_ENUM;
}
// Element width of a RawArray TypeInfo (MArray::GetElementSize): pointer width for reference
// components (negative kinds), otherwise the component TypeInfo's own instance size.
static inline size_t cjw_array_elem_bytes(const void* arrayInfo)
{
    const uint8_t* component = cjw_ti_super((const uint8_t*)arrayInfo);
    if (__builtin_expect(component == NULL, 0)) {
        cjw_unsupported("array TypeInfo without a component TypeInfo", CJW_RC_TYPEQUERY);
    }
    return cjw_ti_kind(component) < 0 ? sizeof(void*) : cjw_ti_size(component);
}
#endif
