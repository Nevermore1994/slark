#!/bin/bash
# iOS platform build configuration script

# iOS configuration constants (use variables instead of readonly to avoid redeclaration errors when sourced)
IOS_DEPLOYMENT_TARGET="16.5"
IOS_PLATFORM="OS64"
IOS_ENABLE_BITCODE="FALSE"

# Generate the iOS project
generate_ios_project() {
    local script_dir="$1"
    local build_type="$2"
    local disable_http="$3"
    local disable_test="$4"
    local demo="$5"
    
    print_info "Generating iOS Xcode project..."
    
    local output_dir="${script_dir}/cmake/build/${build_type}/iOS"
    local toolchain_file="${script_dir}/ios.toolchain.cmake"
    local fc_cache="${script_dir}/.fetchcontent_cache/iOS"
    
    if [[ ! -f "$toolchain_file" ]]; then
        print_error "iOS toolchain file not found: $toolchain_file"
        exit 1
    fi
    
    # iOS cannot run executables; force tests off
    local cmake_options=$(build_cmake_options "$disable_http" true false)
    
    cmake -B "$output_dir" -G Xcode \
        -DCMAKE_TOOLCHAIN_FILE="$toolchain_file" \
        -DBUILD_PLATFORM=iOS \
        -DPLATFORM=${IOS_PLATFORM} \
        -DENABLE_BITCODE=${IOS_ENABLE_BITCODE} \
        -DDEPLOYMENT_TARGET=${IOS_DEPLOYMENT_TARGET} \
        -DCMAKE_BUILD_TYPE="$build_type" \
        -DFETCHCONTENT_BASE_DIR="$fc_cache" \
        $cmake_options
    
    print_success "iOS project generated successfully"
    
    if [[ "$demo" == true ]]; then
        handle_ios_demo "$script_dir"
    else
        print_success "iOS project generated: ${output_dir}/slark.xcodeproj"
    fi
}

# Handle the iOS demo
handle_ios_demo() {
    local script_dir="$1"
    print_info "Installing iOS demo dependencies..."
    
    local demo_dir="${script_dir}/demo/iOS/demo"
    [[ ! -d "$demo_dir" ]] && { print_warning "iOS demo directory not found: $demo_dir"; return; }
    
    cd "$demo_dir"
    if command -v pod &> /dev/null; then
        pod install --repo-update && print_success "CocoaPods dependencies installed successfully" && open demo.xcworkspace \
            || print_warning "CocoaPods installation failed; please run it manually"
    else
        print_warning "pod command not found; please install CocoaPods dependencies manually"
    fi
}

# Check iOS dependencies
check_ios_dependencies() {
    if ! command -v xcodebuild &> /dev/null; then
        print_error "xcodebuild command not found; run this script on macOS"
        exit 1
    fi
    print_success "iOS dependency check passed"
}

# Check dependencies required to build the framework
check_framework_dependencies() {
    if ! command -v xcodebuild &> /dev/null; then
        print_error "xcodebuild command not found; run this script on macOS"
        exit 1
    fi
    print_success "iOS framework build dependency check passed"
}

