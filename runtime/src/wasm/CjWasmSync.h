#ifndef CJ_WASM_SYNC_H
#define CJ_WASM_SYNC_H

#include "CjWasmHeap.h"
#include "CjWasmCleanup.h"
#include <stdbool.h>
#include <stdatomic.h>

#define CJW_NCLASSES 29u

// One owner per small block. No two cursors write the same bitmap word.
typedef struct {
    struct CjwBlock* block;
    uint64_t* bits;
    uintptr_t base;
    uint32_t word;
    uint64_t* wordPtr;
    uint64_t wordMask;
    uintptr_t wordBase;
    uint64_t freeCache;
    bool fresh;
} CjwAllocCursor;

// The collector reads rootTop only after the owning mutator has acknowledged
// the stop request. The compiler updates the TLS slot directly.
typedef struct CjwExecContext {
    struct CjwExecContext* next;
    CjwRootFrame** rootTop;
    CjwRootFrame* parkedTop; // replaces the TLS slot while another JSPI stack is running
    unsigned parkedDepth;
    void* inFlightException;
    void* currentThreadObj;
    void* taskRoot;
    struct CjwInitSlot* waitingForInit;
    uint32_t id;
    char name[32]; // CJTHREAD_NAME_SIZE, including the terminator
    unsigned activeDepth;
#ifdef CJW_WASIP3
    bool carrier; // stack under a managed thread, not a thread of its own
#endif
#ifdef __wasm_atomics__
    CjwAllocCursor tlab[CJW_NCLASSES];
    size_t pendingBytes;
#endif
} CjwExecContext;

// std.core.ThreadSnapshotInfo returned indirectly on wasm32.
typedef struct {
    void* name;
    int64_t id;
    void* stackTrace;
    int64_t state;
} CjwThreadSnapshot;

void* CJ_MRT_GetCurrentCJThread(void);
void CJ_MRT_SetCJThreadName(void* handle, const uint8_t* name, size_t len);
int64_t CJ_MRT_GetCJThreadState(void* handle);
CjwThreadSnapshot CJ_MCC_GetCurrentThreadSnapshot(const void* stackArray, const void* charArray);
void* CJ_MCC_GetAllThreadSnapshot(const void* snapshotArray, const void* stackArray, const void* charArray);
void CJ_MCC_ExclusiveScope(void* execute, void* closure);
bool cjw_in_exclusive_scope(void);

CjwExecContext* cjw_context(void);
CjwExecContext* cjw_host_context(void);
// Foreign pthreads detach before their TLS is destroyed. The spawn trampoline
// attaches and detaches managed workers automatically.
void cjw_thread_detach(void);
void cjw_safepoint(void);
// Host export glue parks on returning to an idle host and resumes before
// touching managed state. A parked context still contributes its root chain.
void cjw_park(void);
unsigned cjw_park_activity(void);
void cjw_restore_activity(unsigned depth);
void cjw_resume(void);
bool cjw_wait_word(_Atomic uint32_t* word, uint32_t expected, int64_t ns);
void cjw_notify_word(_Atomic uint32_t* word, int count);
void cjw_world_stop(void);
void cjw_world_resume(void);
void cjw_heap_lock(void);
void cjw_heap_unlock(void);
bool cjw_heap_locked(void);   // by the calling thread
void cjw_tlab_return(CjwExecContext* context);

#if defined(__wasm_atomics__)
static inline void cjw_unlock_scope(int* unused) { (void)unused; cjw_heap_unlock(); }
#define CJW_HEAP_GUARD() int guard __attribute__((cleanup(cjw_unlock_scope), unused)) = (cjw_heap_lock(), 0)
#else
#define CJW_HEAP_GUARD() ((void)0)
#endif

typedef void (*CjwVisitChain)(CjwRootFrame* top);
typedef void (*CjwVisitRoot)(void* value, const void* slot);
void cjw_trace_contexts(CjwVisitChain chain, CjwVisitRoot root);
void cjw_thread_counts(size_t* total, size_t* blocked);

// JSPI export and import ABI: see JSPI.md. Both outer stubs must be frameless.
typedef struct CjwJspiFiber CjwJspiFiber;
typedef void (*CjwJspiBody)(CjwJspiFiber* owner, void* arg);
void cjw_jspi_entry(CjwJspiBody body, void* arg);
void cjw_reactor_fiber_call(CjwJspiFiber* owner, CjwCall call, void* arg);
void cjw_jspi_fiber_call(CjwJspiFiber* owner, CjwCall import, void* arg);
// Legacy thread stack only. Never infer ownership from the current stack.
void cjw_jspi_call(CjwCall import, void* arg);
uintptr_t cjw_jspi_stack_limit(void);
// Internal: caller holds the heap lock across the registry and TLS handoff.
CjwExecContext* cjw_switch_context(CjwExecContext* next, bool finishing);
// Extra roots only for calls sharing the original host stack.
void cjw_trace_suspended(CjwVisitChain chain, CjwVisitRoot root);
CjwRootFrame** cjw_enter_host(CjwRootFrame** ownerTop);
void cjw_leave_host(CjwExecContext* owner, CjwRootFrame** hostTop);
void cjw_diag(const char* fmt, ...);

uint32_t cjw_handle_acquire(void* object, uint32_t kind);
void* cjw_handle_deref(uint32_t handle, uint32_t kind);
void cjw_handle_release(uint32_t handle, uint32_t kind);
uint64_t CJ_MCC_CreateExportHandle(void* obj);
void* CJ_MCC_GetExportedRef(uint64_t handle);
void CJ_MCC_RemoveExportedRef(uint64_t handle);
void CJ_MCC_CrossAccessBarrier(uint64_t handle);
void cjw_handles_dispose(void);
void cjw_trace_handles(CjwVisitRoot root);

// Advance at most one queued task on the non-threaded host. Future.tryGet
// only observes completion and never executes a task.
bool cjw_sched_drain_one(void);
void* CJ_MCC_NewCJThread(void* execute, void* future, void* scheduler);
void* CJ_MCC_NewCJThreadNoReturn(void* execute, void* closure, void* scheduler, void* typeInfo);
int32_t CJ_MCC_MutexInit(void* mutex);
void CJ_MCC_MutexLock(void* mutex);
void CJ_MCC_MutexUnlock(void* mutex);
bool CJ_MCC_MutexTryLock(void* mutex);
bool CJ_MCC_MutexCheckStatus(const void* mutex);
int32_t CJ_MCC_WaitQueueForMonitorInit(void* monitor);
uint8_t CJ_MCC_MonitorWait(void* monitor, int64_t ns);
void CJ_MCC_MonitorNotify(void* monitor);
void CJ_MCC_MonitorNotifyAll(void* monitor);
int32_t CJ_MCC_WaitQueueInit(void* queue);
uint8_t CJ_MCC_MultiConditionMonitorWait(void* monitor, void* queue, int64_t ns);
void CJ_MCC_MultiConditionMonitorNotify(void* monitor, void* queue);
void CJ_MCC_MultiConditionMonitorNotifyAll(void* monitor, void* queue);
void CJ_MCC_FutureInit(void* future);
void CJ_MCC_FutureNotifyAll(void* future);
uint8_t CJ_MCC_FutureIsComplete(const void* future);
void CJ_MCC_FutureWait(void* future, int64_t ns);
#endif
