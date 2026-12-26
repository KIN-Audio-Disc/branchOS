#!/bin/sh
# scripts/gate.sh — the leafos host gate (AGENTS.md §7).
#
# No step has a skip path. A step that cannot run is a failure, not a
# warning: a gate that can skip is not a gate.
#
# ── WHY THERE IS NO NATIVE BRIDGE ROW ANY MORE ───────────────────────────
# src/wasm_bridge.c was deleted with the C core. The row that read the
# native archive with nm (attach in, arena/init/offset-doors out, door TU
# .bss under its ceiling) had a C subject; that subject no longer exists.
# It is REMOVED, not skipped: there is no conditional, no allowlist and no
# substitute assertion. lk_wasm_attach/lk_wasm_detach were never published
# exports and the node proofs now bind the published artefact directly.

# ── THE DESIGN MODE LINE, AND WHY THE GATE RUNS NODE ───────────────────────
# While the composition is being redesigned the DESIGN goldens (the pins that
# hold the shipped PIXELS) churn, and re-baselining them belongs in the commit
# that changes the design. LEAFOS_DESIGN_GOLDENS is the opt-in switch that
# excuses them — tests/expect_table.mjs for the node pins. The C table
# tests/scenes_expect.c no longer runs: its C subjects were deleted in the
# cutover, and its SCE_DESIGN rows cannot excuse a row this gate does not
# register. This gate ends with ONE line saying how many were excused:
#
#   DESIGN MODE: 16 design golden(s) SKIPPED [mode=design, source=LEAFOS_DESIGN_GOLDENS=1] — green does not mean verified
#
# THE NUMBER IS NOT A LIST. It is the sum of the two runners' OWN skipped
# counts: ctest's, read from the JUnit report it writes for its own summary
# (`<skipped/>` per test it recorded Skipped through SKIP_RETURN_CODE), and
# node's, read from the `skipped N` line node --test prints about itself. A
# hand-kept count is the thing that drifts; a count a test PRINTS to stdout is
# invisible, because ctest discards a passing row's output unless -V — that is
# why the previous attempt was reverted.
#
# That is why the node suite is a step here and not only `npm test` beside it:
# node's skipped count exists only after node has run. Cost, measured on this
# box 2026-11-21: ~140 s end to end, of which pack-layout alone was ~121 s;
# after the declared-libjpeg switch the same 50 tests run in ~21 s. `npm test`
# after the gate is then a second opinion, not the first.
#
# DEFAULT IS ENFORCED, AND THE GATE SAYS SO: only 1/true/yes/on turns design
# mode on. Unset, empty and every other token leave it off, so the summed skip
# count must be 0 unless somebody opted in explicitly. The mode and the source
# of the decision are printed on the same line as the count: a green run must
# say WHICH contract it proved. (A gate run needs cmake and node; the only
# other node skips in this tree, TEXT_SKIP, fire when the toolchain is missing,
# which fails the build step long before this line.)
#
# RELEASE MODE IS STRICTER: `LEAFOS_RELEASE_GATE=1` (set by
# .github/workflows/release.yml) fails on ANY skipped golden, including ones
# the design switch excused. The publication gate cannot ship unverified
# composition; local design mode keeps the opt-in.
#
# ── THE PIN-SURFACE ROW, AND WHY IT IS FIRST ──────────────────────────────
# tests/leafos-op-surface.test.mjs asserts that the op surface the PIN claims —
# gyrfalcon's version string, the op-table (wire) version, the op count and the
# pinned sha — is what third_party/kin-graphics actually declares. The claim is
# recorded once, with the file:line it came from, in
# docs/kin-engines-op-surface.json; the row re-derives all four from the submodule
# and fails, by name, on any disagreement. Moving the pin without re-stating the
# record is therefore red, which is the whole point: `git submodule update` is
# manual, so a submodule one commit behind the pin — or ahead of it — configures,
# builds and passes every CTest row that does not name the op that changed.
#
# It is FIRST, and it costs ~70 ms because it lands before the configure. It
# used to be second behind a `generate.py --check` row that no longer exists (the
# screen table is C now, docs/SCREEN.md), and that row was FIRST only because it
# was the cheapest thing that could be wrong; nothing else was ordered around
# it. It is a step and not an add_test row because the CTest rows only exist
# under LEAFOS_HOST_TOOLS, and a pin nobody recorded is wrong on the arm and
# wasm32 presets too.
#
# It reads the KIN-GRAPHICS SUBMODULE and nothing else. AGENTS.md §3: the pin is
# a commit, not a branch tip, so an engine checkout next door whose HEAD has
# advanced is a legitimate state and this row must stay green there — a check
# that fired on it would be wrong. The tracked symlinks under
# third_party/kin-engines preserve old paths but are not the pin authority.
#
# It needs node, which this gate did not need before. That is a requirement, not
# an option: node is already required by `npm test` (AGENTS.md §7) and every lane
# in .github/workflows/gates.yml installs it, and a missing node exits 127 under
# `set -eu` — a FAILED gate, not a passed one.
#
# ── WHY --clean-first IS ACCEPTED AND NOTHING ELSE IS ───────────────────────
# Dispatch contracts and the delivery workflow spell a leafos gate
# `scripts/gate.sh --clean-first`, because a leafos result is evidence only
# after a clean build (AGENTS.md §7, skills/kin-delivery). That word is not an
# option: the build step below already passes `--clean-first` to cmake on
# every run, so accepting it can neither skip a step nor change what is
# tested. Refusing it made the documented invocation exit 2 before configure,
# which reads as a failed change (reproduced: `scripts/gate.sh --clean-first`
# -> `gate: this gate has no options ...` exit 2, nothing built, nothing
# tested). Every other token is still refused with the same exit 2.
#
# ── WHY --clean-first IS NOT OPTIONAL ───────────────────────────────────────
# /usr/bin/make here is GNU Make 3.81 (2006) and the default generator is Unix
# Makefiles (build/CMakeCache.txt: CMAKE_GENERATOR=Unix Makefiles). Make 3.81
# compares file mtimes in WHOLE SECONDS, so a source edit and the build that
# follows it inside the SAME second leave the previous object in place while
# the build still prints "Built target". The gate then tests the previous
# object and passes. Reproduced on this tree: an early `return 4242` injected
# into src/math.c lk_clamp() in the same second as its object produced
# `Built target leafos_core` with no compile line, and `math-gate ... Passed
# 0.00 sec` — while `math gate: 6 failure(s)` is what that source actually
# reports once it is compiled.
#
# --clean-first deletes every object the build system owns before compiling
# anything, so an object that predates this run cannot be linked or tested,
# including one that was already wedged before the gate started. The cost is
# measured, not guessed: 2.6-2.8 s for the full 115-file rebuild here, against
# ~24 s for ctest.
#
# ── WHY NOT NINJA ──────────────────────────────────────────────────────────
# ninja 1.13.2 on this machine does compare at nanosecond resolution: given a
# source 200 ms newer than its object inside one whole second it recompiles,
# where make 3.81 reports the target up to date. That closes the same-second
# window, but it cannot see an object that was ALREADY wedged (its mtime is
# newer than the source, so ninja is content), and the generator is chosen at
# configure time — adopting it means a new build directory and a changed
# command, not one kept promise.
#
# ── WHY NOT A POST-BUILD FRESHNESS ASSERTION ───────────────────────────────
# The objects are spread over nested sub-builds (build/nautilus-build,
# build/weaver-build, ...) and this tree already contains orphan objects, so a
# per-object check needs CMake's generated depfiles to avoid false failures,
# and the coarse "every object newer than every source" form fails on any
# single-file edit. --clean-first prevents the condition instead of guessing
# at it.
#
# ── HOST CONFIGURE AND THE CTEST ROW FLOOR ──────────────────────────────────
# Every add_test row is registered only when LEAFOS_BUILD_TESTS is ON and the
# build is hosted (CMakeLists.txt §49-56 and §671). A cached cross configure,
# or a cache with tests turned off, registered ZERO rows while ctest still
# wrote a parseable JUnit saying tests="0" and the PASS line said
# "ctest 0 test(s)" in green (reproduced on this tree). This is a HOST gate:
# it refuses a cached or CMAKE_TOOLCHAIN_FILE cross/system configure, forces
# -DLEAFOS_BUILD_TESTS=ON and -DLEAFOS_CORE_WASM=OFF at configure, and requires
# a parseable JUnit with EXACTLY 40 testcase rows before EITHER PASS line.
# 40 is the registered count on this tree, not a floor: a floor lets rows
# disappear and still pass, so a configure that forgot a subdirectory can go
# green. A drop is a FAILURE; a rise needs this number updated in the same
# change that registers the row. It used to be 41: kin-audio bd41637 replaced
# four Python packer/authoring rows (pack-layout, test_author,
# test_audio_authoring, test_art_manifest) with three Rust rows (pica-rust,
# pica-rust-cli, picauthor-cli), an honest -1 from the owned Rust packer
# cutover. Before that it was 119: the 79 leafOS C suites were removed in the
# cutover because every C TU they exercised is deleted; the node-driven
# history-fixture row and the pinned family repos' own rows remain. It counts
# registered rows, not passing ones:
# KNOWN_RED still runs
# and names its declared failures, and design mode still reports its skips.
#
# ── KNOWN_RED IS EMPTY ─────────────────────────────────────────────────────
# It was red by owner decision on these goldens (golden-frames-core,
# radial-shadow-off-golden, pack-no-mount-golden, pack-refusals,
# pack-remount) while a permanent 1 px rim outline at r 118 was
# removed from the aperture edge and the goldens still pinned the old pixels.
# Those were re-baselined in the change that emptied this list — every one
# of them now pins the bare edge, and ctest is green with no exemptions.
#
# ── HOW THE GATE TREATS THE LIST ───────────────────────────────────────────
# The gate passes when, and only when, the failing set is the declared set in
# KNOWN_RED below (the same names and count as `session.knownRed` in the
# workspace queue). This is an ASSERTION about which tests may fail, not a
# skip: a declared test still runs and still prints its failure by name. The
# moment a test fails that is not declared the gate exits nonzero and names
# it; so does a ctest error, a missing failure list, or a build that does not
# compile. Nothing is filtered out of ctest's output and no expectation is
# changed.
#
# THE LIST IS EMPTY AND SHOULD STAY THAT WAY. When a change re-baselines a
# golden, delete its name here IN THE SAME CHANGE; do not add a name to make a
# run go green. A declared name that starts passing is reported and does not
# fail the gate — that is the owner's decision landing, not a regression.
#
# Usage: scripts/gate.sh [--clean-first]

