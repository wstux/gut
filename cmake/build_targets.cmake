# The MIT License
#
# Copyright (c) 2022 wstux
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
# THE SOFTWARE.

include(utils/target_utils)

################################################################################
# Targets
################################################################################

# Defines a target for building library with all dependencies.
#
# LibTarget(_target_name TYPE
#   HEADERS     <list_of_public_header_files>
#   SOURCES     <list_of_source_files>
#   INCLUDE_DIR <include_directory>     # the directory relative to which the
#                                       # search for includes will be performed
#   LINKER_LANGUAGE     <lang>
#   GENERATE_EXPORT
#   COMPILE_DEFINITIONS <list_of_compile_defs>
#   LIBRARIES   <list_of_libraries>
#   DEPENDS     <list_of_dependencies>
# )
#
# TYPE - target type (MODULE, SHARED, STATIC or INTERFACE).
# GENERATE_EXPORT - flag that hides non-exported symbols by default and defines
#   <TARGET>_STATIC (for STATIC targets) or <TARGET>_EXPORTS (for SHARED targets).
# HEADERS - list of public header files to install (globs all headers if omitted).
# SOURCES
# INCLUDE_DIR - the directory relative to which the search for includes will be
#   performed.
# LINKER_LANGUAGE
# COMPILE_DEFINITIONS
function(LibTarget TARGET_NAME)
    set(_flags_kw   MODULE SHARED STATIC INTERFACE GENERATE_EXPORT)
    set(_values_kw  COMMENT INCLUDE_DIR LINKER_LANGUAGE)
    set(_lists_kw   HEADERS SOURCES LIBRARIES DEPENDS COMPILE_DEFINITIONS)
    _parse_target_args(${TARGET_NAME}
        _flags_kw _values_kw _lists_kw ${ARGN}
    )

    _resolve_include_dir(${TARGET_NAME} _include_dir)

    set(_qualifier PUBLIC)
    if (${TARGET_NAME}_INTERFACE)
        add_library(${TARGET_NAME} INTERFACE)
        set(_qualifier INTERFACE)

        target_include_directories(${TARGET_NAME} INTERFACE ${_include_dir})
        set_target_properties(${TARGET_NAME} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES ${_include_dir})
    elseif (${TARGET_NAME}_SHARED OR ${TARGET_NAME}_STATIC)
        set(LIB_TYPE SHARED)
        if (${TARGET_NAME}_STATIC)
            set(LIB_TYPE STATIC)
        endif()

        add_library(${TARGET_NAME} ${LIB_TYPE}
            ${${TARGET_NAME}_HEADERS} ${${TARGET_NAME}_SOURCES}
        )

        # Configure symbol visibility and export/import macros when requested
        if (${TARGET_NAME}_GENERATE_EXPORT)
            set_target_properties(${TARGET_NAME} PROPERTIES
                CXX_VISIBILITY_PRESET hidden
                VISIBILITY_INLINES_HIDDEN ON
            )

            string(MAKE_C_IDENTIFIER "${TARGET_NAME}" _target_c_id)
            string(TOUPPER "${_target_c_id}" _target_upper)
            if (${TARGET_NAME}_STATIC)
                # Propagate <TARGET>_STATIC to consumers so API macros expand to empty
                target_compile_definitions(${TARGET_NAME} PUBLIC "${_target_upper}_STATIC")
            else()
                # Define <TARGET>_EXPORTS only while building the shared library itself
                target_compile_definitions(${TARGET_NAME} PRIVATE "${_target_upper}_EXPORTS")
            endif()
        endif()

        target_include_directories(${TARGET_NAME} PRIVATE ${_include_dir})
        set_target_properties(${TARGET_NAME} PROPERTIES INCLUDE_DIRECTORIES ${_include_dir})
    else()
        log_error("Unsupported library type")
    endif()

    set(_public_headers "")
    if (${TARGET_NAME}_HEADERS)
        foreach (_hdr IN LISTS ${TARGET_NAME}_HEADERS)
            cmake_path(ABSOLUTE_PATH _hdr BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
            list(APPEND _public_headers "${_hdr}")
        endforeach()
    else()
        file(GLOB_RECURSE _public_headers
            "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
        )
    endif()

    target_include_directories(
        ${TARGET_NAME} ${_qualifier}
            "$<BUILD_INTERFACE:${_include_dir}>"
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    )

    set_property(DIRECTORY PROPERTY ${TARGET_NAME}_INCLUDE_DIR  ${_include_dir})

    _set_target_linker_language(${TARGET_NAME})
    _configure_target(${TARGET_NAME})

    set_target_properties(${TARGET_NAME} PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_ARCHIVE_OUTPUT_DIRECTORY}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}"
    )
    set_target_properties(${TARGET_NAME} PROPERTIES
        OUTPUT_NAME     ${TARGET_NAME}
        PUBLIC_HEADER   "${_public_headers}"
    )
    install(TARGETS ${TARGET_NAME}
        EXPORT ${TARGET_NAME}-targets
        PUBLIC_HEADER DESTINATION   "include/${TARGET_NAME}"
        LIBRARY DESTINATION         "${CMAKE_INSTALL_LIBDIR}"
        ARCHIVE DESTINATION         "${CMAKE_INSTALL_LIBDIR}"
    )
