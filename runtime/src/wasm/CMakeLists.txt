# Standalone build of the wasm32-wasi Cangjie runtime archive.
#   cmake -G Ninja -S runtime/src/wasm -B <build> \
#     -DCMAKE_C_COMPILER=<cjcj-llvm>/bin/clang -DCMAKE_AR=<cjcj-llvm>/bin/llvm-ar \
#     -DCMAKE_RANLIB=<cjcj-llvm>/bin/llvm-ranlib \
#     -DWASI_SYSROOT=<pinned wasi-sysroot> -DCMAKE_INSTALL_PREFIX=<sdk>
cmake_minimum_required(VERSION 3.16)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
project(cangjie_runtime_wasm C)
if(NOT WASI_SYSROOT)
  message(FATAL_ERROR "WASI_SYSROOT (the pinned wasi-sysroot) is required")
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(CJW_THREADS "Build a shared-memory runtime with Wasm atomics" OFF)
set(CJW_SOURCES CjWasmRuntime.c CjWasmHeap.c CjstartWasm.c CjWasmReactor.c
    CjWasmThreads.c CjWasmHandles.c CjWasmJspi.c CjWasmCleanup.cpp CjWasmCatch.s CjWasmJspiAsm.s)
# Use the configured cross Clang driver for the freestanding EH boundary.
set_source_files_properties(CjWasmCleanup.cpp PROPERTIES LANGUAGE C
  COMPILE_OPTIONS "-x;c++;-std=c++17;-fexceptions;-fwasm-exceptions")
set_source_files_properties(CjWasmCatch.s CjWasmJspiAsm.s PROPERTIES LANGUAGE C COMPILE_OPTIONS "-x;assembler;-Wno-unused-command-line-argument")
foreach(host wasi js)
  set(target cangjie-runtime)
  if(host STREQUAL "js")
    set(target cangjie-runtime-js)
  endif()
  add_library(${target} STATIC ${CJW_SOURCES})
  if(host STREQUAL "js")
    set_target_properties(${target} PROPERTIES OUTPUT_NAME cangjie-runtime
      ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/js")
  endif()
  # wasm32-wasip1 is the current name of wasm32-wasi. Clang searches <sysroot>/include for both, and
  # nothing is linked here, so sysroots that only provide lib/wasm32-wasi work too.
  target_compile_options(${target} PRIVATE --target=wasm32-wasip1 --sysroot=${WASI_SYSROOT}
    -O2 -std=c11 -Wall -Wextra -Werror -fno-exceptions -mexception-handling -mllvm -wasm-enable-eh)
  if(CJW_THREADS)
    # Clang driver spelling of the LLVM features -mattr=+atomics,+bulk-memory.
    target_compile_options(${target} PRIVATE -matomics -mbulk-memory -pthread)
    target_compile_definitions(${target} PRIVATE CJW_THREADS=1)
  endif()
  if(host STREQUAL "js")
    target_compile_definitions(${target} PRIVATE CJW_JS=1)
  endif()
  install(TARGETS ${target} ARCHIVE DESTINATION runtime/lib/wasm32_${host}_cjnative)
endforeach()
# Older SDK drivers still search this directory.
install(TARGETS cangjie-runtime ARCHIVE DESTINATION runtime/lib/wasi_wasm32_cjnative)
