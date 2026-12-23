#!/bin/bash
# =============================================================================
# Slark Code Tidy Script
# Static analysis (clang-tidy)
# =============================================================================

set -e

# Set a default TERM environment variable (CI environments may not set it)
if [ -z "${TERM}" ]; then
    export TERM="dumb"
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(dirname "${SCRIPT_DIR}")"

# Auto-detect an available clang-tidy (prefer the environment variable, then search by version from newest to oldest)
if [ -z "${CLANG_TIDY}" ]; then
    for candidate in clang-tidy clang-tidy-19 clang-tidy-18 clang-tidy-17 clang-tidy-16; do
        if command -v "${candidate}" &>/dev/null; then
            CLANG_TIDY="$(command -v "${candidate}")"
            break
        fi
    done
fi
CLANG_TIDY="${CLANG_TIDY:-clang-tidy}"

# Default configuration
VERBOSE="${VERBOSE:-ON}"
SHOW_FULL_PATH="${SHOW_FULL_PATH:-OFF}"

# Source code directories
SOURCE_DIRS=(
    "${PROJECT_DIR}/src"
)

# Excluded directory patterns (base exclusions, unaffected by build configuration)
EXCLUDE_PATTERNS=(
    "*/thirdParty/*"
    "*/build/*"
    "*/.fetchcontent_cache/*"
    "*/test/*"
)

# Colored output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m'

print_info() {
    echo -e "${GREEN}[INFO]${NC} $1"
}

print_warn() {
    echo -e "${YELLOW}[WARN]${NC} $1"
}

print_error() {
    echo -e "${RED}[ERROR]${NC} $1"
}

print_detail() {
    echo -e "${BLUE}[DETAIL]${NC} $1"
}

# Format the displayed file path
format_file_path() {
    local file="$1"
    if [ "${SHOW_FULL_PATH}" = "ON" ]; then
        echo "${file}"
    else
        echo "$(basename "${file}") (in: $(dirname "${file}"))"
    fi
}

usage() {
    cat <<EOF
Usage: $(basename "$0") [options]

Slark Code Tidy Script - Static analysis

Options:
  --verbose          Verbose output
  --brief            Brief output (failed files only, default)
  --short-path       Show short paths (file name + directory only, default)
  --full-path        Show full paths
  --help             Show help information

Examples:
  # Run static analysis
  $(basename "$0")

  # Brief output
  $(basename "$0") --brief
EOF
    exit 0
}

# Parse command-line arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --verbose)
            VERBOSE="ON"
            shift
            ;;
        --brief)
            VERBOSE="OFF"
            shift
            ;;
        --short-path)
            SHOW_FULL_PATH="OFF"
            shift
            ;;
        --full-path)
            SHOW_FULL_PATH="ON"
            shift
            ;;
        --help|-h)
            usage
            ;;
        *)
            print_error "Unknown option: $1"
            usage
            ;;
    esac
done

# Collect source files (results stored in the global array SOURCE_FILES)
SOURCE_FILES=()
collect_source_files() {
    SOURCE_FILES=()

    for dir in "${SOURCE_DIRS[@]}"; do
        if [ -d "${dir}" ]; then
            while IFS= read -r -d '' file; do
                local exclude=0
                for pattern in "${EXCLUDE_PATTERNS[@]}"; do
                    if [[ "${file}" == ${pattern} ]]; then
                        exclude=1
                        break
                    fi
                done

                if [ "${exclude}" -eq 0 ]; then
                    SOURCE_FILES+=("${file}")
                fi
            done < <(find "${dir}" -type f \( -name "*.cpp" -o -name "*.cc" -o -name "*.h" -o -name "*.hpp" -o -name "*.mm" -o -name "*.m" \) -print0 2>/dev/null)
        fi
    done
}

# Check whether clang-tidy is available
check_clang_tidy() {
    if [ ! -x "${CLANG_TIDY}" ]; then
        print_error "clang-tidy not found. Please install clang-tidy (e.g. brew install llvm or apt install clang-tidy)."
        exit 1
    fi
    print_info "Using clang-tidy: ${CLANG_TIDY} ($(${CLANG_TIDY} --version | head -1))"
}

