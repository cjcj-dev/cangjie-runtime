// Only this translation unit needs language-level Wasm EH. A cleanup-only
// funclet catches foreign exceptions too and needs no C++ runtime library.
#include "CjWasmCleanup.h"

void cjw_call_with_cleanup(CjwCall call, void* data, CjwCleanup cleanup)
{
    struct Scope {
        CjwCleanup cleanup;
        void* data;
        bool unwinding;
        ~Scope() { cleanup(data, unwinding); }
    } scope{cleanup, data, true};
    call(data);
    scope.unwinding = false;
}
