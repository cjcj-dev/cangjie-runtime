// Linux test observer. Timestamp return from the actual product finalizer
// thread, before unrelated scheduler and process teardown finish.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef void* (*Entry)(void*);
typedef int (*Create)(pthread_t*, const pthread_attr_t*, Entry, void*);

static void* observe(void* arg)
{
    Entry product = (Entry)dlsym(RTLD_DEFAULT, "MRT_ProcessFinalizers");
    void* result = product(arg);
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        fprintf(stderr, "FINALIZER_RETURN_NS %lld\n", (long long)ts.tv_sec * 1000000000 + ts.tv_nsec);
    }
    return result;
}

int pthread_create(pthread_t* thread, const pthread_attr_t* attr, Entry entry, void* arg)
{
    Create create = (Create)dlsym(RTLD_NEXT, "pthread_create");
    Dl_info info;
    if (dladdr((void*)entry, &info) && info.dli_sname && strcmp(info.dli_sname, "MRT_ProcessFinalizers") == 0 &&
        (void*)entry == dlsym(RTLD_DEFAULT, "MRT_ProcessFinalizers")) {
        entry = observe;
    }
    return create(thread, attr, entry, arg);
}
