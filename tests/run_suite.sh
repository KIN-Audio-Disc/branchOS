#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# KIN test suite runner — categorised, timed, with summary table.
#
# Usage:
#   tests/run_suite.sh [OPTIONS]
#
# Options:
#   --quick          Skip slow tests (miniBLE, wsf_os)
#   --full           Run everything (default)
#   --audio          Audio tests only (tape_start, audio_dsp, audio_pipeline,
#                    cmsis_dsp_smoke, audio_cmd_aot)
#   --ble            BLE tests only (miniBLE, ble_gatt, wsf_timer, wsf_os)
#   --kdp            KDP tests only (kdp_encoder, kdp_transport)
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
#   2  Build failed / manifest error
#
# The C-test set is NOT hand-maintained here (audit F-10): every add_test()
# in tests/host/CMakeLists.txt carries a category label (audio|ble|kdp|core)
# and an optional "slow" modifier, and this script derives its C-test list
# from `ctest --test-dir build/host-tests --show-only=json-v1`. Full mode
# runs every category — the same test set as `make test-c` — and the suite
# fails if any registered test lacks a category label or is left unaccounted
# for, so a test added to CMakeLists.txt can never silently vanish here.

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

# ── C-test manifest (single source: tests/host/CMakeLists.txt via ctest) ──
# The C-test set is NOT maintained here (audit F-10). Every add_test() in
# tests/host/CMakeLists.txt carries exactly one category label — audio, ble,
# kdp or core — plus an optional "slow" modifier. This script derives its
# C-test list from `ctest --show-only=json-v1` and refuses to run if any
# registered test lacks a category label or carries an unknown label, so a
# test added to CMakeLists.txt automatically lands in `make test-suite` and
# can never silently vanish from it (full mode runs every category — the
# same test set as `make test-c`).

PASS=0
FAIL=0
SKIP=0
TOTAL_TIME_START=$(date +%s%N)
RESULTS_JSON=()

declare -a C_NAMES=() C_CATS=() C_SLOW=()
C_TOTAL=0
C_SLOW_TOTAL=0
C_SELECTED=0

MANIFEST_JSON="$(mktemp)"
MANIFEST_TSV="$(mktemp)"
MANIFEST_ERR="$(mktemp)"
CTEST_LOG="$(mktemp)"
CTEST_JUNIT="$(mktemp)"
CTEST_RESULTS="$(mktemp)"
trap 'rm -f "$MANIFEST_JSON" "$MANIFEST_TSV" "$MANIFEST_ERR" "$CTEST_LOG" "$CTEST_JUNIT" "$CTEST_RESULTS"' EXIT

# Validate the ctest manifest and emit NAME|CATEGORY|SLOW lines (one per
# registered test). Fails if any test lacks a category label, carries an
# unknown label, or if nothing is registered — run_suite.sh then refuses to
# run, so the CMake file is the single definition of what each test is.
parse_manifest() {
    python3 - "$1" <<'PYEOF'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as f:
    data = json.load(f)

ALLOWED = {"audio", "ble", "kdp", "core"}
MODIFIERS = {"slow"}
problems = []
tests = []
for t in data.get("tests", []):
    name = t.get("name", "?")
    labels = []
    props = t.get("properties", [])
    if isinstance(props, dict):
        labels = props.get("labels", [])
    else:
        for p in props:
            if isinstance(p, dict) and p.get("name") == "LABELS":
                labels = p.get("value", [])
                break
    if isinstance(labels, str):
        labels = labels.split(";")
    cats = [l for l in labels if l in ALLOWED]
    mods = [l for l in labels if l in MODIFIERS]
    unknown = sorted(l for l in labels if l not in ALLOWED and l not in MODIFIERS)
    if len(cats) != 1:
        problems.append(
            f"{name}: category label(s) = {sorted(cats) or 'NONE'} "
            "(need exactly one of audio|ble|kdp|core)"
        )
    if len(mods) > 1:
        problems.append(f"{name}: more than one modifier {sorted(mods)} (only 'slow' is allowed)")
    if unknown:
        problems.append(f"{name}: unknown label(s) {unknown} (allowed: audio|ble|kdp|core, slow)")
    tests.append((name, cats[0] if len(cats) == 1 else "?", "1" if mods else "0"))

if problems:
    for p in problems:
        print(p, file=sys.stderr)
    sys.exit(1)
if not tests:
    print("no tests registered in the ctest manifest", file=sys.stderr)
    sys.exit(1)
for name, cat, slow in tests:
    print(f"{name}|{cat}|{slow}")
PYEOF
}

