################################################################################
# Parallelism configuration
################################################################################

# Detect available CPU cores (defaults to system nproc if not overridden)
export NPROC ?= $(shell (nproc))
# Use NPROC + 1 jobs for parallel builds to keep CPU saturated during I/O waits
export NJOB  ?= $(shell expr '(' $(NPROC) + 1 ')')

# Default goal when make is invoked without arguments
.PHONY: default
default: release/all

################################################################################
# C/C++ standard configuration
################################################################################

# C/C++ standard
STD_FLAGS :=
# Macro to parse language standard from either environment variables (C_STD/CXX_STD)
# or pseudo-flag targets (--stdc_<ver> / --stdcxx_<ver>) passed on the command line.
# Arguments:
#   $(1) - language suffix (c or cxx)
#   $(2) - corresponding CMake cache variable name
#   $(3) - environment variable name to check first
define check_standard
# Extract matching --std<lang>_<ver> token from command-line goals
STD_CMD_$(1) := $$(filter --std$(1)_%,$$(MAKECMDGOALS))
ifneq ($$(STD_CMD_$(1)),)
    # Register the pseudo-flag as a no-op target so Make doesn't complain about unknown rules
    $$(eval $$(STD_CMD_$(1)):;@:)
endif

ifdef $(3)
    # Environment/Make variable takes highest precedence (e.g., make CXX_STD=20)
    STD_FLAGS += -D$(2)=$($(3))
else ifneq ($$(STD_CMD_$(1)),)
    # Strip the prefix to extract the standard version number from the CLI option
    STD_VALUE_$(1) := $$(patsubst --std$(1)_%,%,$$(STD_CMD_$(1)))
    STD_FLAGS += -D$(2)=$$(STD_VALUE_$(1))
else
    # Fall back to the project's default standard defined in CMake
    STD_FLAGS += -D$(2)=default
endif
endef

$(eval $(call check_standard,c,PROJECT_C_STANDARD,C_STD))
$(eval $(call check_standard,cxx,PROJECT_CXX_STANDARD,CXX_STD))

################################################################################
# Build generator selection
################################################################################

CMAKE_GENERATOR_FLAG :=
BUILD_TOOL           := make
BUILD_FILE           := Makefile
BUILD_FLAGS          := -j $(NJOB) --output-sync=target --no-print-directory
BUILD_HELP_FLAGS     := --no-print-directory
# Switch CMake generator to Ninja if --ninja is passed; otherwise keep CMake's default (Makefiles)
ifeq ($(filter --ninja,$(MAKECMDGOALS)),--ninja)
    CMAKE_GENERATOR_FLAG := -G Ninja
    BUILD_TOOL           := ninja
    BUILD_FILE           := build.ninja
    BUILD_FLAGS          := -j $(NJOB)
    BUILD_HELP_FLAGS     :=
    # Hide flag for make
    $(eval --ninja:;@:)
endif
# ifeq ($(filter --ninja,$(MAKECMDGOALS)),--ninja)
#     CMAKE_GENERATOR_FLAG := -G Ninja
#     BUILD_TOOL           := ninja
#     # Hide flag for make
#     $(eval --ninja:;@:)
# endif

################################################################################
# Compiler selection
################################################################################

COMPILER_FLAGS :=
# Switch C/C++ compilers to Clang if --compiler_clang is passed; otherwise keep CMake defaults
ifeq ($(filter --compiler_clang,$(MAKECMDGOALS)),--compiler_clang)
    COMPILER_FLAGS += -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
    # Hide flag for make
    $(eval --compiler_clang:;@:)
endif

################################################################################
# Sanitizers configuration
################################################################################

# Sanitizers
SANITIZER_FLAGS :=
# Macro to convert --sanitizer_<type> CLI flags into CMake ON/OFF options.
# Arguments:
#   $(1) - command-line pseudo-flag (e.g., --sanitizer_addr)
#   $(2) - CMake option name (e.g., USE_ADDR_SANITIZER)
define check_sanitizer
ifeq ($$(filter $(1),$$(MAKECMDGOALS)),$(1))
    SANITIZER_FLAGS += -D$(2)=ON
    # Hide flag for make
    $$(eval $(1):;@:)
