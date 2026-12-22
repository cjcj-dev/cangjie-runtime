# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

set(CMAKE_SYSTEM_NAME Darwin)
set(CMAKE_OSX_DEPLOYMENT_TARGET 12.0)
if(NOT CMAKE_OSX_SYSROOT)
    set(CMAKE_OSX_SYSROOT "$ENV{SDKROOT}" CACHE PATH "macOS SDK")
endif()
if(NOT IS_DIRECTORY "${CMAKE_OSX_SYSROOT}")
    message(FATAL_ERROR "Provide a macOS SDK directory via CMAKE_OSX_SYSROOT or SDKROOT")
endif()

# Cache defaults without replacing explicit -D compiler paths.
if("$ENV{CC}" STREQUAL "")
    set(CMAKE_C_COMPILER clang CACHE STRING "Darwin C compiler")
else()
    set(CMAKE_C_COMPILER "$ENV{CC}" CACHE STRING "Darwin C compiler")
endif()
if("$ENV{CXX}" STREQUAL "")
    set(CMAKE_CXX_COMPILER clang++ CACHE STRING "Darwin C++ compiler")
else()
    set(CMAKE_CXX_COMPILER "$ENV{CXX}" CACHE STRING "Darwin C++ compiler")
endif()
foreach(lang C CXX ASM)
    set(CMAKE_${lang}_COMPILER_TARGET "${CMAKE_OSX_ARCHITECTURES}-apple-macos12.0")
endforeach()

# Prefer matching versioned LLVM tools when the compiler is e.g. clang-19.
string(REGEX MATCH "-[0-9]+$" _llvm_suffix "${CMAKE_C_COMPILER}")
find_program(CMAKE_AR NAMES llvm-ar${_llvm_suffix} llvm-ar REQUIRED)
find_program(CMAKE_RANLIB NAMES llvm-ranlib${_llvm_suffix} llvm-ranlib REQUIRED)
find_program(CMAKE_STRIP NAMES llvm-strip${_llvm_suffix} llvm-strip REQUIRED)
# Some distributions only provide llvm-install-name-tool beside the real llvm-ar.
get_filename_component(_llvm_ar "${CMAKE_AR}" REALPATH)
get_filename_component(_llvm_bin "${_llvm_ar}" DIRECTORY)
find_program(CMAKE_INSTALL_NAME_TOOL NAMES llvm-install-name-tool${_llvm_suffix} llvm-install-name-tool install_name_tool
    HINTS "${_llvm_bin}" REQUIRED)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES CMAKE_AR CMAKE_RANLIB CMAKE_STRIP CMAKE_INSTALL_NAME_TOOL)

set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld -Wl,-rpath,@loader_path")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld -Wl,-rpath,@loader_path/../../runtime/lib/darwin_${CMAKE_SYSTEM_PROCESSOR}_cjnative")
set(CMAKE_INSTALL_NAME_DIR "@rpath")
set(CMAKE_BUILD_WITH_INSTALL_NAME_DIR ON)
