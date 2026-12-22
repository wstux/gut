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

function(_get_lcov_version LCOV_EXE MAJOR_RESULT MINOR_RESULT)
    set(${MAJOR_RESULT} 1 PARENT_SCOPE)
    set(${MINOR_RESULT} 0 PARENT_SCOPE)

    execute_process(
        COMMAND ${LCOV_EXE} --version
        OUTPUT_VARIABLE _lcov_version_output
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )

    if(_lcov_version_output MATCHES "version ([0-9]+)\\.([0-9]+)")
        set(${MAJOR_RESULT} ${CMAKE_MATCH_1} PARENT_SCOPE)
        set(${MINOR_RESULT} ${CMAKE_MATCH_2} PARENT_SCOPE)
    endif()
endfunction()

if (COVERAGE_BUILD)
    if(NOT CMAKE_BUILD_TYPE STREQUAL "debug")
        message(FATAL_ERROR "Code coverage supports only debug build")
    endif()

    find_program(GCOV_EXECUTABLE NAMES gcov)
    if (NOT GCOV_EXECUTABLE)
        message(WARNING "gcov not found")
        return()
    endif()
    find_program(LCOV_EXECUTABLE NAMES lcov)
    if (NOT LCOV_EXECUTABLE)
        message(WARNING "lcov not found")
        return()
    endif()
    find_program(GENHTML_EXECUTABLE NAMES genhtml)
    if (NOT GENHTML_EXECUTABLE)
        message(WARNING "genhtml not found")
        return()
    endif()

    _get_lcov_version(${LCOV_EXECUTABLE} _lcov_version_major _lcov_version_minor)

    set(_coverage_dir   "${CMAKE_BINARY_DIR}/__coverage")
    set(_lcov_base      "${_coverage_dir}/lcov_base.info")
    set(_lcov_final_out "${_coverage_dir}/lcov_final.info")
    set(_lcov_run       "${_coverage_dir}/lcov_run.info")
    set(_lcov_total     "${_coverage_dir}/lcov_total.info")
    set(_genhtml_out    "${_coverage_dir}/report")

    # Toggle to quickly enable/disable coverage tool log redirection (set to FALSE
    # for console debugging). Overwrite ('>') is intentional: each step replaces
    # the log, leaving only the output of the failed step.
    set(_cov_log_file)
    if (TRUE)
        set(_cov_log_file   > ${_coverage_dir}/cov_generate.log 2>&1)
    endif()

    file(MAKE_DIRECTORY "${_coverage_dir}")

    set(_lcov_ignore_errors "source")
    set(_lcov_branch_rc     "lcov_branch_coverage=1")
    if(_lcov_version_major GREATER_EQUAL 2)
        set(_lcov_ignore_errors "deprecated,inconsistent,mismatch,negative,source")
        set(_lcov_branch_rc     "branch_coverage=1")
    endif()
    set(_lcov_args  --follow --gcov-tool "${GCOV_EXECUTABLE}" --ignore-errors ${_lcov_ignore_errors} --rc ${_lcov_branch_rc})
    CustomTarget(coverage
        # 1. Cleanup old lcov counters
        COMMAND ${LCOV_EXECUTABLE} ${_lcov_args} --zerocounters
                    --directory "${CMAKE_BINARY_DIR}" ${_cov_log_file}
        # 2. Capture baseline (0% coverage for all compiled files)
        COMMAND ${LCOV_EXECUTABLE} ${_lcov_args} --initial --capture
                    --directory "${CMAKE_BINARY_DIR}"
                    --output-file ${_lcov_base} ${_cov_log_file}
        # 3. Run tests
        COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure #make coverage/test
        # 4. Capture runtime counters after tests
        COMMAND ${LCOV_EXECUTABLE} ${_lcov_args} --capture
                    --directory "${CMAKE_BINARY_DIR}"
                    --output-file ${_lcov_run} ${_cov_log_file}
        # 5. Merge baseline and runtime tracefiles
        COMMAND ${LCOV_EXECUTABLE} ${_lcov_args} --add-tracefile ${_lcov_base}
                    --add-tracefile ${_lcov_run}
                    --output-file ${_lcov_total} ${_cov_log_file}
        # 6. Remove system headers and build directory
        COMMAND ${LCOV_EXECUTABLE} ${_lcov_args} --remove ${_lcov_total}
                    "*/usr/include*" "*${CMAKE_BINARY_DIR}*"
                    --output-file ${_lcov_final_out} ${_cov_log_file}
        # 7. Generating report
        COMMAND ${GENHTML_EXECUTABLE} --branch-coverage --demangle-cpp --legend
                    --show-details --ignore-errors ${_lcov_ignore_errors}
                    --title "${PROJECT_NAME}"
                    --output-directory ${_genhtml_out} ${_lcov_final_out} ${_cov_log_file}
        # 8. Print summary
        COMMAND ${LCOV_EXECUTABLE} --rc ${_lcov_branch_rc} --summary ${_lcov_final_out}
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        COMMENT "Processing code coverage counters and generating report."
    )
endif()