set -eu

# There is no SKIP option, because an option is where a skip path starts.
# Refuse rather than ignore, so nobody can believe `--fast` or `--incremental`
# did something. `--clean-first` is the single accepted token and it only
# names the build below (see the header): it is not a way past a step.
if [ "$#" -gt 1 ] || { [ "$#" -eq 1 ] && [ "$1" != "--clean-first" ]; }; then
  printf 'gate: this gate has no options, and no way to skip a step (got: %s)\n' "$*" >&2
  exit 2
fi

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build="$root/build"
step_name='startup'

# The gate inherits the developer's environment. Re-baselining is a separate
# command, never an env switch that can turn an assertion into a file write.
if [ -n "${UPDATE_GOLDEN:-}" ]; then
  step_name='the golden-override guard'
  printf 'gate: FAILED — UPDATE_GOLDEN is set; re-baseline with an explicit command and unset it before the gate\n' >&2
  exit 2
fi

on_exit() {
  rc=$?
  if [ "$rc" -ne 0 ]; then
    printf '\ngate: FAILED — %s exited %s\n' "$step_name" "$rc" >&2
  fi
}
trap on_exit EXIT

step() {
  step_name=$1
  printf '\n== gate: %s\n' "$1" >&2
}

step "kin-graphics pin surface (what the pin claims vs docs/kin-engines-op-surface.json)"
node --test "$root/tests/leafos-op-surface.test.mjs"

