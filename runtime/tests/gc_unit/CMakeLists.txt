# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.
#
# See https://cangjie-lang.cn/pages/LICENSE for license information.

# GC unit tests — default OFF via MRT_GC_UNIT_TESTS (see runtime/config.cmake).
# U3–U7 link product libcangjie-runtime (live heap fixture); U1/U2 stay header-only.

set(GC_UNIT_SOURCES
    gc_unit_main.cpp
    test_vmthread.cpp
    test_wave1_refill.cpp
    test_wave1_outside.cpp
    test_wave1_mtable.cpp
    gc_worker_fixture.cpp
    gc_cycle_sequence_fixture.cpp
    test_colour_address.cpp
    test_zBitField.cpp
    test_zBitMap.cpp
    test_zRememberedSet.cpp
    test_zList.cpp
    test_zArray.cpp
    test_zIndexDistributor.cpp
    test_zValue.cpp
    test_zUtils.cpp
    test_align.cpp
    test_used_generation.cpp
    test_zstat.cpp
    test_gc_totals.cpp
    test_zstat_heap.cpp
    test_zserviceability.cpp
    test_trustp1_phase1.cpp

    test_defect_regressions.cpp
    test_zLiveMap.cpp
    test_region_age.cpp
    test_unwind_regressions.cpp
    test_return_frame_slot_root.cpp
    test_return_safepoint_regmap.cpp
    test_handshake_filter_queue.cpp
    test_handshake_native_transition.cpp
    test_stackmap_base_capture.cpp
    test_aarch64_frame_layout.cpp
    test_empty_stackmap.cpp
    test_forward_managed_pc.cpp
    test_gcflags_stackmap.cpp
    test_stub_register_roots.cpp
    test_stack_grow_null_base.cpp
    test_gctibzero.cpp
    test_field_iterator.cpp
    test_pinroot.cpp
    test_followedge.cpp
    test_colour_is_checks.cpp
    test_remap_young_roots.cpp
    test_zForwarding.cpp
    test_z_forwarding_table.cpp
    test_forwarding_no_geometry.cpp
    test_young_conc.cpp
    test_alloc_buffer_handoff.cpp
    test_allocation_stall_queue.cpp
    test_allocation_transaction.cpp
    test_worker_origins.cpp
    test_export_root_release.cpp
    test_tlab_usage.cpp
    test_raw_null_allocation.cpp
    test_object_allocator_paths.cpp
    test_shared_small_page.cpp
    test_young_weak.cpp
    test_native_root_current.cpp
    test_concurrency_root_color.cpp
    test_relocation_set_selector.cpp
    test_relocation_request_queue.cpp
    test_barrier_remap_no_relocate.cpp
    test_store_barrier_buffer.cpp
    test_old_to_young_1102.cpp
    test_barrier_old_atomic.cpp
    test_zPageAge.cpp
    test_zPage.cpp
    test_value_root_identity.cpp
    test_zVirtualMemory.cpp
    test_zVirtualMemoryManager.cpp
    test_mapped_cache.cpp
    test_page_retirement.cpp
    test_stay_young.cpp
    test_gc_trigger.cpp
    test_gc_director.cpp
    test_zgc_soft_max_rss.cpp
    test_gc_request_sync.cpp
    test_p05_heuristics.cpp

    test_string_dedup.cpp
    test_concurrent_gc_breakpoints.cpp
    test_runtime_config.cpp
    test_uncommitter.cpp
    test_gc_thread_pool.cpp
    test_zWorkers.cpp
    test_zGeneration.cpp
    test_generation_mark_free.cpp

    test_exempt_unlock.cpp
    test_current_object_ref.cpp
    test_i2_readref.cpp
    test_loadfc.cpp
    test_upstream_demangle.cpp
    test_fnlz_roots.cpp
    test_reference_processor.cpp
    test_mark_stack_entry.cpp
    test_mark_stripe.cpp
    test_mark_port_203_storage.cpp
    test_mark_port_203_entries.cpp
    test_mark_discovery.cpp
    test_mark_termination_1329.cpp
    test_mark_port_203_engine.cpp
    test_exit_detach_mark_end.cpp
    test_native_thread_detach.cpp
    test_finalizer_stw_publication.cpp
    test_barrier_owner_1391.cpp
    test_shutdown_1459.cpp
    test_partial_array.cpp
    test_segmented_array_init.cpp
    test_package_init.cpp
    test_global_gc_requests.cpp
    test_backup_gc_interval_1345.cpp
    test_verify_roots.cpp
    test_p10_roots_iterator.cpp
    test_weak_roots.cpp
    test_sync_native_wait.cpp
    test_verify_fail_close.cpp
    test_verify_phase.cpp
    test_verify_marking_stacks.cpp
    test_colour_census.cpp
    test_payload_clamp.cpp
    test_write_generic.cpp
    test_generic_rw.cpp
    test_arraycopy.cpp
    test_arraycopy_local_null_gctib.cpp
    test_cycle_ref_saferegion.cpp
    test_watermark_iteration.cpp
    test_binding_poll.cpp
    test_spawn_entry_c2r_stub.cpp
    test_thread_smr_reclaim.cpp
    test_typeinfo_arena.cpp
    test_typeinfo_lookup_cache.cpp
    test_extension_data_update.cpp
    test_numa_mempolicy.cpp
    test_local_object_allocator_race.cpp
    test_stack_ptr_map_zero_alloc.cpp
    test_wave2_rt_tail_scale.cpp
    test_macho_funcdesc_lookup.cpp
    test_find_function_by_pc.cpp
    test_stack_object_typeinfo_membership.cpp
    test_securec.cpp
    test_zgc_latency_opt.cpp
)