else
    SANITIZER_FLAGS += -D$(2)=OFF
endif
endef

$(eval $(call check_sanitizer,--sanitizer_addr,USE_ADDR_SANITIZER))
$(eval $(call check_sanitizer,--sanitizer_leak,USE_LEAK_SANITIZER))
$(eval $(call check_sanitizer,--sanitizer_ub,USE_BEHAVIOR_SANITIZER))
$(eval $(call check_sanitizer,--sanitizer_thread,USE_THREAD_SANITIZER))

################################################################################
# Combined CMake configuration flags
################################################################################

# Building extra flags for cmake
# Always export compile_commands.json for IDEs and static analysis tools (cppcheck, clangd)
CMAKE_EXPORT_COMPILE_COMMANDS_FLAG := -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
CMAKE_EXTRA_FLAGS := $(CMAKE_GENERATOR_FLAG) $(CMAKE_EXPORT_COMPILE_COMMANDS_FLAG) $(COMPILER_FLAGS) $(STD_FLAGS) $(SANITIZER_FLAGS)

################################################################################
# Profile build rules generator
################################################################################

# Base rule template generating targets and forwarding any arbitrary CMake target for a given build profile.
# Arguments:
#   $(1) - profile name (e.g., debug, release, coverage)
define base_rule

# Trigger cmake configuration step if $(BUILD_FILE) does not exist yet
.PHONY: $(1)/configure
$(1)/configure: build_$(1)/$(BUILD_FILE)

# Pattern rule forwarding any <profile>/<target>
$(1)/%: $(1)/configure
	@$(BUILD_TOOL) $(BUILD_FLAGS) -C build_$(1) $$*

# Shorthand <profile> defaults to building <profile>/all
.PHONY: $(1)
$(1): $(1)/all

# Remove the entire build directory for this profile
.PHONY: $(1)/clean
$(1)/clean: check_gitignore
	@rm -rf build_$(1)

# Clean and perform a full rebuild for this profile
.PHONY: $(1)/rebuild
$(1)/rebuild: $(1)/clean $(1)/all

# Print usage instructions and list all available cmake targets for this profile
.PHONY: $(1)/help
$(1)/help: $(1)/configure
	@echo "Usage: make <command> [profile/<target>] [VAR=value ...] [-- <options>]"
	@echo ""
	@echo "Available profiles:"
	@echo "  release           Build with optimizations (Default)"
	@echo "  debug             Build with debug symbols"
	@echo "  coverage          Build with code coverage analysis"
	@echo ""
	@echo "Commands:"
	@echo "  all               Build all targets for profile (the default if no target is provided)"
	@echo "  configure         Generate cmake files for profile"
	@echo "  clean             Remove build directory for profile"
	@echo "  rebuild           Clean and rebuild everything for profile"
	@echo "  test              Build and run tests for profile"
	@echo "  coverage          Build and run coverage analysis and generate report"
	@echo "  help              Display this help message"
	@echo ""
	@echo "Variables:"
	@echo "  C_STD=<ver>       Set C standard version (e.g., 99, 11, 17, 23, default)"
	@echo "  CXX_STD=<ver>     Set C++ standard version (e.g., 14, 17, 20, 23, default)"
	@echo ""
	@echo "Options (passed after '--'):"
	@echo "  --compiler_clang    Use Clang/Clang++ instead of default system compiler"
	@echo "  --ninja             Use Ninja build generator instead of Unix Makefiles"
	@echo "  --stdc_<ver>        Set C standard version (e.g., 99, 11, 17, 23, default)"
	@echo "  --stdcxx_<ver>      Set C++ standard version (e.g., 14, 17, 20, 23, default)"
	@echo "  --sanitizer_addr    Enable AddressSanitizer (ASan) for memory errors"
	@echo "  --sanitizer_leak    Enable LeakSanitizer (LSan) for memory leaks"
	@echo "  --sanitizer_ub      Enable UndefinedBehaviorSanitizer (UBSan)"
	@echo "  --sanitizer_thread  Enable ThreadSanitizer (TSan) for data races"
	@echo ""
	@echo "List of all cmake targets:"
	@$(BUILD_TOOL) $(BUILD_HELP_FLAGS) -C build_$(1) help

