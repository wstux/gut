# The MIT License
#
# Copyright (c) 2025 wstux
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

include(custom_targets)

################################################################################
# Cppcheck static analyzer
################################################################################

find_program(CPPCHECK_EXE NAMES cppcheck DOC "cppcheck path")
find_program(CPPCHECK_HTMLREPORT_EXE NAMES cppcheck-htmlreport DOC "cppcheck-htmlreport path")

if (CPPCHECK_EXE)
    set(_cppcheck_is_ci FALSE)
    if (DEFINED ENV{LINT_CPP_ANALYZER_CI} AND NOT "$ENV{LINT_CPP_ANALYZER_CI}" STREQUAL "")
        set(_cppcheck_is_ci TRUE)
    endif()

    set(_cppcheck_dir           "${CMAKE_BINARY_DIR}/__lint/cppcheck")
    set(_cppcheck_suppressions  "${CMAKE_SOURCE_DIR}/lint/cppcheck_suppressions.lint")
    set(_cppcheck_src_dir       "${CMAKE_SOURCE_DIR}/src")
    set(_compile_commands       "${CMAKE_BINARY_DIR}/compile_commands.json")

    set(_cppcheck_build_dir     "${_cppcheck_dir}/build")
    set(_cppcheck_report_dir    "${_cppcheck_dir}/report")

    set(_cppcheck_report_path   "${_cppcheck_dir}/cppcheck_err.xml")
    set(_cppcheck_report_args   --xml)
    if (_cppcheck_is_ci)
        set(_cppcheck_report_path   "${_cppcheck_dir}/cppcheck_err.txt")
        set(_cppcheck_report_args   --template=gcc --error-exitcode=1)
    endif()

    # Check for the existence of the suppression file to prevent cppcheck from
    # crashing if the file has not been created.
    set(_suppression_arg "")
    if (EXISTS "${_cppcheck_suppressions}")
        set(_suppression_arg "--suppressions-list=${_cppcheck_suppressions}")
    endif()

    set(_html_report_cmd "")
    if (CPPCHECK_HTMLREPORT_EXE AND NOT ${_cppcheck_is_ci})
        set(_proj_ver "${${PROJECT_NAME}_MAJOR_VERSION}.${${PROJECT_NAME}_MINOR_VERSION}.${${PROJECT_NAME}_PATCH_LEVEL}.${${PROJECT_NAME}_BUILD_NUMBER}")
        set(_html_report_cmd
            COMMAND ${CPPCHECK_HTMLREPORT_EXE}
                --title "${CMAKE_PROJECT_NAME} ${_proj_ver}"
                --file=${_cppcheck_report_path}
                --report-dir=${_cppcheck_report_dir}
                --source-dir=${CMAKE_SOURCE_DIR}
                --source-encoding=UTF-8
        )
    endif()

    CustomTarget(lint_cppcheck
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_cppcheck_dir}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_cppcheck_build_dir}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_cppcheck_report_dir}"
        COMMAND ${CPPCHECK_EXE}
            --project=${_compile_commands}
            --file-filter=${_cppcheck_src_dir}/*
            --suppress=*:${CMAKE_BINARY_DIR}/*
            --suppress=missingIncludeSystem
            --cppcheck-build-dir=${_cppcheck_build_dir}
            ${_suppression_arg}
            --enable=all
            --inline-suppr
            ${_cppcheck_report_args}
            --output-file=${_cppcheck_report_path}
        ${_html_report_cmd}
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "Running cppcheck static analysis..."
        VERBATIM
    )
endif()

################################################################################
# Clang static analyzer
################################################################################

find_program(SCAN_BUILD_EXE NAMES scan-build DOC "clang static analyzer scan-build path")

if (SCAN_BUILD_EXE)
    set(_clang_analyzer_is_ci FALSE)
    if (DEFINED ENV{LINT_CPP_ANALYZER_CI} AND NOT "$ENV{LINT_CPP_ANALYZER_CI}" STREQUAL "")
        set(_clang_analyzer_is_ci TRUE)
    endif()

    set(_clang_analyzer_dir         "${CMAKE_BINARY_DIR}/__lint/clang_analyzer")
    set(_clang_analyzer_build_dir   "${_clang_analyzer_dir}/build")
    set(_clang_analyzer_report_dir  "${_clang_analyzer_dir}/report")

    set(_clang_analyzer_mode_args   -o "${_clang_analyzer_report_dir}")
    if (_clang_analyzer_is_ci)
        set(_clang_analyzer_mode_args   --status-bugs --no-failure-reports)
    endif()

    set(_clang_analyzer_compilers "")
    find_program(_clang_c_compiler NAMES clang)
    find_program(_clang_cxx_compiler NAMES clang++)
    if (_clang_c_compiler AND _clang_cxx_compiler)
        set(_clang_analyzer_compilers
            --use-cc=${_clang_c_compiler}
            --use-c++=${_clang_cxx_compiler}
        )
    endif()

    CustomTarget(lint_clang_analyzer
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${_clang_analyzer_report_dir}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_clang_analyzer_build_dir}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_clang_analyzer_report_dir}"
        # 1. Configure the build for scan-build so that cmake sets up ccc-analyzer/c++-analyzer.
        COMMAND ${SCAN_BUILD_EXE}
            ${_clang_analyzer_compilers}
            -o "${_clang_analyzer_report_dir}"
            ${CMAKE_COMMAND}
                -S "${CMAKE_SOURCE_DIR}"
                -B "${_clang_analyzer_build_dir}"
                -DCMAKE_BUILD_TYPE=Debug
                -DPROJECT_C_STANDARD=${PROJECT_C_STANDARD}
                -DPROJECT_CXX_STANDARD=${PROJECT_CXX_STANDARD}
        # 2. Build externals with an empty CCC_ANALYZER_ANALYSIS variable. Compilation is performed
        # using clang++, but static analysis for externals is disabled
        COMMAND ${CMAKE_COMMAND} -E env CCC_ANALYZER_ANALYSIS=
            ${CMAKE_COMMAND}
                --build "${_clang_analyzer_build_dir}"
                --target externals
                --parallel
        # 3. Clean only the project targets (the 'clean' target does not remove built externals;
        # however, if FetchContent is affected, we re-prime the externals without performing an analysis)
        COMMAND ${CMAKE_COMMAND}
            --build "${_clang_analyzer_build_dir}"
            --target clean
        COMMAND ${CMAKE_COMMAND} -E env CCC_ANALYZER_ANALYSIS=
            ${CMAKE_COMMAND}
                --build "${_clang_analyzer_build_dir}"
                --target externals
                --parallel
        # 4. Run a full static analysis only for project code
        COMMAND ${SCAN_BUILD_EXE}
            ${_clang_analyzer_compilers}
            ${_clang_analyzer_mode_args}
            ${CMAKE_COMMAND}
                --build "${_clang_analyzer_build_dir}"
                --parallel
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "Running Clang Static Analyzer (scan-build)..."
        VERBATIM
    )
endif()