step 'generated navigation + strict sketch bindings + op-surface record + pins'
# One contract emitter owns the state_host codec, KDP table and pin resolver.
# --check regenerates in memory from the pinned ops.json and pin authorities;
# a hand-edited generated AS view is refused here, not only at the site gate.
node "$root/../../KIN-AGENTS/tools/contract-emitter/emit.mjs" --check --consumer leafos
node "$root/tools/gen-nav-registry.mjs" --check
# --strict refuses a door that is linked but not published; the non-strict
# check cannot see that half of a drift, and both pass on this tree today.
node "$root/tools/gen-sketch-bindings.mjs" --check --strict
# The record of what the PIN claims (docs/kin-engines-op-surface.json) is
# re-derived from the checked-out kin-graphics submodule. Without this row a pin move that
# forgot to re-state the record would pass silently.
node "$root/scripts/gen-op-surface.mjs" --check
# The BAM words and the xform word layout are generated from the pinned
# submodule; src/graphics.ts and the node tests read those views, not copies.
node "$root/tools/gen-pins.mjs" --check

step 'configure (host tests forced on; cross configure refused)'
env_toolchain=${CMAKE_TOOLCHAIN_FILE:-}
cache_toolchain=
cache_system=
cache_core_wasm=
if [ -f "$build/CMakeCache.txt" ]; then
  cache_toolchain=$(sed -n 's/^CMAKE_TOOLCHAIN_FILE:FILEPATH=//p' "$build/CMakeCache.txt")
  cache_system=$(sed -n 's/^CMAKE_SYSTEM_NAME:STRING=//p' "$build/CMakeCache.txt")
  cache_core_wasm=$(sed -n 's/^LEAFOS_CORE_WASM:BOOL=//p' "$build/CMakeCache.txt")