add_executable(cj_gc_unit ${GC_UNIT_SOURCES})
target_include_directories(cj_gc_unit PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/Loader/BinaryFile
    ${CMAKE_SOURCE_DIR}/src/Heap
    ${CMAKE_SOURCE_DIR}/src/Heap/z/os/linux
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_BINARY_DIR}/src/Heap
    ${CMAKE_BINARY_DIR}/src/Heap/Allocator
)
target_compile_features(cj_gc_unit PRIVATE cxx_std_17)
# The product target disables C++ exceptions globally, while this deliberately
# tiny test runner reports assertion failures with throw/catch.
target_compile_options(cj_gc_unit PRIVATE -fno-rtti -fexceptions -std=gnu++17)
# Keep inline product helpers out of the test ELF's dynamic definition table.
# Product-path tests below resolve their entry points explicitly with dlsym;
# this prevents unrelated fixture TUs from exporting weak inline copies.
target_compile_options(cj_gc_unit PRIVATE -fvisibility-inlines-hidden)
target_link_options(cj_gc_unit PRIVATE -Wl,--exclude-libs,ALL)
# ZStat is always present in the product SO; use it instead of a second implementation.
target_compile_definitions(cj_gc_unit PRIVATE
    MRT_TESTABLE_INTERNALS=1
    MRT_GC_UNIT_TESTS=1)
# Prefer in-tree runtime library when building as part of the product tree.
if (TARGET cangjie-runtime)
    # Link the product SO without inheriting its private implementation archives.
    # HotSpot CompileGtest.gmk:109: internal Copy is an explicit product object.
    add_dependencies(cj_gc_unit cangjie-runtime)
    target_link_libraries(cj_gc_unit PRIVATE
        "$<TARGET_FILE:cangjie-runtime>" pthread dl)
    if(TARGET RuntimeCopy)
        target_sources(cj_gc_unit PRIVATE $<TARGET_OBJECTS:RuntimeCopy>)
    endif()