# Build the framework (similar to Android's --aar)
build_framework() {
    local script_dir="$1"
    local build_type="$2"   # Debug | Release
    local output_dir="$3"   # Optional: framework copy destination directory
    local clean_build="$4"  # true = clean caches before rebuilding

    print_info "Building iOS framework (${build_type})..."

    local proj_dir="${script_dir}/cmake/build/${build_type}/iOS"
    local framework_name="slark.framework"
    local framework_path="${proj_dir}/${build_type}-iphoneos/${framework_name}"

    if [[ "$clean_build" == true ]]; then
        print_info "Cleaning iOS build caches: ${proj_dir}"
        rm -rf "${proj_dir}"
    fi

    # =========================================================================
    # Step 1: Pre-build OpenSSL for multiple architectures
    # =========================================================================
    if [[ "$ENABLE_HTTPS" == "ON" ]]; then
        print_info "Pre-building OpenSSL for multiple architectures..."
        build_openssl_multi_arch "$script_dir" "$build_type"
    fi

    # =========================================================================
    # Step 2: Generate the Xcode project (using the pre-built OpenSSL)
    # =========================================================================
    # Re-run cmake configure every time; cmake is idempotent and regenerates only on changes
    print_info "Generating Xcode project..."
    generate_ios_project "$script_dir" "$build_type" false true false

    # Get the available developer certificate / signing team ID
    local code_sign_identity=""
    local development_team=""
    
    # Try reading from environment variables
    if [[ -n "$IOS_CODE_SIGN_IDENTITY" ]]; then
        code_sign_identity="CODE_SIGN_IDENTITY='${IOS_CODE_SIGN_IDENTITY}'"
    fi
    
    if [[ -n "$IOS_DEVELOPMENT_TEAM" ]]; then
        development_team="DEVELOPMENT_TEAM='${IOS_DEVELOPMENT_TEAM}'"
    fi

    # Build the device version (only the slark target, skipping ZERO_CHECK)
    print_info "Building device version (iphoneos)..."
    local openssl_iphoneos="${proj_dir}/deps/openssl/iphoneos"
    xcodebuild build \
        -project "${proj_dir}/slark.xcodeproj" \
        -target slark \
        -configuration "${build_type}" \
        -sdk iphoneos \
        -arch arm64 \
        ${code_sign_identity} \
        ${development_team} \
        CODE_SIGNING_REQUIRED=NO \
        CODE_SIGNING_ALLOWED=NO \
        ONLY_ACTIVE_ARCH=NO \
        SUPPORTED_PLATFORMS=iphoneos \
        WARNING_CFLAGS="-Wno-old-style-cast" \
        HEADER_SEARCH_PATHS="\$(inherited) ${openssl_iphoneos}/include" \
        LIBRARY_SEARCH_PATHS="\$(inherited) ${openssl_iphoneos}/lib"

    # Build the simulator version (only the slark target, skipping ZERO_CHECK)
    print_info "Building simulator version (iphonesimulator)..."
    local openssl_simulator="${proj_dir}/deps/openssl/iphonesimulator"
    xcodebuild build \
        -project "${proj_dir}/slark.xcodeproj" \
        -target slark \
        -configuration "${build_type}" \
        -sdk iphonesimulator \
        -arch arm64 \
        -arch x86_64 \
        ${code_sign_identity} \
        ${development_team} \
        CODE_SIGNING_REQUIRED=NO \
        CODE_SIGNING_ALLOWED=NO \
        ONLY_ACTIVE_ARCH=NO \
        SUPPORTED_PLATFORMS=iphonesimulator \
        SUPPORTED_DEVICE_FAMILIES="1 2" \
        WARNING_CFLAGS="-Wno-old-style-cast" \
        HEADER_SEARCH_PATHS="\$(inherited) ${openssl_simulator}/include" \
        LIBRARY_SEARCH_PATHS="\$(inherited) ${openssl_simulator}/lib"

    # Create the XCFramework
    local xcframework_output="${proj_dir}/${build_type}/${framework_name%.*}.xcframework"
    rm -rf "${xcframework_output}"

    local iphoneos_framework="${proj_dir}/${build_type}-iphoneos/${framework_name}"
    local simulator_framework="${proj_dir}/${build_type}-iphonesimulator/${framework_name}"

    if [[ ! -d "$iphoneos_framework" ]]; then
        print_error "Device framework not found: $iphoneos_framework"
        exit 1
    fi

    if [[ ! -d "$simulator_framework" ]]; then
        print_error "Simulator framework not found: $simulator_framework"
        exit 1
    fi

    print_info "Creating XCFramework..."
    xcodebuild -create-xcframework \
        -framework "$iphoneos_framework" \
        -framework "$simulator_framework" \
        -output "${xcframework_output}"

    print_success "XCFramework created: ${xcframework_output}"

    # Copy to the destination directory
    if [[ -n "$output_dir" ]]; then
        mkdir -p "$output_dir"
        cp -R "${xcframework_output}" "$output_dir/"
        print_success "Copied to: ${output_dir}/$(basename "${xcframework_output}")"
    fi

    # Also copy the individual frameworks (useful when only the device version is needed)
    if [[ -n "$output_dir" ]]; then
        mkdir -p "${output_dir}/iphoneos"
        mkdir -p "${output_dir}/iphonesimulator"
        cp -R "$iphoneos_framework" "${output_dir}/iphoneos/"
        cp -R "$simulator_framework" "${output_dir}/iphonesimulator/"
        print_success "Device framework copied to: ${output_dir}/iphoneos/"
        print_success "Simulator framework copied to: ${output_dir}/iphonesimulator/"
    fi
}

