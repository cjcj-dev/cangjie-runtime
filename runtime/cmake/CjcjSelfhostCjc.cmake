# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

# The cjc that compiles pure-Cangjie runtime sources comes from CANGJIE_HOME: -DCANGJIE_HOME=<sdk>,
# or the environment variable of the same name. The SDK must be v0.0.8 or newer (--freestanding).
#   cjcj_selfhost_cjc(<command variable> <cjc path variable>)
# <command variable> receives the command prefix; it carries the libraries cjc loads, so a build
# does not depend on envsetup.sh. Call this only when a self-hosted component is enabled.
function(cjcj_selfhost_cjc command_var path_var)
    if (NOT CANGJIE_HOME)
        set(CANGJIE_HOME "$ENV{CANGJIE_HOME}" CACHE PATH "Cangjie SDK (v0.0.8+) that compiles the self-hosted runtime" FORCE)
    endif()
    if (NOT CANGJIE_HOME)
        message(FATAL_ERROR "CANGJIE_HOME is not set. The self-hosted runtime needs a Cangjie SDK v0.0.8 or newer: "
            "pass -DCANGJIE_HOME=<sdk> or set the environment variable, or turn the self-hosted part off "
            "(-DCJW_SELFHOST_HEAP=OFF for wasm32, -DCJCJ_SELFHOST_RUNTIME=OFF for native)")
    endif()
    set(cjc "${CANGJIE_HOME}/bin/cjc")
    if (NOT EXISTS "${cjc}")
        message(FATAL_ERROR "CANGJIE_HOME='${CANGJIE_HOME}' has no bin/cjc. The self-hosted runtime needs a "
            "Cangjie SDK v0.0.8 or newer")
    endif()
    string(TOLOWER "${CMAKE_HOST_SYSTEM_NAME}" os)
    string(REPLACE "arm64" "aarch64" arch "${CMAKE_HOST_SYSTEM_PROCESSOR}")
    set(library_path "${CANGJIE_HOME}/runtime/lib/${os}_${arch}_cjnative:${CANGJIE_HOME}/tools/lib:${CANGJIE_HOME}/third_party/llvm/lib")
    if (NOT "$ENV{LD_LIBRARY_PATH}" STREQUAL "")
        string(APPEND library_path ":$ENV{LD_LIBRARY_PATH}")
    endif()
    set(${command_var} ${CMAKE_COMMAND} -E env "CANGJIE_HOME=${CANGJIE_HOME}" "LD_LIBRARY_PATH=${library_path}"
        "${cjc}" --freestanding -O2 PARENT_SCOPE)
    set(${path_var} "${cjc}" PARENT_SCOPE)
endfunction()
