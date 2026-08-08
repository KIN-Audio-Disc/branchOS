#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# KIN test suite runner — categorised, timed, with summary table.
#
# Usage:
#   tests/run_suite.sh [OPTIONS]
#
# Options:
#   --quick          Skip slow tests (miniBLE, wsf_os, kdp_fixtures)
#   --full           Run everything (default)
#   --audio          Audio tests only (tape_start, audio_dsp, audio_pipeline,
#                    cmsis_dsp_smoke, audio_cmd_aot)
#   --ble            BLE tests only (miniBLE, ble_gatt, wsf_timer, wsf_os)
#   --kdp            KDP tests only (kdp_encoder, kdp_transport, kdp_fixtures)
#   --core           Core infra tests only (bond_store, native_mailbox,
#                    library_manager, kin_input, id3, kin_catalog_format)
#   --python         Run Python tests only
#   --no-python      Skip Python tests
#   --no-build       Skip host test build (reuse existing)
#   --coverage       Build with coverage instrumentation
#   --asan           Build with ASan+UBSan (default: ON)
#   --no-asan        Disable sanitizers
#   --junit FILE     Write JUnit XML results to FILE
#   --json FILE      Write machine-readable JSON results to FILE
#   -v, --verbose    Show individual test stdout/stderr
#   -h, --help       Show this help
#
# Exit codes:
#   0  All tests passed
#   1  One or more tests failed
#   2  Build failed

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# ── Defaults ────────────────────────────────────────────────────────────────
HOST_BUILD_DIR="$PROJECT_ROOT/build/host-tests"
HOST_CC="${HOST_CC:-cc}"
BUILD=1
SANITIZERS="ON"
COVERAGE="OFF"
VERBOSE=0
QUICK=0
PYTHON_TESTS=1
JUNIT_FILE=""
JSON_FILE=""

# Category filters (empty = run all)
FILTER_AUDIO=0
FILTER_BLE=0
FILTER_KDP=0
FILTER_CORE=0

# ── Parse arguments ─────────────────────────────────────────────────────────
while [[ $# -gt 0 ]]; do
    case "$1" in
        --quick)        QUICK=1 ;;
        --full)         QUICK=0 ;;
        --audio)        FILTER_AUDIO=1 ;;
        --ble)          FILTER_BLE=1 ;;
        --kdp)          FILTER_KDP=1 ;;
        --core)         FILTER_CORE=1 ;;
        --python)       FILTER_AUDIO=0; FILTER_BLE=0; FILTER_KDP=0; FILTER_CORE=0 ;;
        --no-python)    PYTHON_TESTS=0 ;;
        --no-build)     BUILD=0 ;;
        --coverage)     COVERAGE="ON"; SANITIZERS="OFF" ;;
        --asan)         SANITIZERS="ON" ;;
        --no-asan)      SANITIZERS="OFF" ;;
        --junit)        JUNIT_FILE="$2"; shift ;;
        --json)         JSON_FILE="$2"; shift ;;
        -v|--verbose)   VERBOSE=1 ;;
        -h|--help)
            head -30 "$0" | tail -28
            exit 0
            ;;
        *) echo "Unknown option: $1"; exit 1 ;;
    esac
    shift
done

# ── Determine which categories to run ───────────────────────────────────────
ALL_CATEGORIES=$(( FILTER_AUDIO + FILTER_BLE + FILTER_KDP + FILTER_CORE ))
if [[ $ALL_CATEGORIES -eq 0 ]]; then
    # No specific filter → run all (minus python if --no-python)
    RUN_AUDIO=1
    RUN_BLE=1
    RUN_KDP=1
    RUN_CORE=1
else
    RUN_AUDIO=$FILTER_AUDIO
    RUN_BLE=$FILTER_BLE
    RUN_KDP=$FILTER_KDP
    RUN_CORE=$FILTER_CORE
fi

# ── Colours ─────────────────────────────────────────────────────────────────
if [[ -t 1 ]]; then
    R='\033[0;31m'   # red (fail)
    G='\033[0;32m'   # green (pass)
    Y='\033[0;33m'   # yellow (skip)
    B='\033[0;36m'   # blue (category)
    DIM='\033[2m'    # dim
    BOLD='\033[1m'   # bold
    RESET='\033[0m'
else
    R='' G='' Y='' B='' DIM='' BOLD='' RESET=''
fi