# Build the project and execute test suite in parallel with failure logs
.PHONY: $(1)/test
$(1)/test: $(1)/all
	@$(BUILD_TOOL) -j $(NJOB) -C build_$(1) test

# Dynamic import of cmake targets for auto completion.
# Dynamically expose all internal CMake targets as explicit Make rules (<profile>/<target>)
# so shell tab-completion works out of the box once the build directory is configured.
$(if $(wildcard build_$(1)/$(BUILD_FILE)),
    $(eval _RAW_TARGETS := $(shell $(BUILD_TOOL) $(BUILD_HELP_FLAGS) -C build_$(1) help 2>/dev/null | awk '/^\.\.\./ {print $$2} /: phony/ {sub(/:/, "", $$1); print $$1}'))
    $(foreach t,$(_RAW_TARGETS),
        $(if $(filter-out configure clean rebuild help test,$(t)),
            $(eval .PHONY: $(1)/$(t))
            $(eval $(1)/$(t): build_$(1)/$(BUILD_FILE) ; @\$$(BUILD_TOOL) \$$(BUILD_FLAGS) -C build_$(1) $(t))
        )
    )
)
endef

# Common build profile rule
# Arguments:
#   $(1) - build type (debug or release)
define common_rule

build_$(1)/$(BUILD_FILE): check_gitignore
	@mkdir -p $$(@D) && \
	touch $$(@D)/.kdev_ignore && \
	cd $$(@D) && \
	cmake -DCMAKE_BUILD_TYPE="$(1)" $$(CMAKE_EXTRA_FLAGS) ../

$$(eval $$(call base_rule,$(1)))

endef

# Code coverage build profile rule (forces debug build with coverage instrumentation and tests enabled)
# Arguments:
#   $(1) - profile name (coverage)
define coverage_rule

build_$(1)/$(BUILD_FILE): check_gitignore
	@mkdir -p $$(@D) && \
	touch $$(@D)/.kdev_ignore && \
	cd $$(@D) && \
	cmake -DCMAKE_BUILD_TYPE="debug" -DCOVERAGE_BUILD=ON -DBUILD_TESTS=ON $$(CMAKE_EXTRA_FLAGS) ../

$$(eval $$(call base_rule,$(1)))

endef

# Instantiate build profiles
$(eval $(call common_rule,debug))
$(eval $(call common_rule,release))
$(eval $(call coverage_rule,coverage))

################################################################################
# Top-level convenience aliases (default to release profile)
################################################################################

.PHONY: all
all: release/all

.PHONY: clean
clean: release/clean

.PHONY: configure
configure: release/configure

.PHONY: rebuild
rebuild: release/clean release/all

.PHONY: help
help: release/help

.PHONY: coverage
coverage: coverage/all coverage/coverage

################################################################################
# Repository checking
################################################################################

# Ensure build directories and KDevelop project files are ignored by git
.PHONY: check_gitignore
check_gitignore:
	@if [ -f .gitignore ]; then \
		if ! grep -Fxq "build*/" .gitignore; then \
			echo "Updating .gitignore with build and IDE paths..."; \
			(echo "# Build generated"; \
			 echo "build*/"; \
			 echo ".kdev4/"; \
			 echo "*.kdev4"; \
			 echo ""; \
			 cat .gitignore) > .gitignore.tmp && mv .gitignore.tmp .gitignore; \
		fi; \
		if grep -Fxq "Makefile" .gitignore; then \
			echo "Removing Makefile from .gitignore..."; \
			sed -i.tmp '/^Makefile$$/d' .gitignore && rm -f .gitignore.tmp; \
		fi \
	fi

.PHONY: test
test: release/test
