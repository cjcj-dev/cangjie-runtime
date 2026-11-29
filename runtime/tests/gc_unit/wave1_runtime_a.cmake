# Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
# Licensed under Apache-2.0 with Runtime Library Exception.
#
# Include at configure time with -DCMAKE_PROJECT_CangjieRuntime_INCLUDE=<this file>
# and -DMRT_GC_UNIT_TESTS=ON, then build the normal cj_gc_unit target.
function(add_wave1_runtime_a_tests)
    if(TARGET cj_gc_unit)
        target_sources(cj_gc_unit PRIVATE
            "${CMAKE_SOURCE_DIR}/tests/gc_unit/test_wave1_runtime_a.cpp")
    endif()
endfunction()
cmake_language(DEFER CALL add_wave1_runtime_a_tests)