# ── Build host tests ────────────────────────────────────────────────────────
if [[ $BUILD -eq 1 ]]; then
    echo -e "${BOLD}Building host tests...${RESET}"
    CMAKE_ARGS=(
        -S "$SCRIPT_DIR/host"
        -B "$HOST_BUILD_DIR"
        -G Ninja
        -DCMAKE_BUILD_TYPE=Debug
        -DCMAKE_C_COMPILER="$HOST_CC"
    )
    if [[ "$SANITIZERS" == "ON" ]]; then
        CMAKE_ARGS+=(-DENABLE_SANITIZERS=ON)
    fi
    if [[ "$COVERAGE" == "ON" ]]; then
        CMAKE_ARGS+=(-DENABLE_COVERAGE=ON)
    fi
    cmake "${CMAKE_ARGS[@]}" 2>&1 | tail -1
    cmake --build "$HOST_BUILD_DIR" -j"$(nproc 2>/dev/null || echo 4)" 2>&1 | tail -1
    echo ""
fi

# ── Test definitions ────────────────────────────────────────────────────────
# Format: NAME|EXECUTABLE|CATEGORY|SLOW_FLAG
#
# SLOW_FLAG: 0 = fast (<1s), 1 = slow (>1s) — skipped in --quick mode

declare -a TESTS=(
    # Audio
    "tape_start|test_tape_start|audio|0"
    "audio_dsp|test_audio_dsp|audio|0"
    "audio_pipeline|test_audio_pipeline|audio|0"
    "cmsis_dsp_smoke|test_cmsis_dsp_smoke|audio|0"
    "audio_cmd_aot|test_audio_cmd_aot|audio|0"
    # BLE
    "ble_gatt|test_ble_gatt|ble|0"
    "wsf_timer|test_wsf_timer|ble|0"
    "wsf_os|test_wsf_os|ble|1"
    "miniBLE|test_miniBLE|ble|1"
    # KDP
    "kdp_encoder|test_kdp_encoder|kdp|0"
    "kdp_transport|test_kdp_transport|kdp|0"
    "kdp_fixtures|test_kdp_fixtures|kdp|1"
    # Core
    "cmsis_nn_result|test_cmsis_nn_result|core|0"
    "bond_store_format|test_bond_store_format|core|0"
    "native_mailbox|test_native_mailbox|core|0"
    "library_manager|test_library_manager|core|0"
    "kin_input|test_kin_input|core|0"
    "id3|test_id3|core|0"
    "kin_catalog_format|test_kin_catalog_format|core|0"
)

# ── Run tests ───────────────────────────────────────────────────────────────
PASS=0
FAIL=0
SKIP=0
TOTAL_TIME_START=$(date +%s%N)
RESULTS_JSON=()
CURRENT_CATEGORY=""

run_one() {
    local name="$1"
    local exe="$2"
    local category="$3"
    local slow="$4"

    # Category filter
    case "$category" in
        audio) [[ $RUN_AUDIO -ne 1 ]] && return ;;
        ble)   [[ $RUN_BLE -ne 1 ]] && return ;;
        kdp)   [[ $RUN_KDP -ne 1 ]] && return ;;
        core)  [[ $RUN_CORE -ne 1 ]] && return ;;
    esac

    # Quick mode: skip slow tests
    if [[ $QUICK -eq 1 && "$slow" -eq 1 ]]; then
        echo -e "  ${Y}SKIP${RESET}  ${DIM}${name}${RESET} (slow)"
        SKIP=$((SKIP + 1))
        RESULTS_JSON+=("{\"name\":\"$name\",\"category\":\"$category\",\"status\":\"skip\",\"reason\":\"slow\"}")
        return
    fi

    # Category header
    if [[ "$category" != "$CURRENT_CATEGORY" ]]; then
        echo -e "\n${BOLD}${B}── $category ──${RESET}"
        CURRENT_CATEGORY="$category"
    fi

    local exe_path="$HOST_BUILD_DIR/$exe"
    if [[ ! -x "$exe_path" ]]; then
        echo -e "  ${R}MISS${RESET} ${name} (binary not found)"
        FAIL=$((FAIL + 1))
        RESULTS_JSON+=("{\"name\":\"$name\",\"category\":\"$category\",\"status\":\"missing\"}")
        return
    fi

    local t_start
    t_start=$(date +%s%N)

    local output
    local exit_code=0
    if [[ $VERBOSE -eq 1 ]]; then
        "$exe_path" 2>&1 || exit_code=$?
    else
        output=$("$exe_path" 2>&1) || exit_code=$?
    fi

    local t_end
    t_end=$(date +%s%N)
    local elapsed_ms=$(( (t_end - t_start) / 1000000 ))

    if [[ $exit_code -eq 0 ]]; then
        local elapsed_color="${G}"
        if [[ $elapsed_ms -gt 1000 ]]; then
            elapsed_color="${Y}"
        fi
        printf "  ${G}PASS${RESET}  %-24s ${DIM}%4d ms${RESET}\n" "$name" "$elapsed_ms"
        PASS=$((PASS + 1))
        RESULTS_JSON+=("{\"name\":\"$name\",\"category\":\"$category\",\"status\":\"pass\",\"ms\":$elapsed_ms}")
    else
        printf "  ${R}FAIL${RESET}  %-24s ${R}%4d ms${RESET}\n" "$name" "$elapsed_ms"
        if [[ $VERBOSE -eq 0 && -n "${output:-}" ]]; then
            echo "$output" | tail -5 | sed 's/^/    /'
        fi
        FAIL=$((FAIL + 1))
        RESULTS_JSON+=("{\"name\":\"$name\",\"category\":\"$category\",\"status\":\"fail\",\"ms\":$elapsed_ms,\"exit\":$exit_code}")
    fi
}