# Emit one compact JSON result object per test from ctest's JUnit output:
# pass / fail / skip, with the category from the cmake_labels property and
# the duration in ms. A "notrun" test (e.g. missing binary) counts as a
# failure, matching the old suite's MISS behaviour.
parse_junit_results() {
    python3 - "$1" <<'PYEOF'
import json
import sys
import xml.etree.ElementTree as ET

ALLOWED = {"audio", "ble", "kdp", "core"}
try:
    root = ET.parse(sys.argv[1]).getroot()
except ET.ParseError:
    sys.exit(1)

results = []
for ts in root.iter("testsuite"):
    for tc in ts.iter("testcase"):
        name = tc.get("name", "?")
        labels = []
        for p in tc.findall("properties/property"):
            if p.get("name") == "cmake_labels":
                labels = (p.get("value") or "").split(";")
        category = next((l for l in labels if l in ALLOWED), "core")
        ms = int(float(tc.get("time", "0") or 0) * 1000)
        if tc.find("failure") is not None or tc.get("status") == "notrun":
            status = "fail"
        elif tc.find("skipped") is not None:
            status = "skip"
        else:
            status = "pass"
        results.append({"name": name, "category": category, "status": status, "ms": ms})

for r in results:
    print(json.dumps(r, separators=(",", ":")))
PYEOF
}

if ! ctest --test-dir "$HOST_BUILD_DIR" --show-only=json-v1 > "$MANIFEST_JSON" 2>/dev/null; then
    echo -e "  ${R}ERROR${RESET} cannot read the ctest manifest from $HOST_BUILD_DIR (configure tests/host first, or drop --no-build)" >&2
    exit 2
fi

if ! parse_manifest "$MANIFEST_JSON" > "$MANIFEST_TSV" 2> "$MANIFEST_ERR"; then
    echo -e "  ${R}MANIFEST ERROR${RESET} — every host test must carry exactly one category label (audio|ble|kdp|core) plus the optional \"slow\" modifier, set on its add_test() in tests/host/CMakeLists.txt:" >&2
    cat "$MANIFEST_ERR" >&2
    exit 2
fi

while IFS='|' read -r c_name c_cat c_slow; do
    C_NAMES+=("$c_name")
    C_CATS+=("$c_cat")
    C_SLOW+=("$c_slow")
done < "$MANIFEST_TSV"
C_TOTAL=${#C_NAMES[@]}

for s in "${C_SLOW[@]}"; do
    [[ "$s" == "1" ]] && C_SLOW_TOTAL=$((C_SLOW_TOTAL + 1))
done

count_cat() {
    local c=0 i
    for i in "${C_CATS[@]}"; do
        [[ "$i" == "$1" ]] && c=$((c + 1))
    done
    echo "$c"
}

selected() {
    case "$1" in
        audio) return $((1 - RUN_AUDIO)) ;;
        ble)   return $((1 - RUN_BLE)) ;;
        kdp)   return $((1 - RUN_KDP)) ;;
        core)  return $((1 - RUN_CORE)) ;;
    esac
    return 1
}

# ctest label selector. Full mode selects every category, so the suite's C
# set is exactly the `make test-c` set; --quick additionally excludes the
# "slow" label (ctest -LE slow).
SELECTOR=""
[[ $RUN_AUDIO -eq 1 ]] && SELECTOR="${SELECTOR}audio|"
[[ $RUN_BLE -eq 1 ]] && SELECTOR="${SELECTOR}ble|"
[[ $RUN_KDP -eq 1 ]] && SELECTOR="${SELECTOR}kdp|"
[[ $RUN_CORE -eq 1 ]] && SELECTOR="${SELECTOR}core|"
SELECTOR="${SELECTOR%|}"

echo -e "${BOLD}KIN Test Suite${RESET}"
echo -e "${DIM}$(date '+%Y-%m-%d %H:%M:%S')${RESET}"
[[ $QUICK -eq 1 ]] && echo -e "${DIM}Mode: quick (skipping slow tests)${RESET}"
[[ "$COVERAGE" == "ON" ]] && echo -e "${DIM}Mode: coverage${RESET}"

