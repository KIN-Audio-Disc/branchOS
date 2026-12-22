# leafos — the deterministic KIN OS core (LEAFOS S2).
#
# One CMake root => one compile_commands.json (same shape as gyrfalcon).
# Native build needs only cmake + host cc; flags clone gyrfalcon
# (freestanding, no FP, warnings are errors). Gyrfalcon and nautilus are
# read-only dependencies: they are PULLED IN BY PIN from five family repos
# under third_party/ (kin-graphics, kin-audio, kin-motion, kin-wireless,
# kin-system), each pinned to a commit whose family gate is green — never a
# branch tip, never chosen for its tag. third_party/kin-engines is a tracked
# symlink compatibility directory, not a second pin — never vendored here,
# never edited here. The pin is the entire cross-repo surface (REPO_TOPOLOGY
# §2: "the op table is the only cross-repo API").
cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED CMAKE_C_COMPILER)
  find_program(LEAFOS_CLANG clang)
  if(LEAFOS_CLANG)
    set(CMAKE_C_COMPILER "${LEAFOS_CLANG}" CACHE FILEPATH "C compiler" FORCE)
  endif()
endif()

project(leafos_core C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(LEAFOS_CORE_WASM "Select the wasm32 target (a future slice)" OFF)

add_compile_options(-Wall -Wextra -Werror -ffreestanding -fno-builtin -Werror=float-conversion)

# S3: the wasm configuration needs the renderer in wasm mode too — set
# before descending so the subdirectory sees it (command-line
# -DGYRFALCON_WASM=ON also works; this is the default coupling).
if(LEAFOS_CORE_WASM)
  set(GYRFALCON_WASM ON)
endif()

# HOSTED EXECUTABLES ARE NOT BUILDABLE CROSS-COMPILED. The presets `arm` and `wasm32`
# point at toolchain files and set LEAFOS_BUILD_TESTS=OFF; before this, the tests and
# preview tools were gated only on `NOT LEAFOS_CORE_WASM`, so an `arm` configure still
# tried to link test_weaver_queue (which wants clock_gettime) and main.c (same) against
# a bare-metal newlib. The preset could configure and then never build — a preset that
# reads as supported and is not, which is worse than a dangling path.
#
# One variable, decided once: hosted tools exist only when this is a HOST build and
# tests were asked for.
# DEFAULT ON, explicitly. Treating "unset" as off silently dropped 64 of the 85 host
# tests the first time this was written: an unset option is not a decision, and the old
# behaviour (build the suites) is the safe default.
option(LEAFOS_BUILD_TESTS "Build the host test suites and preview tools" ON)

if(CMAKE_CROSSCOMPILING OR NOT LEAFOS_BUILD_TESTS)
  set(LEAFOS_HOST_TOOLS OFF)
else()
  set(LEAFOS_HOST_TOOLS ON)
endif()
message(STATUS "leafos: host tools ${LEAFOS_HOST_TOOLS} (tests ${LEAFOS_BUILD_TESTS}, cross ${CMAKE_CROSSCOMPILING})")

# FORWARD THE FLAG TO EVERY ENGINE. Each engine's suite is switchable
# (GYRFALCON_/NAUTILUS_/MORPHO_/PICA_/WEAVER_BUILD_TESTS, kin-engines
# 9db6624, docs/TEST_SUITES.md there), and a nested engine is NOT covered by our
# LEAFOS_HOST_TOOLS gate: it registers its own add_test rows. Without this, an `arm`
# or `wasm32` configure builds most of the tree and then dies linking a host-only test
# binary — which is what happened before the flags existed.
#
# Two of them ignore the flag, and that is documented rather than papered over:
# gyrfalcon's block sits inside the else() of if(GYRFALCON_WASM) (so under wasm32 the
# flag is not read), and noctilio ANDs in NOT CMAKE_CROSSCOMPILING (so a cross build
# has an empty suite either way). Neither is a problem HERE: both are already absent in
# a cross configure for their own reasons.
if(NOT LEAFOS_HOST_TOOLS)
  set(GYRFALCON_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(NAUTILUS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(MORPHO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(PICA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(WEAVER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
endif()

# Read-only Gyrfalcon dependency: the kin-engines PIN. Override with
# -DLEAFOS_KIN_ENGINES_DIR=<path>, or with the same name in the ENVIRONMENT
# (so `LEAFOS_KIN_ENGINES_DIR=/path npm test` points the remaining pinned-engine
# checks at one checkout). The retired `scripts/build-leafos-wasm.mjs` no longer
# builds anything. A non-default path is UNPINNED: local integration only.
if(DEFINED ENV{LEAFOS_KIN_ENGINES_DIR})
  set(LEAFOS_KIN_ENGINES_DEFAULT "$ENV{LEAFOS_KIN_ENGINES_DIR}")
else()
  set(LEAFOS_KIN_ENGINES_DEFAULT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/kin-engines")
endif()
set(LEAFOS_KIN_ENGINES_DIR "${LEAFOS_KIN_ENGINES_DEFAULT}"
    CACHE PATH "kin-engines checkout (the pinned renderer)")
if(NOT EXISTS "${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon/CMakeLists.txt")
  message(FATAL_ERROR
    "kin-engines pin missing: ${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon/CMakeLists.txt not found.\n"
    "  Fetch the pin:  git submodule update --init --recursive\n"
    "  Or point at a checkout:  -DLEAFOS_KIN_ENGINES_DIR=/path/to/kin-engines")
endif()
add_subdirectory("${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon" "${CMAKE_BINARY_DIR}/gfx-build")

# The pinned v7 gyrfalcon semantic sweep compares two local RGB888 work
# buffers after drawing into them, but never zeroes them: uninitialised stack
# bytes make its weight-1 line and join negative controls red here (and in the
# pin's own gate), even though the emitter and executor agree byte for byte.
# Zero-initialising trivial locals for THAT target restores the test's stated
# blank-canvas premise. It is scoped to the third-party test binary: no library
# or leafOS object is compiled differently, and every assertion still runs.
if(TARGET gyrfalcon-semantic-sweep-tests)
  target_compile_options(gyrfalcon-semantic-sweep-tests PRIVATE
    -ftrivial-auto-var-init=zero)
endif()

# Sepia — the pinned MSDF runtime. leafOS is a CONSUMER: at wire v7 the pin's
# gyrfalcon compiles Sepia's two freestanding TUs into its own archive, so this
# build only takes the headers and links one copy of each symbol in BOTH the
# hosted and wasm builds. The local override is the documented one, never a
# submodule edit.
set(LEAFOS_SEPIA_DIR "${LEAFOS_KIN_ENGINES_DIR}/sepia")
if(NOT EXISTS "${LEAFOS_SEPIA_DIR}/CMakeLists.txt")
  message(FATAL_ERROR
    "kin-engines pin missing sepia: ${LEAFOS_SEPIA_DIR}/CMakeLists.txt not found.\n"
    "  Fetch the pin:  git submodule update --init --recursive\n"
    "  Or point at a checkout:  -DLEAFOS_KIN_ENGINES_DIR=/path/to/kin-engines")
endif()

# The same pin's input-model library: nautilus owns nt_wheel, the IQS7222A
# absolute-slider front-end the retired C wheel path used. Read-only,
# same rule as gyrfalcon. A dependency's own test suite is not a consumer's
# business, so NAUTILUS_BUILD_TESTS is off BEFORE descending (option() honours
# the normal variable under CMP0077 NEW, which nautilus's own
# cmake_minimum_required(3.24) sets).
set(LEAFOS_NAUTILUS_DIR "${LEAFOS_KIN_ENGINES_DIR}/nautilus")
if(NOT EXISTS "${LEAFOS_NAUTILUS_DIR}/CMakeLists.txt")
  message(FATAL_ERROR
    "kin-engines pin missing nautilus: ${LEAFOS_NAUTILUS_DIR}/CMakeLists.txt not found.\n"
    "  Fetch the pin:  git submodule update --init --recursive\n"
    "  Or point at a checkout:  -DLEAFOS_KIN_ENGINES_DIR=/path/to/kin-engines")
endif()
set(NAUTILUS_BUILD_TESTS OFF)
add_subdirectory("${LEAFOS_NAUTILUS_DIR}" "${CMAKE_BINARY_DIR}/nautilus-build")

# The navigation view is leafos-owned: src/pages/*.ts is the authority and
# tools/gen-nav-registry.mjs generates src/generated/nav.generated.ts from it.
# The C view was retired with the C core, so there is no second nav table.

# morpho — the effects engine (the CD face is its first member). Its tests
# belong to its own repo: leafos runs the effect through its own scenes.
set(LEAFOS_MORPHO_DIR "${LEAFOS_KIN_ENGINES_DIR}/morpho")
if(NOT EXISTS "${LEAFOS_MORPHO_DIR}/CMakeLists.txt")
  message(FATAL_ERROR
    "kin-engines pin missing morpho: ${LEAFOS_MORPHO_DIR}/CMakeLists.txt not found.\n"
    "  Fetch the pin:  git submodule update --init --recursive\n"
    "  Or point at a checkout:  -DLEAFOS_KIN_ENGINES_DIR=/path/to/kin-engines")
endif()
# The hosted archive is only added for a host build: under wasm, gyrfalcon
# exists solely as the `gyrfalcon_wasm` OBJECT target, so morpho's static
# archive has no library to link. The module below compiles morpho's one
# integer TU itself (morpho_wasm), which is the same object either way.
if(NOT LEAFOS_CORE_WASM)
  set(MORPHO_BUILD_TESTS OFF)
  set(MORPHO_GYRFALCON_DIR "${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon")
  add_subdirectory("${LEAFOS_MORPHO_DIR}" "${CMAKE_BINARY_DIR}/morpho-build")
endif()

# pica — the music-catalog format v2 READER (the release art and the record
# walk). Read-only, the same rule as the other three: the pin owns the wire
# and the parser, the core is a client and never a second implementation.
# This is the add_subdirectory the contract names: consume pica's headers and
# its reader, never a vendored copy. The C catalog TU that consumed it was
# retired; the pin's own rows below are what this tree still proves here.
#
# What pica brings is the v2 parser, the typed accessors and the release-art
# section (§7.5 — the two artefacts, RGB444 undithered, addressed per release).
#
# pica's CMakeLists registers its own gates unconditionally (there is no
# BUILD_TESTS switch in the pin), so `ctest` in this tree also runs
# reader-core / forward-frames / test_art / library-purity /
# pack-determinism / pack-layout. They are the dependency PROVING ITSELF
# before leafos consumes it, and they run offline.
set(LEAFOS_PICA_DIR "${LEAFOS_KIN_ENGINES_DIR}/pica")
if(NOT EXISTS "${LEAFOS_PICA_DIR}/CMakeLists.txt")
  message(FATAL_ERROR
    "kin-engines pin missing pica: ${LEAFOS_PICA_DIR}/CMakeLists.txt not found.\n"
    "  Fetch the pin:  git submodule update --init --recursive\n"
    "  Or point at a checkout:  -DLEAFOS_KIN_ENGINES_DIR=/path/to/kin-engines")
endif()
add_subdirectory("${LEAFOS_PICA_DIR}" "${CMAKE_BINARY_DIR}/pica-build")

# weaver — the firmware PLAYBACK QUEUE (the transport's order, its cursor, its
# four repeat modes, its deterministic shuffle and its pica-backed loaders).
# Read-only, same rule as the four above: the pin owns the queue's semantics
# and the wire of its save image (weaver/docs/FORMAT.md), leafos is a client.
# The retired C catalog and user TUs used weaver.h for the transport and the
# PLAYLISTS (v0.15.0 — a playlist is a list of the same 6-byte entries and
# plays by loading into a queue, so there is one ordering concept). No local
# C consumer remains: this tree keeps the pin in the build so weaver's own
# suites below still prove the queue's order from the pin's parser.
#
# weaver's CMakeLists registers its own suites unconditionally (queue, cursor,
# persist, load_pica, library-purity), the same way pica's does: the dependency
# proving itself before leafos consumes it, offline, from this pin.
set(LEAFOS_WEAVER_DIR "${LEAFOS_KIN_ENGINES_DIR}/weaver")
if(NOT EXISTS "${LEAFOS_WEAVER_DIR}/CMakeLists.txt")
  message(FATAL_ERROR
    "kin-engines pin missing weaver: ${LEAFOS_WEAVER_DIR}/CMakeLists.txt not found.\n"
    "  Fetch the pin:  git submodule update --init --recursive\n"
    "  Or point at a checkout:  -DLEAFOS_KIN_ENGINES_DIR=/path/to/kin-engines")
endif()
add_subdirectory("${LEAFOS_WEAVER_DIR}" "${CMAKE_BINARY_DIR}/weaver-build")

# ── THE C CORE IS RETIRED ────────────────────────────────────────────────
# Every product C TU under src/ (tick, state, nav, pack, text, draw, pen,
# sketch, wasm_bridge, the arithmetic kit and the components) was deleted in
# the cutover. There is no libleafos_core.a to link and no leafOS C test
# target: the AS World and the published core wasm are the authority, and
# the node suite proves them. The family subdirectories above stay: each
# pinned repo registers its OWN CTest rows, which are the dependency
# proving itself from the pin, and they are counted by scripts/gate.sh.
# Removing a row whose C subject was deleted is not a weakened gate — the
# exact registered-row assertion stays, with its new count.

enable_testing()
if(NOT LEAFOS_CORE_WASM AND LEAFOS_HOST_TOOLS)
  # ── THE SYNTHETIC HISTORY FIXTURE (docs/RADIAL_OS.md §14) ────────────────
  # tests/fixtures/history.synthetic.bin is an LU01 user image with SEVEN
  # FABRICATED listening sessions whose bytes were written by DRIVING the pinned
  # wasm module (dist/leafos-core.wasm) through tests/fixtures/history.synthetic.json
  # — the core's own lk_wasm_user_save, no CRC or layout re-implemented here.
  # This row is the artefact's LOCK. scripts/stamp-history-fixture.mjs --check
  # first checks the CONTENT KEY in tests/fixtures/history.synthetic.json (spec,
  # generator, dist/leafos-core.wasm, pinned pack) and the image sha256 pin. The
  # generator's 108,000-tick --check proof is MEMOIZED under build/ by the BYTES
  # of every input; the first check (or any input change) drives the generator,
  # a repeat over unchanged bytes re-verifies the committed fixture against the
  # cached result and skips only the ticks. A stale key or a drifted blob fails
  # HERE, and the refusal names `node scripts/stamp-history-fixture.mjs --write`
  # — the only writer. The gate never re-stamps: the v0.36.0 post-release gate
  # did, and dirtied a tracked file in the release commit's tree. A miss may
  # spend ~62 s proving the image is still deterministic, but it changes no
  # tracked file.
  #
  # It needs NODE (it drives the published wasm), which is hosted and separate
  # from the C toolchain. A missing node is not a silent skip: under CI it is a
  # configure FAILURE (LEAFOS §8 F16 — a gate that cannot run must not read as
  # one that passed); locally it is a status line and the row is simply absent.
  find_program(LEAFOS_NODE node)
  if(LEAFOS_NODE)
    add_test(NAME history-fixture
      COMMAND "${LEAFOS_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/stamp-history-fixture.mjs" --check)
  elseif(DEFINED ENV{CI})
    message(FATAL_ERROR
      "node not found: the history-fixture gate (docs/RADIAL_OS.md §14) cannot run.\n"
      "  Install node, or unset CI to configure without it (the row is then absent).")
  else()
    message(STATUS "leafos: node not found — the history-fixture ctest row is absent")
  endif()
endif()

# The C wasm module is gone with its source list. A configure that asks for
# LEAFOS_CORE_WASM must FAIL here rather than build an object list whose
# lk_wasm_* symbols have no producer: no unresolved symbol may be ignored,
# and no target may quietly ship from an empty source list. The published
# artefact in dist/ is the pinned release bytes; its rebuild path is a
# separate lane and is NOT performed by this gate.
if(LEAFOS_CORE_WASM)
  message(FATAL_ERROR
    "LEAFOS_CORE_WASM=ON has no C sources: the C core was retired in the cutover.\n"
    "  The AS World and the published dist/leafos-core.wasm are the core authority.")
endif()