echo -e "${BOLD}KIN Test Suite${RESET}"
echo -e "${DIM}$(date '+%Y-%m-%d %H:%M:%S')${RESET}"
[[ $QUICK -eq 1 ]] && echo -e "${DIM}Mode: quick (skipping slow tests)${RESET}"
[[ "$COVERAGE" == "ON" ]] && echo -e "${DIM}Mode: coverage${RESET}"

for entry in "${TESTS[@]}"; do
    IFS='|' read -r name exe category slow <<< "$entry"
    run_one "$name" "$exe" "$category" "$slow"
done

# ── Python tests ────────────────────────────────────────────────────────────
if [[ $PYTHON_TESTS -eq 1 && $ALL_CATEGORIES -eq 0 ]]; then
    echo -e "\n${BOLD}${B}── python ──${RESET}"
    CURRENT_CATEGORY="python"

    PY_START=$(date +%s%N)
    PY_OUTPUT=""
    PY_EXIT=0
    if [[ $VERBOSE -eq 1 ]]; then
        python3 -m unittest discover -s "$PROJECT_ROOT/tests" -p 'test_*.py' -v 2>&1 || PY_EXIT=$?
    else
        PY_OUTPUT=$(python3 -m unittest discover -s "$PROJECT_ROOT/tests" -p 'test_*.py' 2>&1) || PY_EXIT=$?
    fi
    PY_END=$(date +%s%N)
    PY_MS=$(( (PY_END - PY_START) / 1000000 ))

    if [[ $PY_EXIT -eq 0 ]]; then
        printf "  ${G}PASS${RESET}  python unittests         ${DIM}%4d ms${RESET}\n" "$PY_MS"
        PASS=$((PASS + 1))
        RESULTS_JSON+=("{\"name\":\"python_unittests\",\"category\":\"python\",\"status\":\"pass\",\"ms\":$PY_MS}")
    else
        printf "  ${R}FAIL${RESET}  python unittests         ${R}%4d ms${RESET}\n" "$PY_MS"
        if [[ $VERBOSE -eq 0 ]]; then
            echo "$PY_OUTPUT" | tail -10 | sed 's/^/    /'
        fi
        FAIL=$((FAIL + 1))
        RESULTS_JSON+=("{\"name\":\"python_unittests\",\"category\":\"python\",\"status\":\"fail\",\"ms\":$PY_MS}")
    fi
fi

# ── Firmware build check ────────────────────────────────────────────────────
if [[ $ALL_CATEGORIES -eq 0 ]]; then
    echo -e "\n${BOLD}${B}── firmware ──${RESET}"
    CURRENT_CATEGORY="firmware"

    FW_START=$(date +%s%N)
    FW_OUTPUT=""
    FW_EXIT=0
    if [[ -d "$PROJECT_ROOT/build/gcc-debug" ]]; then
        FW_OUTPUT=$(cmake --build "$PROJECT_ROOT/build/gcc-debug" -j"$(nproc 2>/dev/null || echo 4)" 2>&1) || FW_EXIT=$?
    else
        FW_OUTPUT=$(cmake --preset gcc-debug 2>&1 && cmake --build --preset gcc-debug -j"$(nproc 2>/dev/null || echo 4)" 2>&1) || FW_EXIT=$?
    fi
    FW_END=$(date +%s%N)
    FW_MS=$(( (FW_END - FW_START) / 1000000 ))

    if [[ $FW_EXIT -eq 0 ]]; then
        # Extract size
        local_size=$(arm-none-eabi-size "$PROJECT_ROOT/build/gcc-debug/ap510dl_template" 2>/dev/null | tail -1 | awk '{printf "%sKiB", int(($2+$3)/1024)}')
        printf "  ${G}PASS${RESET}  firmware build           ${DIM}%4d ms${RESET}  ${DIM}%s${RESET}\n" "$FW_MS" "$local_size"
        PASS=$((PASS + 1))
        RESULTS_JSON+=("{\"name\":\"firmware_build\",\"category\":\"firmware\",\"status\":\"pass\",\"ms\":$FW_MS}")
    else
        printf "  ${R}FAIL${RESET}  firmware build           ${R}%4d ms${RESET}\n" "$FW_MS"
        if [[ $VERBOSE -eq 0 ]]; then
            echo "$FW_OUTPUT" | tail -5 | sed 's/^/    /'
        fi
        FAIL=$((FAIL + 1))
        RESULTS_JSON+=("{\"name\":\"firmware_build\",\"category\":\"firmware\",\"status\":\"fail\",\"ms\":$FW_MS}")
    fi
