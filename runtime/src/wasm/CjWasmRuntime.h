// Cangjie runtime for wasm32-wasi (WASI preview1), staged subset.
// One shared linear memory per runtime instance. The native runtime (HotSpot-derived ZGC,
// stackmaps, CJThread, signals, mmap) is not part of this build.
#ifndef CJ_WASM_RUNTIME_H
#define CJ_WASM_RUNTIME_H
#include <stddef.h>
#include <stdint.h>

// Object model shared with cjcj codegen for 32-bit pointers.  The wasm ABI
// reserves an eight-byte, naturally aligned object header even though the
// TypeInfo pointer itself is four bytes.  Arrays keep their i64 length after
// that header, so their first component is also eight-byte aligned.
#define CJW_OBJECT_HEADER_SIZE 8u
#define CJW_ARRAY_LENGTH_OFFSET 8u
#define CJW_ARRAY_HEADER_SIZE 16u

// ---- arena / collector boundary ------------------------------------------
// Every managed allocation goes through cjw_alloc: zeroed, 8-byte aligned memory
// from the linear-memory heap of CjWasmHeap.c (mark-sweep, see CjWasmHeap.h).
void* cjw_alloc(size_t size, size_t align);
// A collection request takes effect after cjw_gc_enable (CjWasmHeap.h).
void cjw_collect(void);
size_t cjw_arena_bytes(void);

// ---- process arguments (recorded by CJ_MRT_SetCommandLineArgs) -----------
int cjw_argc(void);
const char** cjw_argv(void);

// ---- unsupported features (fail loudly, distinct exit codes) --------------
_Noreturn void cjw_unsupported(const char* feature, int code);
#define CJW_RC_EXCEPTION 134
#define CJW_RC_UNSUPPORTED 135
#define CJW_RC_PKGINIT 136
#define CJW_RC_TYPEQUERY 137   // runtime generic/interface type queries (M1)
#define CJW_RC_THREADS 138     // blocking on a monitor/condition in a single-threaded instance

// TypeInfo layout as emitted by cjcj for 32-bit pointers (CGTypeInfo.cj, %TypeInfo):
// name@0 kind@4 flag@5 fieldNum@6 size(instance|component)@8 gctib@12 uuid@16
// align@20 typeArgNum@21 inheritNum@22 offsets@24 ... fields@36 super|component@40 mTable@44
#define CJW_TI_KIND_OFFSET 4u
#define CJW_TI_SIZE_OFFSET 8u
#define CJW_TI_SUPER_OFFSET 40u
#define CJW_KIND_CLASS (-128)
#define CJW_KIND_INTERFACE (-127)

typedef struct { uint32_t begin, end; } CjwTableBounds;
enum {
    CJW_METHODINFO, CJW_GLOBAL_INIT, CJW_STRING_POOL_DICT, CJW_STRING_POOL,
    CJW_STACK_MAP, CJW_GCTIB, CJW_GCROOTS, CJW_TYPE_TEMPLATE, CJW_TYPE_INFO,
    CJW_TYPE_FIELDS, CJW_MTABLE, CJW_INNER_EXTENSIONS, CJW_OUTER_EXTENSIONS,
    CJW_STATIC_GI, CJW_GC_FLAGS, CJW_PACKINFO, CJW_REFLECT_GV, CJW_REFLECT_GI,
    CJW_TYPE_EXT, CJW_CFILE_MAX
};
typedef struct {
    uint32_t magic, version, checksum, fileSize, sdkVersion;
    CjwTableBounds tables[CJW_CFILE_MAX];
} CjwMetadataHeader;
extern const CjwMetadataHeader __CJMetadataStart;
void CJ_MRT_CjRuntimeInit(void);
void CJ_MRT_PreInitializePackage(uint32_t header);
void CJ_MCC_WasmRegisterExtensionDefs(void* defs, uint32_t count);
void cjw_reactor_check_ready(void);
unsigned cjw_reactor_state(void);
void _initialize(void);
#endif