elseif (DEFINED GCV2_RUNTIME_LIB_DIR)
    if(NOT DEFINED GCV2_RUNTIME_OUTPUT_ROOT)
        set(GCV2_RUNTIME_OUTPUT_ROOT "${GCV2_RUNTIME_LIB_DIR}/../..")
    endif()
    set(_copy_compiler "${CMAKE_CXX_COMPILER} ${CMAKE_CXX_COMPILER_ARG1}")
    if(CMAKE_CXX_COMPILER_TARGET)
        string(APPEND _copy_compiler " --target=${CMAKE_CXX_COMPILER_TARGET}")
    endif()
    execute_process(
        COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/product_test_configuration.py"
            "${CMAKE_SOURCE_DIR}" "${GCV2_RUNTIME_LIB_DIR}" "${GCV2_RUNTIME_OUTPUT_ROOT}"
            --copy-object --compiler "${_copy_compiler}"
        RESULT_VARIABLE _copy_rc OUTPUT_VARIABLE _copy_object
        ERROR_VARIABLE _copy_error OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _copy_rc EQUAL 0)
        message(FATAL_ERROR "${_copy_error}")
    endif()
    if(_copy_object)
        target_sources(cj_gc_unit PRIVATE "${_copy_object}")
    endif()
    target_link_directories(cj_gc_unit PRIVATE ${GCV2_RUNTIME_LIB_DIR})
    target_link_libraries(cj_gc_unit PRIVATE cangjie-runtime)
    set_target_properties(cj_gc_unit PROPERTIES
        BUILD_RPATH "${GCV2_RUNTIME_LIB_DIR}"
        INSTALL_RPATH "${GCV2_RUNTIME_LIB_DIR}")
endif()

add_library(cj_package_init_fixture SHARED package_init_image.cpp)
target_include_directories(cj_package_init_fixture PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/Heap ${CMAKE_SOURCE_DIR}/include)
add_library(cj_package_init_unrelated SHARED package_init_image.cpp)
set_target_properties(cj_package_init_unrelated PROPERTIES OUTPUT_NAME cj_package_init_unrelated)
target_include_directories(cj_package_init_unrelated PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/Heap ${CMAKE_SOURCE_DIR}/include)
add_dependencies(cj_gc_unit cj_package_init_fixture cj_package_init_unrelated)

enable_testing()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND (TARGET cangjie-runtime OR DEFINED GCV2_RUNTIME_LIB_DIR))
    set(_gc_unit_library_dir "${GCV2_RUNTIME_LIB_DIR}")
    if(TARGET cangjie-runtime)
        set(_gc_unit_library_dir "$<TARGET_FILE_DIR:cangjie-runtime>")
    endif()
    # Several cases initialize process-wide GC state. Use the same isolation as the standalone gate.
    add_test(NAME cj_gc_unit COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/run_parallel_tests.sh"
        "$<TARGET_FILE:cj_gc_unit>" --main-only "${CMAKE_CURRENT_BINARY_DIR}/isolated" "${_gc_unit_library_dir}")
else()
    add_test(NAME cj_gc_unit COMMAND cj_gc_unit)
endif()

# Isolated product-path arm for allocation stalls. The aggregate target can be
# blocked by an unrelated suite link failure; this target still binds every
# stall consumer from the same MRT_GC_UNIT_TESTS product SO.
add_executable(cj_gc_allocation_stall_unit
    gc_unit_main.cpp
    gc_cycle_sequence_fixture.cpp
)
target_include_directories(cj_gc_allocation_stall_unit PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/Heap
    ${CMAKE_SOURCE_DIR}/src/Heap/z/os/linux
    ${CMAKE_SOURCE_DIR}/include
)
target_compile_features(cj_gc_allocation_stall_unit PRIVATE cxx_std_17)
target_compile_options(cj_gc_allocation_stall_unit PRIVATE -fno-rtti -fexceptions -std=gnu++17)
target_compile_definitions(cj_gc_allocation_stall_unit PRIVATE MRT_GC_UNIT_TESTS=1 MRT_TESTABLE_INTERNALS=1)
if (TARGET cangjie-runtime)
    target_link_libraries(cj_gc_allocation_stall_unit PRIVATE cangjie-runtime)
