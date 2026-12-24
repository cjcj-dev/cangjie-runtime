// Run cleanup on return and on a Wasm or host exception. Cleanup itself must
// return normally. The original exception continues unwinding afterwards.
#ifndef CJ_WASM_CLEANUP_H
#define CJ_WASM_CLEANUP_H
#include <stdbool.h>
typedef void (*CjwCall)(void*);
#ifdef __cplusplus
typedef void (*CjwCleanup)(void*, bool) noexcept;
extern "C"
#else
typedef void (*CjwCleanup)(void*, bool);
#endif
void cjw_call_with_cleanup(CjwCall call, void* data, CjwCleanup cleanup);
// Returns false if `call` threw; the exception stops here (CjWasmCatch.s).
#ifdef __cplusplus
extern "C"
#endif
bool cjw_call_catching(CjwCall call, void* data);
#endif
