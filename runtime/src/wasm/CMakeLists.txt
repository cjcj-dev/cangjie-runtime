# Standalone build of the Cangjie Wasm runtime (WASI P1 and JS by default, or P2 or P3 only).
#   cmake -G Ninja -S runtime/src/wasm -B <build> \
#     -DCMAKE_C_COMPILER=<cjcj-llvm>/bin/clang -DCMAKE_AR=<cjcj-llvm>/bin/llvm-ar \
#     -DCMAKE_RANLIB=<cjcj-llvm>/bin/llvm-ranlib \
#     -DWASI_SYSROOT=<pinned wasi-sysroot> -DCMAKE_INSTALL_PREFIX=<sdk> \
#     -DCANGJIE_HOME=<sdk v0.0.8+>   # or -DCJW_SELFHOST_HEAP=OFF
cmake_minimum_required(VERSION 3.16)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
project(cangjie_runtime_wasm C)
if(NOT WASI_SYSROOT)
  message(FATAL_ERROR "WASI_SYSROOT (the pinned wasi-sysroot) is required")
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(CJW_THREADS "Build a shared-memory runtime with Wasm atomics" OFF)
option(CJW_WASIP2 "Build the single-threaded WASI Preview 2 runtime" OFF)
option(CJW_WASIP3 "Build the single-threaded WASI Preview 3 Component Model Async runtime" OFF)
include(CMakeDependentOption)
# The single-threaded runtimes (wasm32-wasi, wasm32-js, wasm32-wasip2, wasm32-wasip3) use the
# pure-Cangjie heap in selfhost/ by default. -DCJW_SELFHOST_HEAP=OFF links CjWasmHeap.c instead,
# for A/B comparisons. The shared-memory runtime always links CjWasmHeap.c: the self-hosted heap
# has no locks, so CJW_THREADS=ON forces the option OFF.
cmake_dependent_option(CJW_SELFHOST_HEAP "Use the pure-Cangjie heap in selfhost/ instead of CjWasmHeap.c" ON
  "NOT CJW_THREADS" OFF)
if(CJW_THREADS)
  message(STATUS "CJW_THREADS=ON links CjWasmHeap.c (the self-hosted heap is single-threaded)")
endif()
if(CJW_WASIP3 AND (CJW_THREADS OR CJW_WASIP2))
  message(FATAL_ERROR "CJW_WASIP3 excludes CJW_THREADS and CJW_WASIP2")
endif()
if(CJW_WASIP2)
  if(CJW_THREADS)
    message(FATAL_ERROR "wasm32-wasip2 does not support CJW_THREADS")
  endif()
  set(hosts wasip2)
  set(triple wasm32-wasip2)
  set(asm_sources CjWasmCatchP2.s)
  set(eh_options "SHELL:-mllvm -wasm-enable-eh -mllvm -wasm-use-legacy-eh=false")
elseif(CJW_WASIP3)
  set(hosts wasip3)
  if(EXISTS "${WASI_SYSROOT}/lib/wasm32-wasip3/libc.a")
    set(triple wasm32-unknown-wasip3)
  else()
    # For the wasip3 triple Clang may call libc functions such as __wasm_get_stack_pointer, which the
    # wasip2 libc of wasi-sdk 25 lacks.
    set(triple wasm32-wasip2)
  endif()
  set(asm_sources CjWasmCatchP2.s CjWasmJspiAsmP3.s)
  set(eh_options "SHELL:-mllvm -wasm-enable-eh -mllvm -wasm-use-legacy-eh=false")
else()
  # JS and Preview 1 use the same libc headers and legacy exception encoding.
  set(hosts wasi js)
  set(triple wasm32-wasip1)
  set(asm_sources CjWasmCatch.s CjWasmJspiAsm.s)
  set(eh_options -mllvm -wasm-enable-eh)