elseif (DEFINED GCV2_RUNTIME_LIB_DIR)
    target_link_directories(cj_gc_allocation_stall_unit PRIVATE ${GCV2_RUNTIME_LIB_DIR})
    target_link_libraries(cj_gc_allocation_stall_unit PRIVATE cangjie-runtime)
    set_target_properties(cj_gc_allocation_stall_unit PROPERTIES
        BUILD_RPATH "${GCV2_RUNTIME_LIB_DIR}"
        INSTALL_RPATH "${GCV2_RUNTIME_LIB_DIR}")
endif()
add_test(NAME cj_gc_allocation_stall_unit COMMAND cj_gc_allocation_stall_unit)

# Isolated product-path arm for the cycle-root/saferegion lock order.  The test
# calls both ZCrossVM::ResolveCycleRef and its real root consumer from the
# MRT_GC_UNIT_TESTS product SO; it does not compile either implementation into
# the test executable.
add_executable(cj_gc_cycle_saferegion_unit
    gc_unit_main.cpp
    gc_cycle_sequence_fixture.cpp
    test_cycle_ref_saferegion.cpp
)
target_include_directories(cj_gc_cycle_saferegion_unit PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/Heap
    ${CMAKE_SOURCE_DIR}/src/Heap/z/os/linux
    ${CMAKE_SOURCE_DIR}/include
)
target_compile_features(cj_gc_cycle_saferegion_unit PRIVATE cxx_std_17)
target_compile_options(cj_gc_cycle_saferegion_unit PRIVATE -fno-rtti -fexceptions -std=gnu++17)
target_compile_definitions(cj_gc_cycle_saferegion_unit PRIVATE MRT_GC_UNIT_TESTS=1 MRT_TESTABLE_INTERNALS=1)
if (TARGET cangjie-runtime)
    target_link_libraries(cj_gc_cycle_saferegion_unit PRIVATE cangjie-runtime)
elseif (DEFINED GCV2_RUNTIME_LIB_DIR)
    target_link_directories(cj_gc_cycle_saferegion_unit PRIVATE ${GCV2_RUNTIME_LIB_DIR})
    target_link_libraries(cj_gc_cycle_saferegion_unit PRIVATE cangjie-runtime)
    set_target_properties(cj_gc_cycle_saferegion_unit PROPERTIES
        BUILD_RPATH "${GCV2_RUNTIME_LIB_DIR}"
        INSTALL_RPATH "${GCV2_RUNTIME_LIB_DIR}")
endif()
add_test(NAME cj_gc_cycle_saferegion_unit COMMAND cj_gc_cycle_saferegion_unit)

# Product-link proof for ForwardingTable::ClearEntries.  Keep this in a fresh
# process because ForwardingTable::Initialize is deliberately one-shot and the
# main suite already owns that process-global table.
add_executable(cj_gc_clear_entries_unit
    gc_worker_fixture.cpp
    gc_unit_main.cpp
    gc_cycle_sequence_fixture.cpp
    clear_entries_product_unit.cpp
)
target_include_directories(cj_gc_clear_entries_unit PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/Heap
    ${CMAKE_SOURCE_DIR}/src/Heap/z/os/linux
    ${CMAKE_SOURCE_DIR}/include
)
target_compile_features(cj_gc_clear_entries_unit PRIVATE cxx_std_17)
target_compile_options(cj_gc_clear_entries_unit PRIVATE -fno-rtti -fexceptions)
target_compile_definitions(cj_gc_clear_entries_unit PRIVATE MRT_TESTABLE_INTERNALS=1)
if (MRT_TESTABLE_INTERNALS)
    # This macro describes the linked product shape.  MRT_TESTABLE_INTERNALS on
    # the test target itself only exposes fixture access; the product SO owns
    # the remap receipt endpoints.
    target_compile_definitions(cj_gc_clear_entries_unit PRIVATE
        MRT_PRODUCT_TESTABLE_INTERNALS=1)