endfunction()

# Defines a target for building execution with all dependencies.
#
# ExecTarget(_target_name
#   SOURCES     <list_of_source_files>
#   LINKER_LANGUAGE     <lang>
#   COMPILE_DEFINITIONS <list_of_compile_defs>
#   LIBRARIES   <list_of_libraries>
#   DEPENDS     <list_of_dependencies>
# )
#
# SOURCES
# LINKER_LANGUAGE
# COMPILE_DEFINITIONS
function(ExecTarget TARGET_NAME)
    set(_flags_kw   )
    set(_values_kw  COMMENT INCLUDE_DIR LINKER_LANGUAGE)
    set(_lists_kw   HEADERS SOURCES LIBRARIES DEPENDS COMPILE_DEFINITIONS)
    _parse_target_args(${TARGET_NAME}
        _flags_kw _values_kw _lists_kw ${ARGN}
    )

    _resolve_include_dir(${TARGET_NAME} _include_dir)

    add_executable(${TARGET_NAME}
        ${${TARGET_NAME}_HEADERS} ${${TARGET_NAME}_SOURCES}
    )

    target_include_directories(${TARGET_NAME} PRIVATE ${_include_dir})

    _set_target_linker_language(${TARGET_NAME})
    _configure_target(${TARGET_NAME})

    set_target_properties(${TARGET_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
    )
endfunction()

# Defines a target for building test execution with all dependencies.
#
# TestTarget(_target_name
#   DISABLE
#   SOURCES     <list_of_source_files>
#   LINKER_LANGUAGE     <lang>
#   COMPILE_DEFINITIONS <list_of_compile_defs>
#   LIBRARIES   <list_of_libraries>
#   DEPENDS     <list_of_dependencies>
# )
#
# DISABLE
# SOURCES
# LINKER_LANGUAGE
# COMPILE_DEFINITIONS
function(TestTarget TARGET_NAME)
    if (NOT BUILD_TESTS)
        return()
    endif()

    set(_flags_kw   DISABLE)
    set(_values_kw  COMMENT INCLUDE_DIR LINKER_LANGUAGE)
    set(_lists_kw   HEADERS SOURCES LIBRARIES DEPENDS COMPILE_DEFINITIONS)
    _parse_target_args(${TARGET_NAME}
        _flags_kw _values_kw _lists_kw ${ARGN}
    )

    _resolve_include_dir(${TARGET_NAME} _include_dir)

    set(_target_dir "${CMAKE_BINARY_DIR}/test")
    set(_enable_autorun true)
    if (${TARGET_NAME}_DISABLE)
        set(_enable_autorun false)
    endif()

    add_executable(${TARGET_NAME}
        ${${TARGET_NAME}_HEADERS} ${${TARGET_NAME}_SOURCES}
    )

    target_include_directories(${TARGET_NAME} PRIVATE ${_include_dir})

    _set_target_linker_language(${TARGET_NAME})
    _configure_target(${TARGET_NAME})

    set_target_properties(${TARGET_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${_target_dir}"
    )

    if (${_enable_autorun})
        add_test(NAME ${TARGET_NAME}
            COMMAND $<TARGET_FILE:${TARGET_NAME}>
        )
    endif()

    CustomTarget(${TARGET_NAME}_run
        COMMAND $<TARGET_FILE:${TARGET_NAME}>
        DEPENDS ${TARGET_NAME}
        VERBATIM
    )
endfunction()
