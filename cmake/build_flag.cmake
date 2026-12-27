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

include(utils/flag_utils)

################################################################################
# Set compiler standard
################################################################################

if (CMAKE_C_COMPILER)
    if (PROJECT_C_STANDARD)
        # Setting the C standard version from defined variable
        SetCStandard("${PROJECT_C_STANDARD}")
    elseif (USE_DEFAULT_STANDARD)
        # Setting the default C standard version
        SetCStandard("default")
    endif()
endif()

if (CMAKE_CXX_COMPILER)
    if (PROJECT_CXX_STANDARD)
        # Setting the C++ standard version from defined variable
        SetCxxStandard("${PROJECT_CXX_STANDARD}")
    elseif (USE_DEFAULT_STANDARD)
        # Setting the default C++ standard version
        SetCxxStandard("default")
    endif()
endif()

################################################################################
# Compiler detection
################################################################################

set(_is_gnu FALSE)
if (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(_is_gnu TRUE)
endif()

set(_is_clang FALSE)
if (CMAKE_C_COMPILER_ID MATCHES "Clang" OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(_is_clang TRUE)
endif()

################################################################################
# Build type optimization & debug level flags
################################################################################

# Optimize for binary size and disable assertions
set_flag("-Os -DNDEBUG"     MINSIZEREL)
# Maximum speed optimizations (inlining, vectorization, loop unrolling) and disable assertions
set_flag("-O3 -DNDEBUG"     RELEASE)
# Balanced optimizations with full debug info for production profiling
set_flag("-O2 -DNDEBUG -g3" RELWITHDEBINFO)
# Disable optimizations for accurate step-by-step debugging and include macro definitions (-g3)
set_flag("-O0 -g3"          DEBUG)

################################################################################
# Diagnostics and static compile-time warnings
################################################################################

# Enable standard and extra compiler warnings
set_flag("-Wall -Wextra")
# Force colored compiler diagnostics even when output is piped
try_set_flag(DIAG_COLOR         "-fdiagnostics-color=always")
# Warn whenever a local variable or type declaration shadows another variable or class member
#try_set_flag(W_SHADOW           "-Wshadow")
# Warn when compiler detects paths that dereference a null pointer
try_set_flag(W_NULL_DEREF       "-Wnull-dereference")
# Perform strict format string checks on printf/scanf-like functions
try_set_flag(W_FORMAT2          "-Wformat=2")
# Warn when a class with virtual functions has a non-virtual destructor
try_set_cxx_flag(W_NON_VIRT     "-Wnon-virtual-dtor")
# Warn when a derived class function hides a base class virtual function instead of overriding it
try_set_cxx_flag(W_OVERLOAD_V   "-Woverloaded-virtual")

################################################################################
# Code generation & performance flags
################################################################################

if (_is_gnu OR _is_clang)
    # Generate position-independent code required for shared libraries (.so) and ASLR
    set_flag("-fPIC")
    # Place each function and data item into its own ELF section so the linker can strip unused ones
    set_flag("-ffunction-sections")
    set_flag("-fdata-sections")
    # Allow compiler to assume strict type-aliasing rules for better memory load/store optimizations
    set_flag("-fstrict-aliasing")

    # Avoid PLT indirection when calling external shared library functions (faster calls in Release)
    try_set_flag(NO_PLT "-fno-plt" RELEASE)

    # Preserve frame pointer in Debug/RelWithDebInfo for accurate stack traces in profilers (perf)
    set_flag("-fno-omit-frame-pointer" DEBUG)
    set_flag("-fno-omit-frame-pointer" RELWITHDEBINFO)
    # Emit extended GDB debug symbols when supported
    try_set_flag(GGDB3 "-ggdb3" DEBUG)

    # Discard unused code and data sections at link time to reduce binary size
    try_set_linker_flag(GC_SECTIONS "-Wl,--gc-sections")
    # Optimize ELF symbol hash tables during linking
    try_set_linker_flag(LD_OPT1     "-Wl,-O1")
endif()

################################################################################
# Runtime safety hardening (Debug / RelWithDebInfo only to avoid Release overhead)
################################################################################

# Export all symbols to the dynamic symbol table for readable stack traces in non-Release builds
set_linker_flag("-rdynamic" DEBUG)
set_linker_flag("-rdynamic" RELWITHDEBINFO)
# Insert stack canaries to detect buffer overflows on the stack
try_set_flag(FSTACK_PROTECTOR "-fstack-protector-strong" DEBUG)
try_set_flag(FSTACK_PROTECTOR "-fstack-protector-strong" RELWITHDEBINFO)
# Enable compile-time and runtime buffer overflow checks for standard C memory/string functions
set_flag("-D_FORTIFY_SOURCE=2" RELWITHDEBINFO)
# Mark GOT entries read-only after symbol resolution to prevent GOT overwrite attacks
try_set_linker_flag(RELRO_NOW "-Wl,-z,relro,-z,now" DEBUG)
try_set_linker_flag(RELRO_NOW "-Wl,-z,relro,-z,now" RELWITHDEBINFO)

################################################################################
# Optional feature flags
################################################################################

# Enable aggressive floating-point optimizations (violates strict IEEE 754 compliance)
set_flag_by_opt(USE_FAST_MATH       "-ffast-math")
# Tune code generation and enable all SIMD/ISA instructions supported by the host CPU
set_flag_by_opt(USE_NATIVE_ARCH     "-march=native")
set_flag_by_opt(USE_NATIVE_ARCH     "-mtune=native")

# Enable Link-Time Optimization (LTO) for cross-translation-unit inlining (incompatible with TSan)
if (USE_LTO AND NOT USE_THREAD_SANITIZER)
    if (_is_clang)
        # ThinLTO provides fast parallel LTO builds with full cross-module optimization
        set_flag("-flto=thin")
        set_linker_flag("-flto=thin")
        # Prefer LLVM's lld linker for Clang LTO to avoid GNU ld gold plugin warnings
        try_set_linker_flag(LINKER_LLD "-fuse-ld=lld")
    elseif (_is_gnu)
        # Parallel LTO using GNU Make jobserver
        set_flag("-flto=auto")
        set_linker_flag("-flto=auto")
    endif()
endif()

# Enforce strict ISO C/C++ standard compliance
set_flag_by_opt(USE_PEDANTIC        "-pedantic")
set_flag_by_opt(USE_PEDANTIC        "-pedantic-errors")
# Treat all compiler warnings as fatal errors
set_flag_by_opt(USE_WERROR          "-Werror")

################################################################################
# Linker runtime paths
################################################################################

# Embed build output library directory into RPATH so binaries find project .so files without LD_LIBRARY_PATH
set_linker_flag("-Wl,-rpath=${CMAKE_LIBRARY_OUTPUT_DIRECTORY}")

################################################################################
# Code coverage instrumentation
################################################################################

if (COVERAGE_BUILD)
    # Instrument code with arc profiling and basic-block execution counters for lcov/gcovr
    set_flag("-g -O0 --coverage -fprofile-arcs -ftest-coverage")
    set_linker_flag("-fprofile-arcs -ftest-coverage")
endif()