# Account for the tests this run selected, and for slow tests deliberately
# skipped in --quick mode (filtered out of the ctest invocation by -LE slow).
for i in "${!C_NAMES[@]}"; do
    if selected "${C_CATS[$i]}"; then
        C_SELECTED=$((C_SELECTED + 1))
        if [[ $QUICK -eq 1 && "${C_SLOW[$i]}" == "1" ]]; then
            echo -e "  ${Y}SKIP${RESET}  ${DIM}${C_NAMES[$i]}${RESET} (slow)"
            SKIP=$((SKIP + 1))
            RESULTS_JSON+=("{\"name\":\"${C_NAMES[$i]}\",\"category\":\"${C_CATS[$i]}\",\"status\":\"skip\",\"reason\":\"slow\"}")
        fi
    fi
done

echo -e "\n${BOLD}${B}── C tests (ctest manifest) ──${RESET}"
echo -e "${DIM}  ${C_TOTAL} registered: audio=$(count_cat audio)  ble=$(count_cat ble)  kdp=$(count_cat kdp)  core=$(count_cat core)  slow=${C_SLOW_TOTAL}${RESET}"

# ── Run C tests via ctest (the manifest runner) ────────────────────────────
CTEST_ARGS=(--test-dir "$HOST_BUILD_DIR" -L "$SELECTOR" --output-on-failure --output-junit "$CTEST_JUNIT")
[[ $VERBOSE -eq 1 ]] && CTEST_ARGS+=(-V)
[[ $QUICK -eq 1 ]] && CTEST_ARGS+=(-LE slow)

set +e
ctest "${CTEST_ARGS[@]}" > "$CTEST_LOG" 2>&1
CTEST_EXIT=$?
set -e
cat "$CTEST_LOG"

# Per-test results from ctest's JUnit output (single source of truth for
# pass/fail; "notrun" — e.g. a missing binary — counts as a failure).
C_RUN_SKIP=0
if [[ -s "$CTEST_JUNIT" ]]; then
    if parse_junit_results "$CTEST_JUNIT" > "$CTEST_RESULTS" 2>/dev/null; then
        C_RESULTS=()
        while IFS= read -r line; do
            C_RESULTS+=("$line")
        done < "$CTEST_RESULTS"
        RESULTS_JSON+=("${C_RESULTS[@]}")
        PASS=$(grep -c '"status":"pass"' "$CTEST_RESULTS" || true)
        FAIL=$(grep -c '"status":"fail"' "$CTEST_RESULTS" || true)
        C_RUN_SKIP=$(grep -c '"status":"skip"' "$CTEST_RESULTS" || true)
        SKIP=$((SKIP + C_RUN_SKIP))
    fi
fi

# Disagreement guard (audit F-10): every selected C test must be accounted
# for — passed, failed, or deliberately skipped (slow in --quick). If ctest
# silently dropped a registered test (or the manifest was not fully labeled),
# this fails instead of reporting green.
C_ACCOUNTED=$((PASS + FAIL + SKIP))
if [[ $C_ACCOUNTED -ne $C_SELECTED ]]; then
    echo -e "  ${R}ERROR${RESET} test-suite accounted for ${C_ACCOUNTED} of ${C_SELECTED} selected C tests — a registered test silently vanished from the ctest run" >&2
    exit 2
fi

# ── Python tests ────────────────────────────────────────────────────────────
if [[ $PYTHON_TESTS -eq 1 && $ALL_CATEGORIES -eq 0 ]]; then
    echo -e "\n${BOLD}${B}── python ──${RESET}"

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
        for r in "${RESULTS_JSON[@]}"; do
            name=${r#*\"name\":\"}
            name=${name%%\"*}
            category=${r#*\"category\":\"}
            category=${category%%\"*}
            status=${r#*\"status\":\"}
            status=${status%%\"*}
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
# ctest's own exit status is the backstop: a failure it reported but that the
# JUnit parse did not surface as a per-test failure still fails the suite.
if [[ $FAIL -eq 0 && $CTEST_EXIT -eq 0 ]]; then
    exit 0
fi
exit 1
