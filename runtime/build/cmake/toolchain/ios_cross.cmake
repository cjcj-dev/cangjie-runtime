# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

# Shared by the ios_*.cmake toolchain files on a Linux host, where Xcode and xcrun do not exist.
# The including file sets CMAKE_SYSTEM_PROCESSOR, CMAKE_OSX_ARCHITECTURES and IOS_TARGET_TRIPLE.
set(CMAKE_SYSTEM_NAME iOS)
# The triple carries the minimum version; a deployment target would add a second, conflicting one.
set(CMAKE_OSX_DEPLOYMENT_TARGET "" CACHE STRING "Unused: see IOS_TARGET_TRIPLE" FORCE)

if(NOT CMAKE_OSX_SYSROOT)
    set(CMAKE_OSX_SYSROOT "$ENV{SDKROOT}" CACHE PATH "iOS SDK")
endif()
# CMake asks xcrun to resolve SDK names, so accept only an unpacked SDK directory.
if(NOT IS_ABSOLUTE "${CMAKE_OSX_SYSROOT}" OR NOT IS_DIRECTORY "${CMAKE_OSX_SYSROOT}")
    message(FATAL_ERROR "iOS cross-compilation requires CMAKE_OSX_SYSROOT or SDKROOT to be an SDK directory")
endif()

# Cache defaults only, so explicit -DCMAKE_<LANG>_COMPILER paths take precedence.
if(NOT CMAKE_C_COMPILER)
    if(DEFINED ENV{CC})
        set(CMAKE_C_COMPILER "$ENV{CC}" CACHE STRING "iOS C compiler")
    else()
        set(CMAKE_C_COMPILER clang CACHE STRING "iOS C compiler")
    endif()
endif()
if(NOT CMAKE_CXX_COMPILER)
    if(DEFINED ENV{CXX})
        set(CMAKE_CXX_COMPILER "$ENV{CXX}" CACHE STRING "iOS C++ compiler")
    else()
        set(CMAKE_CXX_COMPILER clang++ CACHE STRING "iOS C++ compiler")
    endif()
endif()
foreach(lang C CXX ASM)
    set(CMAKE_${lang}_COMPILER_TARGET "${IOS_TARGET_TRIPLE}")
endforeach()

# Prefer the binutils matching a versioned compiler (clang-19 -> llvm-ar-19), then its own directory.
string(REGEX MATCH "-[0-9]+$" _llvm_suffix "${CMAKE_C_COMPILER}")
find_program(IOS_CLANG_PATH "${CMAKE_C_COMPILER}" NO_CMAKE_FIND_ROOT_PATH)
get_filename_component(_llvm_bin "${IOS_CLANG_PATH}" REALPATH)
get_filename_component(_llvm_bin "${_llvm_bin}" DIRECTORY)
foreach(tool AR:llvm-ar RANLIB:llvm-ranlib STRIP:llvm-strip INSTALL_NAME_TOOL:llvm-install-name-tool)
    string(REPLACE ":" ";" tool "${tool}")
    list(GET tool 0 _variable)
    list(GET tool 1 _name)
    find_program(CMAKE_${_variable} NAMES ${_name}${_llvm_suffix} ${_name} HINTS "${_llvm_bin}"
        NO_CMAKE_FIND_ROOT_PATH REQUIRED)
endforeach()
# Otherwise CMake runs "xcrun --find tapi". The runtime builds no text stubs, so tapi is never used.
set(CMAKE_TAPI tapi CACHE STRING "Unused Apple text stub tool")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
    CMAKE_AR CMAKE_RANLIB CMAKE_STRIP CMAKE_INSTALL_NAME_TOOL)

# Resolve libraries, headers and frameworks in the SDK only, and tools on the host only.
set(CMAKE_FIND_ROOT_PATH "${CMAKE_OSX_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_FIND_FRAMEWORK FIRST)

foreach(kind SHARED MODULE EXE)
    set(CMAKE_${kind}_LINKER_FLAGS_INIT "-fuse-ld=lld")
endforeach()
# Darwin.cmake enables @rpath based on sw_vers, unavailable on Linux. CMake resets the shared library
# flags after reading this file, so the runtime CMakeLists.txt sets those.
set(CMAKE_EXECUTABLE_RUNTIME_C_FLAG "-Wl,-rpath,")
set(CMAKE_EXECUTABLE_RUNTIME_CXX_FLAG "-Wl,-rpath,")
set(CMAKE_INSTALL_NAME_DIR "@rpath")
set(CMAKE_BUILD_WITH_INSTALL_NAME_DIR ON)