fi
toolchain=${env_toolchain:-$cache_toolchain}
if [ -n "$toolchain" ] || [ -n "$cache_system" ] || [ "$cache_core_wasm" = ON ]; then
  step_name='the host-configure guard'
  printf '\ngate: FAILED — this is not a host test configure (toolchain=%s, system=%s, core_wasm=%s); use a separate build dir for cross builds\n' \
    "${toolchain:-none}" "${cache_system:-host}" "${cache_core_wasm:-OFF}" >&2
  exit 1
fi
cmake -S "$root" -B "$build" -DLEAFOS_BUILD_TESTS=ON -DLEAFOS_CORE_WASM=OFF

step 'build (--clean-first: no object survives into the test run)'
cmake --build "$build" --clean-first -j

step 'ctest'

# The declared known-red set: EMPTY. Keep it in step with the workspace queue's
# session.knownRed for leafos/ctest (count 0). The goldens that used to be
# listed here (golden-frames-core, radial-shadow-off-golden,
# pack-no-mount-golden, pack-refusals, pack-remount) were either re-baselined
# for the bare aperture edge or removed with their C subjects in the cutover.
# Do not add a name here to make a run go green.
KNOWN_RED=''

# ctest's own machine-readable failure list, deleted first so that a stale file
# from a previous run can never be read as this run's result. The JUnit report
# is deleted for the same reason: it is where the design-golden count comes
# from, and a stale one would report last run's skips.
failed_log="$build/Testing/Temporary/LastTestsFailed.log"
junit="$build/design-goldens-junit.xml"
rm -f "$failed_log" "$junit"

# The rows are independent; ctest owns the schedule. Four workers let the
# 60 s `history-fixture` tick loop overlap the other 39 rows instead of
# serialising behind them. This changes ONLY wall-clock: every row still runs,
# the JUnit report still has to contain exactly 40 testcase elements, and a
# failure is still named by ctest. Measured on this tree 2026-12-18: serial
# ~91 s, -j 4 ~63 s for the ctest step.
set +e
ctest --test-dir "$build" --output-on-failure --output-junit "$junit" -j 4
ctest_rc=$?
set -e