# Build OpenSSL for multiple architectures (device + simulator)
# Device arm64 and simulator arm64 share the same architecture name but are binary-incompatible,
# so the device (arm64) and simulator (x86_64 + arm64 fat) builds are done separately,
# and the two simulator architectures are finally merged into a fat library with lipo
build_openssl_multi_arch() {
    local script_dir="$1"
    local build_type="$2"
    
    local openssl_version="3.0.13"
    local openssl_src_dir="${script_dir}/.fetchcontent_cache/openssl/openssl-${openssl_version}"
    local openssl_base_dir="${script_dir}/cmake/build/${build_type}/iOS/deps/openssl"
    
    # Check whether the final merged fat library already exists
    if [[ -f "${openssl_base_dir}/iphoneos/lib/libssl.a" && \
          -f "${openssl_base_dir}/iphonesimulator/lib/libssl.a" ]]; then
        print_success "OpenSSL multi-platform libraries already exist (iphoneos + iphonesimulator fat)"
        return 0
    fi
    
    print_info "Building OpenSSL for multiple platforms..."
    
    # Ensure the source has been downloaded
    if [[ ! -d "$openssl_src_dir" ]]; then
        print_info "Downloading OpenSSL source..."
        mkdir -p "$(dirname "$openssl_src_dir")"
        local openssl_url="https://github.com/openssl/openssl/releases/download/openssl-${openssl_version}/openssl-${openssl_version}.tar.gz"
        curl -L -o "${script_dir}/.fetchcontent_cache/openssl.tar.gz" "$openssl_url"
        tar -xzf "${script_dir}/.fetchcontent_cache/openssl.tar.gz" -C "$(dirname "$openssl_src_dir")"
        rm -f "${script_dir}/.fetchcontent_cache/openssl.tar.gz"
    fi
    
    if [[ ! -d "$openssl_src_dir" ]]; then
        print_error "Failed to download OpenSSL source"
        exit 1
    fi
    
    local ios_deployment_target="16.5"
    local ncpu
    ncpu=$(sysctl -n hw.ncpu)

    # Build OpenSSL for a single architecture and install it to a temporary directory
    # Parameters: arch openssl_target sdk_type install_dir
    build_openssl_arch() {
        local arch="$1"
        local openssl_target="$2"
        local sdk_type="$3"
        local install_dir="$4"

        if [[ -f "${install_dir}/lib/libssl.a" ]]; then
            print_info "OpenSSL ${arch}/${sdk_type} already exists, skipping"
            return 0
        fi

        print_info "Building OpenSSL ${arch} (${sdk_type})..."

        local build_dir="${openssl_base_dir}/build-${sdk_type}-${arch}"
        rm -rf "$build_dir"
        mkdir -p "$build_dir"
        mkdir -p "$install_dir"

        rsync -a --exclude='*.o' --exclude='*.a' --exclude='*.so' \
            --exclude='*.dylib' --exclude='Makefile' --exclude='configdata.pm' \
            --exclude='*.obj' --exclude='*.lib' \
            "${openssl_src_dir}/" "$build_dir/"

        local sdk_path
        sdk_path=$(xcrun --show-sdk-path --sdk "$sdk_type")
        local clang_path
        clang_path=$(xcrun --find --sdk "$sdk_type" clang)
        local target_flag="${arch}-apple-ios${ios_deployment_target}"
        [[ "$sdk_type" == "iphonesimulator" ]] && target_flag="${target_flag}-simulator"
        local cflags="-arch ${arch} -target ${target_flag} -isysroot ${sdk_path} -fno-common"
        local ios_config="${build_dir}/Configurations/15-ios.conf"

        if [[ ! -f "$ios_config" ]]; then
            print_error "OpenSSL iOS configuration not found: $ios_config"
            exit 1
        fi
        if ! grep -q -- '-mios-version-min=7\.0\.0' "$ios_config"; then
            print_error "Legacy iOS deployment flag not found in OpenSSL 3.0.13 configuration: $ios_config"
            exit 1
        fi
        perl -0pi -e 's/ -mios-version-min=7\.0\.0//g' "$ios_config"

        pushd "$build_dir" > /dev/null
        CC="$clang_path" CFLAGS="$cflags" LDFLAGS="-isysroot ${sdk_path}" \
        ./Configure "$openssl_target" \
            --prefix="$install_dir" \
            --openssldir="$install_dir/ssl" \
            no-shared no-tests no-legacy no-module || { print_error "OpenSSL configure failed: ${arch}/${sdk_type}"; exit 1; }

        make -j"$ncpu" build_libs || { print_error "OpenSSL build failed: ${arch}/${sdk_type}"; exit 1; }
        make install_dev          || { print_error "OpenSSL install failed: ${arch}/${sdk_type}"; exit 1; }

        # Repack as Apple-format static libraries with libtool
        for lib in ssl crypto; do
            local lib_path="${install_dir}/lib/lib${lib}.a"
            if [[ -f "$lib_path" ]]; then
                local repack_dir="${build_dir}/repack_${lib}"
                rm -rf "$repack_dir" && mkdir -p "$repack_dir"
                (cd "$repack_dir" && ar -x "$lib_path" && libtool -static -o "$lib_path" ./*.o)
            fi
        done

        popd > /dev/null
    }

    # Build the device version (arm64 only)
    build_openssl_arch "arm64" "ios64-xcrun" "iphoneos" "${openssl_base_dir}/iphoneos"

    # Build the simulator version: x86_64 is mandatory; on Apple Silicon Macs, also build arm64 simulator and merge with lipo
    local sim_dir="${openssl_base_dir}/iphonesimulator"

    if [[ -f "${sim_dir}/lib/libssl.a" ]]; then
        print_info "OpenSSL iphonesimulator fat library already exists, skipping"
    else
        build_openssl_arch "x86_64" "iossimulator-xcrun" "iphonesimulator" "${openssl_base_dir}/iphonesimulator-x86_64"

        if [[ "$(uname -m)" == "arm64" ]]; then
            build_openssl_arch "arm64" "iossimulator-xcrun" "iphonesimulator" "${openssl_base_dir}/iphonesimulator-arm64"

            # Merge x86_64 + arm64 into a simulator fat library with lipo
            print_info "Merging simulator fat library (x86_64 + arm64)..."
            mkdir -p "${sim_dir}/lib" "${sim_dir}/include"
            cp -R "${openssl_base_dir}/iphonesimulator-x86_64/include/" "${sim_dir}/include/"
            for lib in ssl crypto; do
                lipo -create \
                    "${openssl_base_dir}/iphonesimulator-x86_64/lib/lib${lib}.a" \
                    "${openssl_base_dir}/iphonesimulator-arm64/lib/lib${lib}.a" \
                    -output "${sim_dir}/lib/lib${lib}.a" \
                    || { print_error "lipo failed to merge lib${lib}.a"; exit 1; }
            done
        else
            # Intel Mac: use the x86_64 result directly as the simulator library
            cp -R "${openssl_base_dir}/iphonesimulator-x86_64/" "${sim_dir}/"
        fi
    fi

    print_success "OpenSSL multi-platform libraries built:"
    print_info "  Device:    $(lipo -info "${openssl_base_dir}/iphoneos/lib/libssl.a" 2>/dev/null)"
    print_info "  Simulator: $(lipo -info "${sim_dir}/lib/libssl.a" 2>/dev/null)"
}

# When this script is executed directly
if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
    SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
    source "${SCRIPT_DIR}/scripts/build_utils.sh"
    
    BUILD_TYPE="Debug"
    DISABLE_HTTP=false
    DISABLE_TEST=false
    DEMO=false
    BUILD_FRAMEWORK=false
    FRAMEWORK_OUTPUT_DIR=""
    CLEAN_BUILD=false
    
    while [[ $# -gt 0 ]]; do
        case "$1" in
            -t|--type) BUILD_TYPE="$2"; shift 2 ;;
            --disable_http) DISABLE_HTTP=true; ENABLE_HTTPS="OFF"; shift ;;
            --disable_test) DISABLE_TEST=true; shift ;;
            --demo) DEMO=true; shift ;;
            --framework) BUILD_FRAMEWORK=true; shift ;;
            --clean-build) CLEAN_BUILD=true; shift ;;
            --framework-output)
                [[ -z "$2" ]] && { print_error "Option $1 requires an argument"; exit 1; }
                FRAMEWORK_OUTPUT_DIR="$2"; shift 2 ;;
            -h|--help)
                echo "Usage: $(basename "$0") [-t Debug|Release] [--framework] [--framework-output <dir>] [--demo]"
                exit 0 ;;
            *) shift ;;
        esac
    done
    
    if [[ "$BUILD_FRAMEWORK" == true ]]; then
        check_framework_dependencies
        export ENABLE_HTTPS
        build_framework "$SCRIPT_DIR" "$BUILD_TYPE" "$FRAMEWORK_OUTPUT_DIR" "$CLEAN_BUILD"
    else
        check_ios_dependencies
        clean_build_cache "$SCRIPT_DIR" "iOS"
        generate_ios_project "$SCRIPT_DIR" "$BUILD_TYPE" "$DISABLE_HTTP" "$DISABLE_TEST" "$DEMO"
    fi
fi