endif()
if (TARGET cangjie-runtime)
    target_link_libraries(cj_gc_clear_entries_unit PRIVATE cangjie-runtime)
elseif (DEFINED GCV2_RUNTIME_LIB_DIR)
    target_link_directories(cj_gc_clear_entries_unit PRIVATE ${GCV2_RUNTIME_LIB_DIR})
    target_link_libraries(cj_gc_clear_entries_unit PRIVATE cangjie-runtime)
    set_target_properties(cj_gc_clear_entries_unit PROPERTIES
        BUILD_RPATH "${GCV2_RUNTIME_LIB_DIR}"
        INSTALL_RPATH "${GCV2_RUNTIME_LIB_DIR}")
endif()
add_test(NAME cj_gc_clear_entries_unit COMMAND cj_gc_clear_entries_unit)

add_executable(cj_gc_uncommit_unit
    gc_unit_main.cpp
    gc_worker_fixture.cpp
    gc_cycle_sequence_fixture.cpp
    test_string_dedup.cpp
    test_concurrent_gc_breakpoints.cpp
    test_runtime_config.cpp
    test_uncommitter.cpp
)
target_include_directories(cj_gc_uncommit_unit PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/Heap
    ${CMAKE_SOURCE_DIR}/src/Heap/z/os/linux
    ${CMAKE_SOURCE_DIR}/include
)
target_compile_features(cj_gc_uncommit_unit PRIVATE cxx_std_17)
target_compile_options(cj_gc_uncommit_unit PRIVATE -fno-rtti -fexceptions -std=gnu++17)
target_compile_definitions(cj_gc_uncommit_unit PRIVATE
    MRT_TESTABLE_INTERNALS=1
    MRT_GC_UNIT_TESTS=1)
if (TARGET cangjie-runtime)
    target_link_libraries(cj_gc_uncommit_unit PRIVATE cangjie-runtime)
elseif (DEFINED GCV2_RUNTIME_LIB_DIR)
    target_link_directories(cj_gc_uncommit_unit PRIVATE ${GCV2_RUNTIME_LIB_DIR})
    target_link_libraries(cj_gc_uncommit_unit PRIVATE cangjie-runtime)
    set_target_properties(cj_gc_uncommit_unit PROPERTIES
        BUILD_RPATH "${GCV2_RUNTIME_LIB_DIR}"
        INSTALL_RPATH "${GCV2_RUNTIME_LIB_DIR}")
endif()
add_test(NAME cj_gc_uncommit_unit COMMAND cj_gc_uncommit_unit)

# Standalone other-vm harness regression runner; owns main and needs no runtime SO.
add_executable(cj_gc_other_vm_exit_unit test_other_vm_exit.cpp)
target_compile_features(cj_gc_other_vm_exit_unit PRIVATE cxx_std_17)
target_compile_options(cj_gc_other_vm_exit_unit PRIVATE -fexceptions)
# Do not inherit the runtime tracing archive from the parent directory.
set_property(TARGET cj_gc_other_vm_exit_unit PROPERTY LINK_LIBRARIES pthread)
add_test(NAME cj_gc_other_vm_exit_unit COMMAND cj_gc_other_vm_exit_unit)

# Finite consumer of the unchanged interpreter callback ABI.
add_library(cj_interpreter_root_fixture SHARED interpreter_root_fixture.cpp)
target_include_directories(cj_interpreter_root_fixture PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_SOURCE_DIR}/src)
add_dependencies(cj_gc_unit cj_interpreter_root_fixture)

# The unit tests load these fixtures by path beside the test executable.
set_target_properties(cj_package_init_fixture cj_package_init_unrelated cj_interpreter_root_fixture PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
