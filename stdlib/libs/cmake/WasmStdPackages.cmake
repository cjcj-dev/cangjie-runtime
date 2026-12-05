# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

include(AddAndCombineStaticLib)

# This is the guest build list. Host macro packages come from the native SDK.
set(CANGJIE_WASM_STD_PACKAGES
    std core argopt ast binary collection console convert crypto crypto.cipher crypto.digest
    env interop io math math.numeric overflow random sort sync time unicode
    unittest.common unittest.diff unittest.mock unittest.mock.internal unittest.prop_test
    # Internal dependency of the AST bindings.
    flatbuffers
)
if(TRIPLE STREQUAL "wasm32-wasi")
    list(APPEND CANGJIE_WASM_STD_PACKAGES fs)
endif()

function(add_wasm_std_archive cjc_target package archive)
    if(package STREQUAL "std" OR package STREQUAL "flatbuffers")
        set(name cangjie-${package})
    else()
        set(name cangjie-std-${package})
    endif()

    set(dependencies ${cjc_target} ${archive})
    set(inputs ${archive})
    if(package STREQUAL "core")
        list(APPEND inputs $<TARGET_FILE:cangjie-std-coreFFI> $<TARGET_FILE:boundscheck-static>)
        list(APPEND dependencies cangjie-std-coreFFI boundscheck-static)
    elseif(package STREQUAL "ast")
        get_target_property(ast_ffi AST_SUPPORT CJ_LIB_OUTPUT_FILE)
        get_target_property(flatbuffers cangjie-flatbuffers COMBINED_STATIC_LIB_LOC)
        list(APPEND inputs "${ast_ffi}" "${flatbuffers}")
        list(APPEND dependencies AST_SUPPORT cangjie-flatbuffers "${ast_ffi}" "${flatbuffers}")
    elseif(package STREQUAL "console")
        list(APPEND inputs $<TARGET_OBJECTS:console-wasmFFI-objs>)
        list(APPEND dependencies console-wasmFFI-objs $<TARGET_OBJECTS:console-wasmFFI-objs>)
    elseif(TARGET ${name}FFI)
        list(APPEND inputs $<TARGET_FILE:${name}FFI>)
        list(APPEND dependencies ${name}FFI)
    endif()

    set(output "lib${name}.a")
    add_and_combine_static_lib(
        TARGET ${name}
        OUTPUT_NAME ${output}
        LIBRARIES ${inputs}
        DEPENDS ${dependencies})
    install(FILES "${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}/${output}"
        DESTINATION "lib/${TARGET_TRIPLE_DIRECTORY_PREFIX}_cjnative")
endfunction()