endif()
set(heap_source CjWasmHeap.c)
if(CJW_SELFHOST_HEAP)
  # rt_wasm needs no std modules, so this builds before the standard library of the target.
  include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/CjcjSelfhostCjc.cmake)
  cjcj_selfhost_cjc(cjc_command cjc)
  set(heap_source selfhost/CjWasmSelfhostShim.c)
  set(selfhost_cj)
  foreach(name IN ITEMS wasm_heap wasm_roots wasm_gc wasm_runtime)
    list(APPEND selfhost_cj "${CMAKE_CURRENT_SOURCE_DIR}/selfhost/${name}.cj")
  endforeach()
endif()
set(CJW_SOURCES CjWasmRuntime.c ${heap_source} CjstartWasm.c CjWasmReactor.c
    CjWasmThreads.c CjWasmJspi.c CjWasmCleanup.cpp ${asm_sources})
if(NOT CJW_SELFHOST_HEAP)
  list(APPEND CJW_SOURCES CjWasmHandles.c)
endif()
if(CJW_WASIP3)
  list(APPEND CJW_SOURCES CjWasmWasip3.c CjWasmWasip3Channels.c)
endif()
# Use the configured cross Clang driver for the freestanding EH boundary.
set_source_files_properties(CjWasmCleanup.cpp PROPERTIES LANGUAGE C
  COMPILE_OPTIONS "-x;c++;-std=c++17;-fexceptions;-fwasm-exceptions;-ffunction-sections;-fdata-sections")
set_source_files_properties(${asm_sources} PROPERTIES LANGUAGE C COMPILE_OPTIONS "-x;assembler;-Wno-unused-command-line-argument")
foreach(host IN LISTS hosts)
  set(target cangjie-runtime)
  if(host STREQUAL "js")
    set(target cangjie-runtime-js)
  endif()
  add_library(${target} STATIC ${CJW_SOURCES})
  if(CJW_SELFHOST_HEAP)
    # One directory per host: cjc also writes rt_wasm.cjo beside the object.
    set(selfhost_dir "${CMAKE_CURRENT_BINARY_DIR}/selfhost-${host}")
    file(MAKE_DIRECTORY "${selfhost_dir}")
    add_custom_command(OUTPUT "${selfhost_dir}/rt_wasm.o"
      COMMAND ${cjc_command} --target=wasm32-${host} --output-type=staticlib
        ${selfhost_cj} -o "${selfhost_dir}/librt_wasm.a"
      COMMAND "${CMAKE_AR}" x librt_wasm.a rt_wasm.o
      DEPENDS ${selfhost_cj} "${cjc}"
      WORKING_DIRECTORY "${selfhost_dir}" VERBATIM)
    set_source_files_properties("${selfhost_dir}/rt_wasm.o" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    target_sources(${target} PRIVATE "${selfhost_dir}/rt_wasm.o")
    target_compile_definitions(${target} PRIVATE CJW_SELFHOST_HEAP=1)
  endif()
  if(host STREQUAL "js")
    set_target_properties(${target} PROPERTIES OUTPUT_NAME cangjie-runtime
      ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/js")
  endif()
  target_compile_options(${target} PRIVATE --target=${triple} --sysroot=${WASI_SYSROOT}
    -O2 -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections
    -fno-exceptions -mexception-handling ${eh_options})
  if(CJW_THREADS)
    # Clang driver spelling of the LLVM features -mattr=+atomics,+bulk-memory.
    target_compile_options(${target} PRIVATE -matomics -mbulk-memory -pthread)
    target_compile_definitions(${target} PRIVATE CJW_THREADS=1)
  endif()
  if(host STREQUAL "js")
    target_compile_definitions(${target} PRIVATE CJW_JS=1)
  endif()
  if(CJW_WASIP3)
    target_compile_definitions(${target} PRIVATE CJW_WASIP3=1)
  endif()
  install(TARGETS ${target} ARCHIVE DESTINATION runtime/lib/wasm32_${host}_cjnative)
endforeach()
if(NOT CJW_WASIP2 AND NOT CJW_WASIP3)
  # Older SDK drivers still search this directory.
  install(TARGETS cangjie-runtime ARCHIVE DESTINATION runtime/lib/wasi_wasm32_cjnative)
endif()
