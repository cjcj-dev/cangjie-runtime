#ifndef CJ_WASM_SYNC_H
#define CJ_WASM_SYNC_H

#include "CjWasmHeap.h"
#include "CjWasmCleanup.h"
#include <stdbool.h>
#include <stdatomic.h>

// The collector reads rootTop only after the owning mutator has acknowledged
// the stop request. The compiler updates the TLS slot directly.
typedef struct CjwExecContext {
    struct CjwExecContext* next;
    CjwRootFrame** rootTop;
    void* inFlightException;
    void* currentThreadObj;
    void* taskRoot;
    struct CjwInitSlot* waitingForInit;
    uint32_t id;
    unsigned activeDepth;
    void* tlab;
    unsigned tlabClass;
} CjwExecContext;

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

// Generated suspending imports use the protected call boundary.
void cjw_jspi_call(CjwCall import, void* arg);
void cjw_trace_suspended(CjwVisitChain chain, CjwVisitRoot root);

uint32_t cjw_handle_acquire(void* object, uint32_t kind);
void* cjw_handle_deref(uint32_t handle, uint32_t kind);
void cjw_handle_release(uint32_t handle, uint32_t kind);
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
void CJ_MCC_FutureInit(void* future);
void CJ_MCC_FutureNotifyAll(void* future);
uint8_t CJ_MCC_FutureIsComplete(const void* future);
void CJ_MCC_FutureWait(void* future, int64_t ns);
#endif