# Parseable JUnit and an EXACT count of REGISTERED rows, before any PASS.
# Python is already a gate dependency; ElementTree rejects a truncated or
# hand-edited report that grep would happily count.
ctest_expected_rows=40
step 'ctest JUnit proof (parseable XML, exact registered-row count)'
ctest_summary=$(python3 - "$junit" "$ctest_expected_rows" <<'PY'
import sys
import xml.etree.ElementTree as ET

path, expected = sys.argv[1], int(sys.argv[2])
try:
    root = ET.parse(path).getroot()
except FileNotFoundError:
    sys.exit(f'gate: FAILED — ctest wrote no JUnit report at {path}')
except ET.ParseError as exc:
    sys.exit(f'gate: FAILED — ctest JUnit at {path} is not parseable: {exc}')
if root.tag != 'testsuite':
    sys.exit(f'gate: FAILED — ctest JUnit root is <{root.tag}>, expected <testsuite>')
try:
    total = int(root.attrib['tests'])
    failed = int(root.attrib['failures'])
except (KeyError, ValueError):
    sys.exit(f'gate: FAILED — ctest JUnit has no numeric tests/failures attributes: {root.attrib!r}')
cases = root.findall('testcase')
if len(cases) != total:
    sys.exit(f'gate: FAILED — ctest JUnit says {total} row(s) but has {len(cases)} testcase element(s)')
if total != expected:
    sys.exit(f'gate: FAILED — ctest recorded {total} row(s), expected exactly {expected}; a dropped row is not a host test configure, and a new row must be counted here')
print(f'gate: ctest JUnit: {total} row(s), expected {expected} ({path})', file=sys.stderr)
print(total, failed)
PY
)
ctest_total=${ctest_summary%% *}
ctest_failed=${ctest_summary##* }

# ── THE NODE SUITE: the second half of the design-golden count ────────────
# Its own summary is the authority ("skipped N"), and its exit code is the
# gate's: this step existed only as `npm test` before, which meant the gate
# could be green while node was red.
step 'node (node --test tests/*.test.mjs: its summary counts its own skips)'
node_log="$build/node-test.log"
set +e
( cd "$root" && node --test tests/*.test.mjs ) > "$node_log" 2>&1
node_rc=$?
set -e
cat "$node_log"

# ── THE RELEASE PARITY ROW ─────────────────────────────────────────────
# Does the workflow still contain the mechanical spine the rehearsal mirrors?
# It sits outside tests/*.test.mjs on purpose (that glob is the suite's own rows;
# this one reads .github/workflows/release.yml), and it runs HERE rather than
# only in the release lane, because a parity check that first runs during a
# release is one you discover is broken while you are already publishing — which
# is the exact cost this row exists to remove. Its own log, so the design-golden
# count below stays derived from the suite's single "skipped N" line.
step 'release parity (the workflow still runs what the rehearsal mirrors)'
parity_log="$build/release-parity.log"
set +e
( cd "$root" && node --test tests/release/release-parity.test.mjs ) > "$parity_log" 2>&1
parity_rc=$?
set -e
cat "$parity_log"
if [ "$parity_rc" -ne 0 ]; then
  printf '\ngate: FAILED — release parity exited %s: the release workflow and the\n' "$parity_rc" >&2
  printf 'rehearsal in scripts/release.mjs no longer run the same steps\n' >&2
  exit 1
fi

# ── THE DESIGN MODE LINE ─────────────────────────────────────────────────
# One line, two runners' counts, no list. See the header.
design_ctest_skipped=$(grep -c '<skipped' "$junit" 2>/dev/null) || design_ctest_skipped=0
design_node_skipped=$(grep -o 'skipped [0-9][0-9]*' "$node_log" | tail -1 | tr -dc '0-9')
if [ -z "$design_node_skipped" ]; then
  step_name='the design-golden count'
  printf '\ngate: FAILED — node --test printed no "skipped N" summary line in %s,\n' "$node_log" >&2
  printf 'so the design-golden count cannot be derived from it (a reporter change is not a skip)\n' >&2
  exit 1
fi
# BEGIN DESIGN VERDICT — design_verdict <design token> <release token> <ctest skips> <node skips>
# tests/leafos-release.test.mjs extracts and DRIVES this exact function: a
# skipped golden in release mode must fail, while local design mode stays green.
design_verdict() {
  dv_design=${1:-}
  dv_release=${2:-}
  dv_ctest=${3:-0}
  dv_node=${4:-0}
  dv_design_token=$(printf '%s' "$dv_design" | tr '[:upper:]' '[:lower:]')
  dv_release_token=$(printf '%s' "$dv_release" | tr '[:upper:]' '[:lower:]')
  case $dv_design_token in
    1 | true | yes | on) dv_design_on=1 ;;
    *) dv_design_on=0 ;;
  esac
  case $dv_release_token in
    1 | true | yes | on) dv_release_on=1 ;;
    *) dv_release_on=0 ;;
  esac
  dv_skipped=$((dv_ctest + dv_node))
  if [ "$dv_design_on" -eq 1 ]; then
    dv_mode=design
    dv_source="LEAFOS_DESIGN_GOLDENS=$dv_design"
  else
    dv_mode=enforced
    if [ -z "$dv_design" ]; then
      dv_source='default (LEAFOS_DESIGN_GOLDENS unset)'
    else
      dv_source="LEAFOS_DESIGN_GOLDENS=$dv_design (not an opt-in token)"
    fi
  fi
  if [ "$dv_release_on" -eq 1 ]; then
    dv_source="$dv_source, LEAFOS_RELEASE_GATE=$dv_release"
  fi
  design_mode=$dv_mode
  design_source=$dv_source
  design_skipped=$dv_skipped
  printf '\nDESIGN MODE: %d design golden(s) SKIPPED [mode=%s, source=%s] — green does not mean verified\n' \
    "$dv_skipped" "$dv_mode" "$dv_source" >&2
  # Publication is the one mode where an excused pin is never acceptable. Local
  # design mode keeps the opt-in; the release's token refuses its own skips.
  if [ "$dv_release_on" -eq 1 ] && [ "$dv_skipped" -ne 0 ]; then
    step_name='the release design-golden guard'
    printf '\ngate: FAILED — %s design golden(s) were SKIPPED in release mode (%s)\n' \
      "$dv_skipped" "$dv_source" >&2
    printf 'A release cannot ship unverified composition: re-baseline the goldens and\n' >&2
    printf 'run the gate with LEAFOS_DESIGN_GOLDENS unset before publishing.\n' >&2
    return 1
  fi
  if [ "$dv_design_on" -eq 0 ] && [ "$dv_skipped" -ne 0 ]; then
    step_name='the design-golden switch'
    printf '\ngate: FAILED — %s design golden(s) were SKIPPED in enforced mode (%s)\n' \
      "$dv_skipped" "$dv_source" >&2
    printf '(%s ctest row(s) from %s, %s node test(s) from %s).\n' \
      "$dv_ctest" "$junit" "$dv_node" "$node_log" >&2
    printf 'An excused pin is a deliberate act: set the switch, or fix the pin.\n' >&2
    return 1
  fi
  if [ "$dv_design_on" -eq 1 ] && [ "$dv_skipped" -eq 0 ]; then
    printf 'gate: note — design mode was requested (%s) but no golden was excused\n' \
      "$dv_source" >&2
  fi
  return 0
}
# END DESIGN VERDICT

design_verdict "${LEAFOS_DESIGN_GOLDENS:-}" "${LEAFOS_RELEASE_GATE:-}" \
  "$design_ctest_skipped" "$design_node_skipped"

if [ "$node_rc" -ne 0 ]; then
  step_name='node (node --test)'
  printf '\ngate: FAILED — node --test exited %s; its output is above and in %s\n' \
    "$node_rc" "$node_log" >&2
  exit 1
fi

# ── BOTH HALVES IN THE VERDICT ────────────────────────────────────────────
# The green line below states each half's OWN total, so a PASS is evidence that
# both ran: a verdict naming one half is how a gate goes green over a suite
# nobody ran (the four text-playing goldens in tests/leafos.test.mjs sat stale
# for weeks behind exactly that kind of line). ctest's come from the JUnit it
# already writes, the same file the skip count above reads; node's from its own
# summary in $node_log. A count that cannot be read prints `?`, not a guess.
node_total=$(grep -o 'tests [0-9][0-9]*' "$node_log" | tail -1 | tr -dc '0-9')
node_passed=$(grep -o 'pass [0-9][0-9]*' "$node_log" | tail -1 | tr -dc '0-9')

if [ "$ctest_rc" -eq 0 ]; then
  printf '\ngate: PASS [mode=%s] — ctest %s test(s), %s failed and node %s/%s passed — both halves ran; KNOWN_RED is empty and can be trimmed\n' \
    "$design_mode" "${ctest_total:-?}" "${ctest_failed:-?}" "${node_passed:-?}" "${node_total:-?}" >&2
  exit 0
fi

if [ ! -f "$failed_log" ]; then
  step_name='ctest (no failure list)'
  printf '\ngate: FAILED — ctest exited %s and wrote no failure list (%s); an error is not a known red\n' \
    "$ctest_rc" "$failed_log" >&2
  exit 1
fi

unexpected=''
while IFS= read -r line; do
  case $line in ''|'#'*) continue ;; esac
  name=${line#*:}
  declared=0
  for k in $KNOWN_RED; do
    if [ "$k" = "$name" ]; then declared=1; break; fi
  done
  if [ "$declared" -eq 0 ]; then unexpected="$unexpected\n  - $name"; fi
done < "$failed_log"

if [ -n "$unexpected" ]; then
  step_name='the known-red assertion'
  printf '\ngate: FAILED — test(s) failed outside the declared known-red set:' >&2
  printf "$unexpected\n" >&2
  printf 'A seventh red name is a regression; see KNOWN_RED in %s\n' "$0" >&2
  exit 1
fi

for k in $KNOWN_RED; do
  grep -q ":$k\$" "$failed_log" ||
    printf 'gate: note — declared known-red %s passed; the owner decision landed, trim KNOWN_RED\n' "$k" >&2
done

printf '\ngate: PASS [mode=%s] — ctest %s test(s) failed and every one is declared known-red; node %s/%s passed; no seventh\n' \
  "$design_mode" "$(wc -l < "$failed_log" | tr -d ' ')" "${node_passed:-?}" "${node_total:-?}" >&2
exit 0
