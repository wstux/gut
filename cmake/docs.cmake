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
# Doxygen
################################################################################

find_package(Doxygen OPTIONAL_COMPONENTS dot)

if (Doxygen_FOUND)
    set(DOXYGEN_HAVE_DOT "NO")
    if (Doxygen_dot_FOUND)
        set(DOXYGEN_HAVE_DOT "YES")
    endif()

    set(_doc_base_dir    "${CMAKE_BINARY_DIR}/__doc")
    set(_doxygen_out_dir "${_doc_base_dir}/doxygen")
    set(_doxyfile_path   "${CMAKE_BINARY_DIR}/Doxyfile")

    # Lazily generate Doxyfile in the root of build directory only when doxygen_doc is requested
    ConfigureFile(doxygen_config "doc/Doxyfile.in" "${_doxyfile_path}"
        "DOXYGEN_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
        "DOXYGEN_OUTPUT_DIRECTORY=${_doc_base_dir}"
        "DOXYGEN_HTML_OUTPUT=doxygen"
        "DOXYGEN_HAVE_DOT=${DOXYGEN_HAVE_DOT}"
    )

    # Clean old output and generate fresh HTML documentation directly in __doc/doxygen/
    CustomTarget(doxygen_doc
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${_doxygen_out_dir}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_doxygen_out_dir}"
        COMMAND ${DOXYGEN_EXECUTABLE} "${_doxyfile_path}"
        DEPENDS doxygen_config
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        COMMENT "Generating Doxygen documentation..."
        VERBATIM
    )
endif()
