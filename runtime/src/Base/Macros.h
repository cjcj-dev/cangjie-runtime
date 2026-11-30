// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.


#ifndef MRT_BASE_MACROS_H
#define MRT_BASE_MACROS_H

// An abstraction layer to hide compiler-specific attributes/builtins

#include <cstddef>
#include <unistd.h>

// Macro definitions for attribute
#define ATTR_NO_INLINE __attribute__((noinline))

#define ATTR_PACKED(x) __attribute__((__aligned__(x), __packed__))

#define ATTR_UNUSED __attribute__((__unused__))

#define ATTR_WARN_UNUSED __attribute__((warn_unused_result))

#ifndef MRT_EXPORT
#define MRT_EXPORT __attribute__((visibility("default")))
#endif

// Initial-exec reads %fs/tpidr_el0 + GOT offset instead of calling
// __tls_get_addr, but any initial-exec reference marks the whole module
// DF_STATIC_TLS: glibc then reserves its entire PT_TLS block (1248 B here, not
// just the annotated objects) from the static TLS surplus at dlopen/dlmopen time.
// libcangjie-runtime.so is loaded late (tests/run_readscope_no_unload.mjs,
// readscope_pinned_image_harness.cpp: base dlopen, then dlmopen(LM_ID_NEWLM)),
// and the second copy fails with "cannot allocate memory in static TLS block".
// The shipped product therefore keeps the compiler default model. A product that
// is only ever a DT_NEEDED dependency of the executable may opt in with
// MRT_STARTUP_LOADED_TLS on glibc, whose loader sizes static TLS at startup.
#if defined(MRT_STARTUP_LOADED_TLS) && defined(__linux__) && defined(__GLIBC__) && !defined(__OHOS__) && \
    !defined(__ANDROID__) && (defined(__x86_64__) || defined(__aarch64__))
#define MRT_TLS_INITIAL_EXEC __attribute__((tls_model("initial-exec")))
#else
#define MRT_TLS_INITIAL_EXEC
#endif

#if defined(__APPLE__)
#define ATTR_HOT
#define ATTR_COLD
#else // not __APPLE__
#define ATTR_HOT __attribute__((hot))
#define ATTR_COLD __attribute__((cold))
#endif // __APPLE__

#if defined(MRT_DEBUG) && (MRT_DEBUG == 1)
#define ALWAYS_INLINE
#else
#define ALWAYS_INLINE __attribute__((always_inline))
#endif // MRT_DEBUG

#if defined(__clang__)
#define ATTR_NO_SANITIZE_ADDRESS __attribute__((no_sanitize("address")))
#else
#define ATTR_NO_SANITIZE_ADDRESS
#endif // __clang__

// Macro definitions for builtin
#define BUILTIN_UNREACHABLE __builtin_unreachable

#define LIKELY(exp) (__builtin_expect(static_cast<long>(!!(exp)), 1))

#define UNLIKELY(exp) (__builtin_expect(static_cast<long>(!!(exp)), 0))

// Macro definitions for class operator
#define DISABLE_CLASS_DEFAULT_CONSTRUCTOR(ClassName) ClassName() = delete

#define DISABLE_CLASS_COPY_CONSTRUCTOR(ClassName) ClassName(const ClassName&) = delete

#define DISABLE_CLASS_ASSIGN_OPERATOR(ClassName) ClassName& operator=(const ClassName&) = delete

#define DISABLE_CLASS_IMPLICIT_DESTRUCTION(ClassName) ~ClassName() = delete

#define DISABLE_CLASS_COPY_AND_ASSIGN(ClassName) \
    DISABLE_CLASS_COPY_CONSTRUCTOR(ClassName); \
    DISABLE_CLASS_ASSIGN_OPERATOR(ClassName)

#define DISABLE_CLASS_IMPLICIT_CONSTRUCTORS(ClassName) \
    DISABLE_CLASS_DEFAULT_CONSTRUCTOR(ClassName); \
    DISABLE_CLASS_COPY_CONSTRUCTOR(ClassName); \
    DISABLE_CLASS_ASSIGN_OPERATOR(ClassName)

#define NO_RETURN [[noreturn]]

#ifndef FALLTHROUGH_INTENDED
#define FALLTHROUGH_INTENDED [[clang::fallthrough]]
#endif

#if defined(__LP64__) || defined(_WIN64)
#define POINTER_IS_64BIT
#endif

#endif // MRT_BASE_MACROS_H
