#!/bin/bash
# Shared function library for build scripts

set -e

# Color definitions
readonly RED='\033[0;31m'
readonly GREEN='\033[0;32m'
readonly YELLOW='\033[1;33m'
readonly BLUE='\033[0;34m'
readonly NC='\033[0m'

# Print functions
print_info() {
    echo -e "${BLUE}[INFO]${NC} $1"
}

print_success() {
    echo -e "${GREEN}[SUCCESS]${NC} $1"
}

print_warning() {
    echo -e "${YELLOW}[WARNING]${NC} $1"
}

print_error() {
    echo -e "${RED}[ERROR]${NC} $1"
}

# Clean build caches
# Usage: clean_build_cache script_dir [platform]
# platform is optional: iOS | Android | local; if omitted, all platforms are cleaned
clean_build_cache() {
    local script_dir="$1"
    local platform="${2:-}"
    print_info "Starting build cache cleanup..."

    local build_types=("debug" "release" "Debug" "Release")

    if [[ -z "$platform" ]]; then
        # Clean all platforms
        for bt in "${build_types[@]}"; do
            local dir="${script_dir}/cmake/build/${bt}"
            if [[ -d "$dir" ]]; then
                print_info "Removing directory: $dir"
                rm -rf "$dir"
            fi
        done
        # Clean Make caches
        if [[ -f "${script_dir}/Makefile" ]]; then
            cd "$script_dir"
            make clean 2>/dev/null || true
        fi
    else
        # Clean only the specified platform subdirectory
        for bt in "${build_types[@]}"; do
            local dir="${script_dir}/cmake/build/${bt}/${platform}"
            if [[ -d "$dir" ]]; then
                print_info "Removing directory: $dir"
                rm -rf "$dir"
            fi
        done
        # Clean the platform's FetchContent cache (to avoid generator conflicts)
        local fc_cache="${script_dir}/.fetchcontent_cache/${platform}"
        if [[ -d "$fc_cache" ]]; then
            print_info "Removing FetchContent cache: $fc_cache"
            rm -rf "$fc_cache"
        fi
    fi

    print_success "Build cache cleanup completed"
}

# Build common cmake options
build_cmake_options() {
    local disable_http="$1"
    local disable_test="$2"
    local disable_core="$3"
    local options=()
    
    [[ "$disable_http" == true ]] && options+=("-DDISABLE_HTTP=ON")
    [[ "$disable_test" == true ]] && options+=("-DDISABLE_TEST=ON")
    [[ "$disable_core" == true ]] && options+=("-DDISABLE_CORE=ON")
    
    echo "${options[@]}"
}

# Check cmake dependency
check_cmake_dependency() {
    if ! command -v cmake &> /dev/null; then
        print_error "cmake command not found; install CMake first"
        exit 1
    fi
}

# Generate the local Makefile project, build it, and run tests
generate_local_project() {
    local script_dir="$1"
    local build_type="$2"
    local disable_http="$3"
    local disable_test="$4"
    local with_core="$5"
    
    # Decide whether to disable the core module based on with_core
    local disable_core="true"
    if [[ "$with_core" == true ]]; then
        disable_core="false"
        print_info "Generating local Makefile project (full build: base + http + core)..."
    else
        print_info "Generating local Makefile project (base + http modules only)..."
    fi
    
    local output_dir="${script_dir}/cmake/build/${build_type}/local"
    local fc_cache="${script_dir}/.fetchcontent_cache/local"
    local cmake_options=$(build_cmake_options "$disable_http" "$disable_test" "$disable_core")

    cmake -S "$script_dir" -B "$output_dir" -G "Unix Makefiles" \
        -DCMAKE_BUILD_TYPE="$build_type" \
        -DFETCHCONTENT_BASE_DIR="$fc_cache" \
        $cmake_options
    
    print_success "Project configured successfully"
    
    # Build the project
    local jobs=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
    print_info "Starting build (jobs: $jobs)..."
    cmake --build "$output_dir" -- -j$jobs
    print_success "Build completed"
    
    # Run tests
    if [[ "$disable_test" != true ]]; then
        run_tests "$output_dir"
    fi
    
    print_info "Build directory: $output_dir"
}

# Run tests
run_tests() {
    local build_dir="$1"
    local ctest_output="${build_dir}/ctest-output.log"
    
    print_info "Running tests..."
    
    cd "$build_dir"
    
    # Check whether any tests exist
    if ! ctest -N 2>/dev/null | grep -q "Total Tests"; then
        print_warning "No test cases found"
        return 0
    fi
    
    # Run tests and capture output
    if ctest --output-on-failure -j$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4) 2>&1 | tee "$ctest_output"; then
        local passed=$(grep -E "^[0-9]+% tests passed" "$ctest_output" 2>/dev/null || echo "tests completed")
        print_success "Tests passed: $passed"
    else
        print_error "Tests failed; see log: $ctest_output"
        return 1
    fi
}
