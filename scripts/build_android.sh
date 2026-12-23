#!/bin/bash
# Android platform build configuration script

# Android configuration constants (use variables instead of readonly to avoid redeclaration errors when sourced)
ANDROID_ABI="arm64-v8a"
ANDROID_PLATFORM_VERSION="29"

# Generate the Android project
generate_android_project() {
    local script_dir="$1"
    local build_type="$2"
    local disable_http="$3"
    local disable_test="$4"
    local demo="$5"
    
    print_info "Generating Android Ninja project..."
    
    local output_dir="${script_dir}/cmake/build/${build_type}/Android"
    local ndk_toolchain="${ANDROID_NDK_ROOT}/build/cmake/android.toolchain.cmake"
    local fc_cache="${script_dir}/.fetchcontent_cache/Android"
    
    if [[ ! -f "$ndk_toolchain" ]]; then
        print_error "Android NDK toolchain file not found: $ndk_toolchain"
        exit 1
    fi
    
    local cmake_options=$(build_cmake_options "$disable_http" "$disable_test" false)
    
    cmake -B "$output_dir" -G Ninja \
        -DCMAKE_SYSTEM_NAME=Android \
        -DBUILD_PLATFORM=Android \
        -DCMAKE_TOOLCHAIN_FILE="$ndk_toolchain" \
        -DANDROID_ABI=${ANDROID_ABI} \
        -DCMAKE_BUILD_TYPE="$build_type" \
        -DANDROID_PLATFORM=${ANDROID_PLATFORM_VERSION} \
        -DFETCHCONTENT_BASE_DIR="$fc_cache" \
        $cmake_options
    
    print_success "Android project generated successfully"
    
    if [[ "$demo" == true ]]; then
        local demo_dir="${script_dir}/demo/Android"
        [[ -d "$demo_dir" ]] && { print_info "Opening Android demo project..."; open -a "Android Studio" "$demo_dir"; } \
            || print_warning "Android demo directory not found: $demo_dir"
    else
        local android_src="${script_dir}/src/platform/Android"
        [[ -d "$android_src" ]] && { print_info "Opening Android source project..."; open -a "Android Studio" "$android_src"; }
    fi
}

# Build the AAR (including the C++ libslark.so)
# Driven by Gradle :sdk:assemble<Variant>; C++ is compiled automatically via externalNativeBuild
build_aar() {
    local script_dir="$1"
    local build_type="$2"   # Debug | Release
    local output_dir="$3"   # Optional: AAR copy destination directory
    local clean_build="$4"  # true = clean caches before rebuilding

    local android_dir="${script_dir}/src/platform/Android"
    local gradlew="${android_dir}/gradlew"

    if [[ ! -x "$gradlew" ]]; then
        print_error "Executable gradlew not found: $gradlew"
        exit 1
    fi

    local build_type_lower
    build_type_lower=$(echo "$build_type" | tr '[:upper:]' '[:lower:]')
    local variant
    if [[ "$build_type_lower" == "release" ]]; then
        variant="Release"
    else
        variant="Debug"
    fi

    if [[ "$clean_build" == true ]]; then
        print_info "Cleaning Android build caches..."
        "${gradlew}" -p "${android_dir}" ":sdk:clean" --no-daemon
    fi

    print_info "Building AAR (variant=${variant}); C++ will be compiled in the same run..."
    "${gradlew}" -p "${android_dir}" ":sdk:assemble${variant}" --no-daemon
    print_success "AAR build completed"

    local aar_dir="${script_dir}/build/android/sdk/outputs/aar"
    local aar_file
    local variant_lower
    variant_lower=$(echo "$variant" | tr '[:upper:]' '[:lower:]')
    aar_file=$(find "$aar_dir" -name "*-${variant_lower}.aar" 2>/dev/null | head -1)
    if [[ -z "$aar_file" ]]; then
        aar_file=$(find "$aar_dir" -name "*.aar" 2>/dev/null | head -1)
    fi

    if [[ -n "$aar_file" ]]; then
        print_success "AAR artifact: $aar_file"
        if [[ -n "$output_dir" ]]; then
            mkdir -p "$output_dir"
            cp "$aar_file" "$output_dir/"
            print_success "Copied to: ${output_dir}/$(basename "$aar_file")"
        fi
    else
        print_warning "No AAR artifact found in $aar_dir; check the build log"
    fi
}

# Check dependencies required to generate the CMake Ninja project (needs ninja + ANDROID_NDK_ROOT)
check_android_dependencies() {
    if ! command -v ninja &> /dev/null; then
        print_error "ninja command not found; install Ninja first"
        exit 1
    fi

    if [[ -z "$ANDROID_NDK_ROOT" ]]; then
        print_error "ANDROID_NDK_ROOT environment variable is not set"
        print_error "Please set the Android NDK path, for example:"
        print_error "  export ANDROID_NDK_ROOT=/path/to/android-ndk"
        exit 1
    fi

    print_success "Android dependency check passed"
}

# Check dependencies required to build the AAR (only gradlew is needed; the NDK is managed by Gradle/local.properties)
check_aar_dependencies() {
    local script_dir="$1"
    local android_dir="${script_dir}/src/platform/Android"
    local gradlew="${android_dir}/gradlew"

    if [[ ! -x "$gradlew" ]]; then
        print_error "Executable gradlew not found: $gradlew"
        exit 1
    fi

    print_success "AAR build dependency check passed"
}

# When this script is executed directly
if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
    SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
    source "${SCRIPT_DIR}/scripts/build_utils.sh"
    
    BUILD_TYPE="Debug"
    DISABLE_HTTP=false
    DISABLE_TEST=false
    DEMO=false
    BUILD_AAR=false
    AAR_OUTPUT_DIR=""
    CLEAN_BUILD=false
    
    while [[ $# -gt 0 ]]; do
        case "$1" in
            -t|--type) BUILD_TYPE="$2"; shift 2 ;;
            --disable_http) DISABLE_HTTP=true; shift ;;
            --disable_test) DISABLE_TEST=true; shift ;;
            --demo) DEMO=true; shift ;;
            --aar) BUILD_AAR=true; shift ;;
            --clean-build) CLEAN_BUILD=true; shift ;;
            --aar-output)
                [[ -z "$2" ]] && { print_error "Option $1 requires an argument"; exit 1; }
                AAR_OUTPUT_DIR="$2"; shift 2 ;;
            -h|--help)
                echo "Usage: $(basename "$0") [-t Debug|Release] [--aar] [--aar-output <dir>] [--demo]"
                exit 0 ;;
            *) shift ;;
        esac
    done
    
    if [[ "$BUILD_AAR" == true ]]; then
        check_aar_dependencies "$SCRIPT_DIR"
        build_aar "$SCRIPT_DIR" "$BUILD_TYPE" "$AAR_OUTPUT_DIR" "$CLEAN_BUILD"
    else
        check_android_dependencies
        clean_build_cache "$SCRIPT_DIR" "Android"
        generate_android_project "$SCRIPT_DIR" "$BUILD_TYPE" "$DISABLE_HTTP" "$DISABLE_TEST" "$DEMO"
    fi
fi