fi

# ── Summary ─────────────────────────────────────────────────────────────────
TOTAL_END=$(date +%s%N)
TOTAL_MS=$(( (TOTAL_END - TOTAL_TIME_START) / 1000000 ))
TOTAL=$((PASS + FAIL + SKIP))

echo ""
echo -e "${BOLD}═══════════════════════════════════════════════════${RESET}"
if [[ $FAIL -eq 0 ]]; then
    echo -e "  ${G}${BOLD}ALL ${TOTAL} TESTS PASSED${RESET}  ${DIM}(${TOTAL_MS} ms)${RESET}"
else
    echo -e "  ${R}${BOLD}${FAIL}/${TOTAL} TESTS FAILED${RESET}  ${DIM}(${TOTAL_MS} ms)${RESET}"
fi
if [[ $SKIP -gt 0 ]]; then
    echo -e "  ${Y}${SKIP} skipped${RESET} (slow, use --full to include)"
fi
echo -e "${BOLD}═══════════════════════════════════════════════════${RESET}"

# ── JUnit XML output ────────────────────────────────────────────────────────
if [[ -n "$JUNIT_FILE" ]]; then
    mkdir -p "$(dirname "$JUNIT_FILE")"
    {
        echo '<?xml version="1.0" encoding="UTF-8"?>'
        echo "<testsuites tests=\"$TOTAL\" failures=\"$FAIL\" time=\"$(echo "scale=3; $TOTAL_MS / 1000" | bc)\">"
        echo "  <testsuite name=\"kin-test-suite\" tests=\"$TOTAL\" failures=\"$FAIL\" time=\"$(echo "scale=3; $TOTAL_MS / 1000" | bc)\">"
        for entry in "${TESTS[@]}"; do
            IFS='|' read -r name exe category slow <<< "$entry"
            # Find result
            for r in "${RESULTS_JSON[@]}"; do
                if echo "$r" | grep -q "\"name\":\"$name\""; then
                    status=$(echo "$r" | sed 's/.*"status":"\([^"]*\)".*/\1/')
                    ms=$(echo "$r" | grep -o '"ms":[0-9]*' | sed 's/"ms"://')
                    ms=${ms:-0}
                    case "$status" in
                        pass)
                            echo "    <testcase name=\"$name\" classname=\"$category\" time=\"$(echo "scale=3; $ms / 1000" | bc)\" />"
                            ;;
                        fail)
                            echo "    <testcase name=\"$name\" classname=\"$category\" time=\"$(echo "scale=3; $ms / 1000" | bc)\">"
                            echo "      <failure message=\"test failed\" />"
                            echo "    </testcase>"
                            ;;
                        skip)
                            echo "    <testcase name=\"$name\" classname=\"$category\" time=\"0\">"
                            echo "      <skipped message=\"slow test skipped\" />"
                            echo "    </testcase>"
                            ;;
                    esac
                    break
                fi
            done
        done
        echo "  </testsuite>"
        echo "</testsuites>"
    } > "$JUNIT_FILE"
    echo -e "${DIM}JUnit XML → $JUNIT_FILE${RESET}"
fi

# ── JSON output ─────────────────────────────────────────────────────────────
if [[ -n "$JSON_FILE" ]]; then
    mkdir -p "$(dirname "$JSON_FILE")"
    {
        echo "{"
        echo "  \"timestamp\": \"$(date -u +%Y-%m-%dT%H:%M:%SZ)\","
        echo "  \"total\": $TOTAL,"
        echo "  \"pass\": $PASS,"
        echo "  \"fail\": $FAIL,"
        echo "  \"skip\": $SKIP,"
        echo "  \"elapsed_ms\": $TOTAL_MS,"
        echo "  \"tests\": ["
        local_first=1
        for r in "${RESULTS_JSON[@]}"; do
            [[ $local_first -eq 0 ]] && echo ","
            printf "    %s" "$r"
            local_first=0
        done
        echo ""
        echo "  ]"
        echo "}"
    } > "$JSON_FILE"
    echo -e "${DIM}JSON     → $JSON_FILE${RESET}"
fi

# ── Exit code ───────────────────────────────────────────────────────────────
[[ $FAIL -eq 0 ]] && exit 0 || exit 1
