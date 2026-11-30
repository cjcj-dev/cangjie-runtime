# Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
# This source file is part of the Cangjie project, licensed under Apache-2.0
# with Runtime Library Exception.

# Keep the requested input separate from find_program's cached output. Empty
# input means automatic discovery; relative paths are relative to the directory
# from which CMake is invoked when supplied, then kept as absolute inputs so a
# build-system regeneration from the build directory retains the same meaning.
function(cj_runtime_resolve_compiler_cache output)
    cmake_policy(SET CMP0109 NEW) # find_program must require execute permission.
    set(_input "${CANGJIE_COMPILER_CACHE}")
    get_property(_input_type CACHE CANGJIE_COMPILER_CACHE PROPERTY TYPE)
    # The previous implementation stored find_program's FILEPATH/NOTFOUND here.
    # Retain and validate a legacy path, but migrate NOTFOUND to auto discovery.
    if(_input_type STREQUAL "FILEPATH" AND _input STREQUAL "CANGJIE_COMPILER_CACHE-NOTFOUND")
        set(_input "")
    endif()
    set(CANGJIE_COMPILER_CACHE "${_input}" CACHE STRING
        "Compiler cache name or path (relative to CMake invocation directory); empty searches ccache/sccache" FORCE)

    # Both explicit relative paths and relative/empty PATH directories use
    # the process directory, never CMAKE_CURRENT_SOURCE_DIR or inherited PWD.
    if(NOT _input STREQUAL "" AND NOT IS_ABSOLUTE "${_input}")
        # CMake's source/binary directory variables do not name its invocation
        # directory, and a relative BASE_DIR does not make ABSOLUTE absolute.
        # Read the process directory instead of trusting the inherited PWD.
        if(CMAKE_HOST_WIN32)
            execute_process(COMMAND cmd.exe /d /c cd
                OUTPUT_VARIABLE _cwd RESULT_VARIABLE _cwd_rc)
        else()
            execute_process(COMMAND /bin/pwd -P
                OUTPUT_VARIABLE _cwd RESULT_VARIABLE _cwd_rc)
        endif()
        if(NOT _cwd_rc STREQUAL "0")
            message(FATAL_ERROR "Cannot resolve CANGJIE_COMPILER_CACHE: cannot read CMake invocation directory (${_cwd_rc})")
        endif()
        string(REGEX REPLACE "[\r\n]+$" "" _cwd "${_cwd}")
    endif()

    unset(_cj_cache_program)
    unset(_cj_cache_program CACHE)
    if(_input STREQUAL "")
        find_program(_cj_cache_program NAMES ccache sccache NO_CMAKE_FIND_ROOT_PATH)
    elseif(_input MATCHES ";")
        message(FATAL_ERROR "Invalid CANGJIE_COMPILER_CACHE '${_input}': expected one executable name or path")
    elseif(IS_ABSOLUTE "${_input}" OR _input MATCHES "[/\\\\]")
        set(_path "${_input}")
        if(NOT IS_ABSOLUTE "${_input}")
            get_filename_component(_path "${_input}" ABSOLUTE BASE_DIR "${_cwd}")
            # This is the anchored requested path, not find_program's result.
            set(CANGJIE_COMPILER_CACHE "${_path}" CACHE STRING
                "Compiler cache name or path (relative to CMake invocation directory); empty searches ccache/sccache" FORCE)
        endif()
        get_filename_component(_directory "${_path}" DIRECTORY)
        get_filename_component(_name "${_path}" NAME)
        find_program(_cj_cache_program NAMES "${_name}" PATHS "${_directory}"
            NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    else()
        # PATHS ENV PATH would anchor relative directories to the source tree.
        # Split with the host separator, retain empty entries (cwd), and anchor
        # before handing the ordered list to find_program's executable checks.
        if(CMAKE_HOST_WIN32)
            set(_path_entries "$ENV{PATH}")
        else()
            string(REPLACE ";" "\\;" _path_entries "$ENV{PATH}")
            string(REPLACE ":" ";" _path_entries "${_path_entries}")
        endif()
        set(_search_paths)
        if(_path_entries STREQUAL "")
            list(APPEND _search_paths "${_cwd}")
        endif()
        foreach(_entry IN LISTS _path_entries)
            if(_entry STREQUAL "")
                set(_entry "${_cwd}")
            elseif(NOT IS_ABSOLUTE "${_entry}")
                get_filename_component(_entry "${_entry}" ABSOLUTE BASE_DIR "${_cwd}")
            endif()
            list(APPEND _search_paths "${_entry}")
        endforeach()
        find_program(_cj_cache_program NAMES "${_input}" PATHS ${_search_paths}
            NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    endif()
    set(_resolved "${_cj_cache_program}")
    unset(_cj_cache_program CACHE)
    if(_resolved STREQUAL "_cj_cache_program-NOTFOUND" OR _resolved STREQUAL "")
        if(NOT _input STREQUAL "")
            message(FATAL_ERROR "Invalid CANGJIE_COMPILER_CACHE '${_input}': executable not found or not executable")
        endif()
        set(_resolved "")
    endif()
    set(${output} "${_resolved}" PARENT_SCOPE)
endfunction()