# Static analysis
run_tidy_check() {
    print_info "========================================"
    print_info "Starting static analysis (clang-tidy)..."
    print_info "========================================"
    
    check_clang_tidy
    
    local compile_db="${PROJECT_DIR}/compile_commands.json"
    if [ ! -f "${compile_db}" ]; then
        compile_db="${PROJECT_DIR}/build/compile_commands.json"
    fi
    
    if [ ! -f "${compile_db}" ]; then
        print_warn "compile_commands.json not found at: ${compile_db}"
        print_warn "Static analysis may be incomplete or inaccurate."
        print_warn "Please build the project with CMAKE_EXPORT_COMPILE_COMMANDS=ON"
        echo ""
    else
        print_info "Using compile_commands.json from: $(dirname "${compile_db}")"
    fi
    
    collect_source_files
    local files=("${SOURCE_FILES[@]}")

    if [ ${#files[@]} -eq 0 ]; then
        print_warn "No source files found."
        return 0
    fi
    
    # Filter for C++ source files (.cpp/.cc only)
    local cpp_files=()
    for file in "${files[@]}"; do
        if [[ "${file}" == *.cpp ]] || [[ "${file}" == *.cc ]] || [[ "${file}" == *.mm ]]; then
            cpp_files+=("${file}")
        fi
    done
    
    if [ ${#cpp_files[@]} -eq 0 ]; then
        print_warn "No C++ source files (.cpp/.cc) found for static analysis."
        return 0
    fi
    
    print_info "Found ${#cpp_files[@]} C++ source files to analyze."
    echo ""
    
    # Parallel job count (clang-tidy is memory- and CPU-heavy; use half the CPU cores to avoid contention)
    local jobs=$(( $(nproc 2>/dev/null || echo 4) / 2 ))
    if [ "${jobs}" -lt 1 ]; then
        jobs=1
    fi
    if [ "${jobs}" -gt 16 ]; then
        jobs=16
    fi
    # Per-file timeout (seconds)
    local per_file_timeout=300
    print_info "Using ${jobs} parallel jobs for analysis (timeout: ${per_file_timeout}s per file)..."
    echo ""
    
    # clang-tidy argument configuration
    # Set header-filter to an empty string so only the source file itself is checked, not issues in headers (much faster)
    local tidy_args=(
        --checks="bugprone-*,-bugprone-unchecked-optional-access,security-*,cppcoreguidelines-*,-cppcoreguidelines-avoid-do-while,-cppcoreguidelines-avoid-magic-numbers,-cppcoreguidelines-special-member-functions,-cppcoreguidelines-macro-usage,-cppcoreguidelines-avoid-const-or-ref-data-members,modernize-*,-modernize-use-trailing-return-type,performance-*,readability-*,-readability-implicit-bool-conversion,-readability-function-cognitive-complexity,-readability-magic-numbers,-readability-identifier-length"
        --header-filter=""
        --quiet
    )
    
    if [ -f "${compile_db}" ]; then
        tidy_args+=( -p "$(dirname "${compile_db}")" )
    fi
    
    # Create the log directory (under the build directory)
    local log_dir="${PROJECT_DIR}/build/code_scan"
    mkdir -p "${log_dir}"
    
    # Clear old log files
    rm -f "${log_dir}"/*.log 2>/dev/null
    
    # Initialize result arrays
    local failed_files=()
    local timeout_files=()
    local ok_files=()
    
    # Use a simpler and more reliable parallel execution approach
    local total_files=${#cpp_files[@]}
    local pids=()
    local file_map=()
    
    # Cleanup function: kill all child processes
    cleanup_children() {
        for pid in "${pids[@]}"; do
            kill "${pid}" 2>/dev/null
        done
    }
    trap cleanup_children EXIT INT TERM
    
    # Build the clang-tidy base argument array (avoids using eval)
    local tidy_base_args=("${tidy_args[@]}")
    
    print_info "Starting parallel analysis... (Total: ${total_files} files, Jobs: ${jobs})"
    echo ""
    
    # Start all processes (with concurrency control)
    local file_index=0
    for file in "${cpp_files[@]}"; do
        # Wait for an available slot
        while [ ${#pids[@]} -ge ${jobs} ]; do
            # Wait for any process to finish
            local new_pids=()
            local new_file_map=()
            for i in "${!pids[@]}"; do
                if kill -0 "${pids[$i]}" 2>/dev/null; then
                    new_pids+=("${pids[$i]}")
                    new_file_map+=("${file_map[$i]}")
                else
                    # Process finished; collect its result
                    wait "${pids[$i]}" 2>/dev/null
                    local exit_code=$?
                    local check_file="${file_map[$i]}"
                    local log_file="${log_dir}/$(basename "${check_file}").log"
                    
                    if [ "${exit_code}" -eq 124 ]; then
                        timeout_files+=("${check_file}")
                        print_warn "⏱️  Timeout: $(format_file_path "${check_file}")"
                    elif [ "${exit_code}" -ne 0 ]; then
                        failed_files+=("${check_file}")
                        print_error "❌ Issues: $(format_file_path "${check_file}")"
                    else
                        if [ -f "${log_file}" ] && grep -qE "^(warning|error):" "${log_file}" 2>/dev/null; then
                            failed_files+=("${check_file}")
                            print_error "❌ Warnings: $(format_file_path "${check_file}")"
                        else
                            ok_files+=("${check_file}")
                            if [ "${VERBOSE}" = "ON" ]; then
                                print_detail "✅ OK: $(format_file_path "${check_file}")"
                            fi
                        fi
                    fi
                fi
            done
            pids=("${new_pids[@]}")
            file_map=("${new_file_map[@]}")
            [ ${#pids[@]} -ge ${jobs} ] && sleep 0.2
        done
        
        # Start a new process
        local log_file="${log_dir}/$(basename "${file}").log"
        timeout "${per_file_timeout}" "${CLANG_TIDY}" "${tidy_base_args[@]}" "${file}" > "${log_file}" 2>&1 &
        pids+=($!)
        file_map+=("${file}")
        file_index=$((file_index + 1))
        
        printf "\r${BLUE}[PROGRESS]${NC} Starting: %d/%d files...    " "${file_index}" "${total_files}"
    done
    
    echo ""
    print_info "All processes started, waiting for completion..."
    
    # Wait for all processes to finish
    local remaining=${#pids[@]}
    while [ "${remaining}" -gt 0 ]; do
        local new_pids=()
        local new_file_map=()
        for i in "${!pids[@]}"; do
            if kill -0 "${pids[$i]}" 2>/dev/null; then
                new_pids+=("${pids[$i]}")
                new_file_map+=("${file_map[$i]}")
            else
                # Process finished; collect its result
                wait "${pids[$i]}" 2>/dev/null
                local exit_code=$?
                local check_file="${file_map[$i]}"
                local log_file="${log_dir}/$(basename "${check_file}").log"
                
                if [ "${exit_code}" -eq 124 ]; then
                    timeout_files+=("${check_file}")
                    print_warn "⏱️  Timeout: $(format_file_path "${check_file}")"
                elif [ "${exit_code}" -ne 0 ]; then
                    failed_files+=("${check_file}")
                    print_error "❌ Issues: $(format_file_path "${check_file}")"
                else
                    if [ -f "${log_file}" ] && grep -qE "^(warning|error):" "${log_file}" 2>/dev/null; then
                        failed_files+=("${check_file}")
                        print_error "❌ Warnings: $(format_file_path "${check_file}")"
                    else
                        ok_files+=("${check_file}")
                        if [ "${VERBOSE}" = "ON" ]; then
                            print_detail "✅ OK: $(format_file_path "${check_file}")"
                        fi
                    fi
                fi
            fi
        done
        pids=("${new_pids[@]}")
        file_map=("${new_file_map[@]}")
        remaining=${#pids[@]}
        
        if [ "${remaining}" -gt 0 ]; then
            printf "\r${BLUE}[PROGRESS]${NC} Remaining: %d files...    " "${remaining}"
            sleep 0.3
        fi
    done
    echo ""
    
    # Remove the trap (without deleting the log directory)
    trap - EXIT INT TERM
    
    # Print detailed results for each file
    print_info "========================================"
    print_info "Static Analysis Detailed Results:"
    print_info "========================================"
    echo ""
    
    # Show failed files (always shown)
    if [ ${#failed_files[@]} -gt 0 ]; then
        print_error "❌ Files with issues (${#failed_files[@]}):"
        for file in "${failed_files[@]}"; do
            local file_path=$(format_file_path "${file}")
            local log_file="${log_dir}/$(basename "${file}").log"
            
            print_error "----------------------------------------"
            print_error "File: ${file_path}"
            print_error "Issues found:"
            echo ""
            
            # Show the specific warnings/errors
            if [ -f "${log_file}" ]; then
                # Show all non-empty lines
                grep -v "^$" "${log_file}" 2>/dev/null | head -50 | while read -r line; do
                    echo -e "   ${RED}${line}${NC}"
                done
                # If there are more than 50 lines, show a truncation notice
                local line_count=$(grep -c -v "^$" "${log_file}" 2>/dev/null)
                line_count=$(echo "${line_count}" | head -1 | grep -o '[0-9]*' | head -1)
                line_count=${line_count:-0}
                if [ "${line_count}" -gt 50 ]; then
                    echo -e "   ${YELLOW}... (${line_count} lines total, showing first 50)${NC}"
                    echo -e "   ${YELLOW}See full log: ${log_file}${NC}"
                fi
            else
                print_error "   (log file not found: ${log_file})"
            fi
            echo ""
        done
        echo ""
    fi
    
    # Show timed-out files
    if [ ${#timeout_files[@]} -gt 0 ]; then
        print_warn "⏱️ Files timed out (${#timeout_files[@]}):"
        for file in "${timeout_files[@]}"; do
            print_warn "   - $(format_file_path "${file}") (timeout after ${per_file_timeout}s)"
        done
        echo ""
    fi
    
    # Show passing files (verbose mode only)
    if [ "${VERBOSE}" = "ON" ] && [ ${#ok_files[@]} -gt 0 ]; then
        print_detail "✅ Files without issues (${#ok_files[@]}):"
        for file in "${ok_files[@]}"; do
            print_detail "   - $(format_file_path "${file}")"
        done
        echo ""
    fi
    
    # Print summary
    print_info "========================================"
    print_info "Static Analysis Summary:"
    print_info "========================================"
    print_info "📊 Total files analyzed: ${total_files}"
    print_info "✅ No issues: ${#ok_files[@]}"
    if [ ${#failed_files[@]} -gt 0 ]; then
        print_error "❌ With issues: ${#failed_files[@]}"
    else
        print_info "❌ With issues: 0"
    fi
    if [ ${#timeout_files[@]} -gt 0 ]; then
        print_warn "⏱️ Timed out: ${#timeout_files[@]}"
    else
        print_info "⏱️ Timed out: 0"
    fi
    echo ""
    
    # Hint for the log location
    print_info "📁 Log files saved to: ${log_dir}"
    echo ""
    
    # Return result
    if [ ${#failed_files[@]} -gt 0 ] || [ ${#timeout_files[@]} -gt 0 ]; then
        print_error "❌ Static analysis completed with issues/timeout!"
        return 1
    else
        print_info "🎉 Static analysis passed for all files!"
        return 0
    fi
}

# Main function
main() {
    echo "=========================================="
    echo -e "${BLUE}Slark Code Tidy (Static Analysis)${NC}"
    echo "=========================================="
    echo "  Project Directory : ${PROJECT_DIR}"
    echo "  Verbose Output    : ${VERBOSE}"
    echo "  File Path Display : ${SHOW_FULL_PATH}"
    echo "=========================================="
    echo ""
    
    local exit_code=0
    
    if ! run_tidy_check; then
        exit_code=1
    fi
    
    echo ""
    echo "=========================================="
    if [ "${exit_code}" -eq 0 ]; then
        print_info "🎉 Static analysis passed successfully!"
    else
        print_error "❌ Static analysis failed - please fix the issues above!"
    fi
    echo "=========================================="
    
    exit ${exit_code}
}

main
