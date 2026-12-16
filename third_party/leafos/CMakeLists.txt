# leafos — the deterministic KIN OS core (LEAFOS S2).
#
# One CMake root => one compile_commands.json (same shape as gyrfalcon).
# Native build needs only cmake + host cc; flags clone gyrfalcon
# (freestanding, no FP, warnings are errors). Gyrfalcon and nautilus are
# read-only dependencies: they are PULLED IN BY PIN from the kin-engines
# repository (third_party/kin-engines, a git submodule pinned to the latest
# commit whose gyrfalcon gate is green — never a branch tip, never chosen for
# its tag) — never vendored here, never edited here. The pin is the entire
# cross-repo surface (REPO_TOPOLOGY §2: "the op table is the only cross-repo API").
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
# (so `LEAFOS_KIN_ENGINES_DIR=/path npm test` points the native build AND
# scripts/build-leafos-wasm.mjs at one checkout) to build against a checkout
# that is not the submodule (CI caches one; a developer may point at a local
# clone). A non-default path is UNPINNED: local integration only.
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
# absolute-slider front-end the wheel path runs on (src/wheel.c). Read-only,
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

# The navigation view is leafos-owned: as/pages/*.ts is the authority and
# tools/gen-nav-registry.mjs generates include/leafos/leafos_nav.h and
# src/nav.generated.c from it. No submodule directory or include path is
# needed for routing any more; the gate regenerates and checks both files.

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
# and the parser, leafos is a client and never a second implementation
# (src/pack.c is the only TU that includes <pica/pica.h>). This is the
# add_subdirectory the contract names: consume pica's headers and its reader,
# never a vendored copy.
#
# The mount contract is 150 lines in src/pack.c; what pica brings is the v2
# parser, the typed accessors and the release-art section (§7.5 — the two
# artefacts, RGB444 undithered, addressed per release).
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
# src/pack.c includes <weaver/weaver.h> for the transport and src/user.c includes
# it for the PLAYLISTS (v0.15.0 — a playlist is a list of the same 6-byte
# entries and plays by loading into a queue, so there is one ordering concept),
# and neither defines an order of its own: weaver's loaders read the catalog
# THROUGH pica, so the queue's order is the pin's parser's answer, not a second
# enumeration written here. (src/pack.c's own header comment still says it is
# "the one TU" that includes weaver.h; that sentence is one TU stale and this
# stage's contract excluded src/pack.c, so it is not edited from here.)
#
# WHAT THIS REPLACES: `sel = (sel + 1) % crate.count` in src/input.c, the
# arithmetic that made PLAYING's next/prev walk ALBUMS because crate.count
# counts releases. The queue is loaded per release (weaver_load_release), so
# next/prev now walk the tracks of the album you are on and cannot leave it.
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

set(LEAFOS_CORE_SOURCES
  src/tick.c
  src/pack.c
  src/input.c
  src/playback.c
  src/prng.c
  src/registry.c
  src/screens.c
  src/layers.c
  src/motion.c
  src/transition.c
  src/ease_q16.c
  src/math.c
  src/hsb.c
  src/spring.c
  src/vec2.c
  # lk_pen (include/leafos/leafos_pen.h): the drawing pen as WIRE STATE. In the
  # core rather than in a test, because it is the vocabulary the 26
  # lk_cpaint_solid call sites migrate onto (a separate item): it emits the
  # pin's own ops (fill/no_fill/stroke/no_stroke/push/pop 0x45-0x4A and
  # ring/arc/ellipse/polygon 0x4B-0x4E) and draws nothing itself. Integer only,
  # no heap, no float — it is a producer, like src/vec2.c is arithmetic.
  src/pen.c
  # lk_sketch (include/leafos/leafos_sketch.h): the p5-shaped verbs, the pen made
  # IMPLICIT — a page hook is `void draw(lk_core *)` and calls lk_fill/lk_stroke/
  # lk_wedge/lk_arc with no pen argument. It is a WRAPPER over the kit above
  # (every verb is a two-line call to lk_pen_*) plus the ops buffer it owns in
  # the core's arena tail (leafos_core.h lk_sketch_mem, LK_SKETCH_ARENA_BYTES),
  # which is why it is in the core and not in a test: a page must not be able to
  # invent a second pen, and the buffer is per-core like the canvas itself.
  # src/sketch.c static-asserts the whole arena tail.
  src/sketch.c
  # THE STATE CHANNEL (src/state.c): the pin's state_core (0xC9) TLV record,
  # built from lk_core in every tick, plus the shell's state_host (0xCB) lane
  # at its tail. In the core and not in the bridge because the record is a
  # function of lk_core — two cores in one process must not share a lane — and
  # because the bytes a sketch reads must describe the state the frame drew.
  src/state.c
  # The C compatibility view: tables generated from the AS page declarations,
  # plus the integer resolver/stack that reads them. Native hosts keep the
  # same bytes; the AS router owns the decision when a guest is attached.
  src/nav.generated.c
  src/nav.c
  # lk_image (include/leafos/leafos_image.h): p5.Image's object model as a C
  # handle — a BORROWED buffer, w/h/format/stride describing it, and the four
  # verbs the cover path needs (at/put/region/touch/draw). In the core rather
  # than in a test because it draws into the core's one canvas and quantises
  # with the core's dither token; it owns no bytes and allocates nothing.
  src/image.c
  src/draw.c
  # THE MEDALLION COMPONENT: cover binding / snapshot resample / row band /
  # hub blit, the angle and circle predicates, the rotating snapshot blit and
  # the one centre composer. Moved verbatim out of draw.c, layers.c and
  # radial.c; the declarations and every frame byte stayed where they were.
  src/components/medallion.c
  # The C screen pages were RETIRED after the AS cutover (docs/GRAPHICS_API.md
  # §7). Only their state/cursor verbs remain in the shipped core; the AS
  # World sketch owns the picture through lk_wasm_replay_ops. No host-only
  # C page painters remain: UI frames are no longer byte-pinned here.
  src/screens/state.c
  src/save.c
  # TYPED SETTINGS (include/leafos/leafos_settings.h, src/settings.c): one
  # table row per key, one byte slot in lk_core, no new door per setting.
  src/settings.c
  # THE WIRE AUTHORITY (include/leafos/leafos_wire.h): little-endian u16/u32
  # and CRC-32 shared by the two frozen images (src/save.c LK01, src/user.c LU01).
  src/wire.c
  src/cost.c
  src/wheel.c
  src/cd.c
  src/text.c
  src/text_raster.c
  # At wire v7 gyrfalcon compiles Sepia's two TUs into its own archive, so
  # this core links them once through gyrfalcon in BOTH builds. Listing them
  # here too gives wasm-ld two definitions of every sepia_* symbol.
  src/user.c
  # THE WIRE DOORS (include/leafos/leafos_wasm.h, src/wasm_bridge.c): ONE TU for
  # the module and for a native build, because the clamping and the refusal
  # names must not exist twice. In the module it binds its own static arena
  # (lk_wasm_init); natively it compiles WITHOUT that arena (the g_arena block
  # and lk_wasm_init are behind __wasm__ inside the TU, and scripts/gate.sh
  # proves the 307,712 B symbol is absent from this archive) and is bound to a
  # CALLER's core by lk_wasm_attach. Listed once, here: the wasm object list
  # below no longer names it, so the two builds cannot compile different
  # subsets of the source lists.
  src/wasm_bridge.c
)

add_library(leafos_core STATIC
  ${LEAFOS_CORE_SOURCES}
)

target_include_directories(leafos_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  # src/screens, for layout.h: live sources such as src/layers.c still include
  # it. screens/ is a subdirectory, so the path has to be named.
  "${CMAKE_CURRENT_SOURCE_DIR}/src/screens"
  "${LEAFOS_SEPIA_DIR}/include"
)
# gyrfalcon (renderer) + nautilus (nt_wheel: the absolute-slider front-end,
# nt_polar_i: the standalone polar model) + morpho (the CD face effect).
# They travel with their include dirs, so this is also how src/*.c sees
# <nautilus/nt_wheel.h> and <morpho/mg_cd_effect.h>. Navigation is local now.
target_link_libraries(leafos_core PUBLIC gyrfalcon nautilus morpho)
# pica travels with its include dir, so src/pack.c sees <pica/pica.h>. Under
# wasm this archive cannot be linked at all (this toolchain's ranlib cannot
# index wasm objects — see the nautilus note below), so the module compiles
# pica's three integer TUs as an OBJECT target instead: same sources, same
# header, one parser.
#
# weaver is linked the same way and for the same reason (see weaver_wasm
# below). Its include dir is all src/pack.c needs besides the archive.
if(NOT LEAFOS_CORE_WASM)
  target_link_libraries(leafos_core PUBLIC pica weaver)
else()
  target_include_directories(leafos_core PUBLIC "${LEAFOS_WEAVER_DIR}/include")
endif()

# The one TU that type-puns the opaque wheel storage in lk_core (see
# src/wheel.c "STORAGE"): tell the optimiser that the int32_t words and the
# nt_wheel_t overlay really do alias, so the pun is not a miscompile risk.
set_source_files_properties(src/wheel.c PROPERTIES COMPILE_OPTIONS
  "-fno-strict-aliasing")

# ── HOW A HOSTED TEST TARGET IS DECLARED: two calls, each one line ────────
# A test binary used to cost four commands here (add_executable, the include
# dirs, the compile definitions, the link libraries) copied per target, and
# the copy could drift — one suite's include list stopping one path short of
# its twin's and nothing saying so. Now the shape is stated once, and a
# target that differs from it says HOW it differs and nothing else.
#
# The rows are still registered in the second region, because `ctest -N`
# numbering is the order of the add_test calls and the suites are grouped by
# subject there, not by where their binary is declared. leafos_gate_suite()
# is the shape that repeats (a suite registers one row per `--gate <name>`);
# a row that is not that shape stays a plain add_test, next to its comment.
#
# INCLUDES ARE SOURCE-ROOT RELATIVE. Every target names the same four words
# (`tests include include/leafos src`), so a call site says those and the
# helper prefixes them; this runs in the CALLER's scope, so
# ${CMAKE_CURRENT_SOURCE_DIR} is the directory this file is in.
#
# DEFINES ARE EXPANDED BY THE CALLER. Arguments are evaluated at the call
# site, so `LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"` is the
# pin's path, baked in by the caller, and not a function-local re-derivation.
# That is the CMake scoping trap this avoids: a function body sees only its
# own scope plus the parent's, so everything a target needs arrives in ARGV
# and NOTHING is read implicitly. An unrecognised argument is a hard error —
# `INCLUDE` instead of `INCLUDES` must not build a target with no paths.
function(leafos_test name)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "SOURCES;INCLUDES;DEFINES;LIBS")
  if(arg_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "leafos_test(${name}): unrecognised argument(s) '${arg_UNPARSED_ARGUMENTS}'"
      " — expected SOURCES, INCLUDES, DEFINES, LIBS")
  endif()
  if(NOT arg_SOURCES)
    message(FATAL_ERROR "leafos_test(${name}): SOURCES is required")
  endif()
  add_executable(${name} ${arg_SOURCES})
  if(arg_INCLUDES)
    set(dirs "")
    foreach(inc IN LISTS arg_INCLUDES)
      list(APPEND dirs "${CMAKE_CURRENT_SOURCE_DIR}/${inc}")
    endforeach()
    target_include_directories(${name} PRIVATE ${dirs})
  endif()
  if(arg_DEFINES)
    target_compile_definitions(${name} PRIVATE ${arg_DEFINES})
  endif()
  if(arg_LIBS)
    target_link_libraries(${name} PRIVATE ${arg_LIBS})
  endif()
endfunction()

# leafos_gate_suite(<target> [PREFIX <p>] <gate> ...) — the row shape that
# repeats: `add_test(NAME <p><gate> COMMAND <target> --gate <gate>)`. PREFIX
# exists for the pack gate alone, whose rows are named `pack-<gate>` while the
# binary's gate word is `<gate>`; that exception is stated at the call site
# instead of being guessed here. Rows keep the order they are named in, which
# is the ctest numbering.
function(leafos_gate_suite target)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "PREFIX" "")
  if(NOT arg_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "leafos_gate_suite(${target}): no gate names given")
  endif()
  foreach(gate IN LISTS arg_UNPARSED_ARGUMENTS)
    add_test(NAME ${arg_PREFIX}${gate} COMMAND ${target} --gate ${gate})
  endforeach()
endfunction()

# Native golden-frame runner (the thing tests/leafos-text-runs.test.mjs drives).
# Skipped under a wasm configuration: hosted executables cannot link there.
if(NOT LEAFOS_CORE_WASM AND LEAFOS_HOST_TOOLS)
  # Host-only KDP store bank for the three art blits (src/sketch.c): the
  # freestanding image must not carry 263 KiB of resource payload. A real
  # caller installs its own store through lk_sketch_res_store.
  target_compile_definitions(leafos_core PUBLIC LEAFOS_HOST_RESOURCE_STORE=1)
  # host/ is here and on no other target: the runner links the host clock.
  # The pack-state check inside it reads the PIN's fixture image.
  leafos_test(leafos-core-tests
    SOURCES tests/test_core.c tests/scenes_core.c tests/scenes_expect.c
    INCLUDES tests include include/leafos src host
    DEFINES LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)

  # The subjects test_core.c used to carry in one main(), now one binary each:
  # the event wire and wheel, the text layout and PLAYING rows, the pack/user/
  # handshake state checks, the status band and navigation, and the PLAYING
  # transport/medallion/cover/overlay rows. tests/core_fixture.h is the one
  # definition of the shared arenas and cover source. The rows are registered
  # below, beside the core rows.
  leafos_test(leafos-core-input-tests
    SOURCES tests/test_core_input.c tests/scenes_core.c tests/scenes_expect.c
    INCLUDES tests include include/leafos src host
    LIBS leafos_core)

  leafos_test(leafos-core-text-tests
    SOURCES tests/test_core_text.c tests/scenes_core.c tests/scenes_expect.c
    INCLUDES tests include include/leafos src host
    LIBS leafos_core)

  leafos_test(leafos-core-pack-tests
    SOURCES tests/test_core_pack.c
    INCLUDES tests include include/leafos src host
    DEFINES LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)

  leafos_test(leafos-core-status-tests
    SOURCES tests/test_core_status.c
    INCLUDES tests include include/leafos src host
    LIBS leafos_core)

  leafos_test(leafos-core-playing-tests
    SOURCES tests/test_core_playing.c
    INCLUDES tests include include/leafos src host
    LIBS leafos_core)

  # kin-emu-core: lookable dump host for core frames (new dir — the S1
  # dumper under gyrfalcon/tools/kin-emu is untouched by this slice).
  add_executable(kin-emu-core tools/kin-emu-core/main.c tests/scenes_core.c
                 tests/scenes_expect.c)
  target_include_directories(kin-emu-core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/host"
  )
  target_link_libraries(kin-emu-core PRIVATE leafos_core)

  # tools/textpreview: the "look at it" host program for the MSDF sampler.
  # Host-only by rule (tools/README.md rule 1: never linked into firmware),
  # and deliberately NOT a test: it writes a PPM a human looks at.
  add_executable(textpreview tools/textpreview/main.c)
  target_include_directories(textpreview PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_link_libraries(textpreview PRIVATE leafos_core)

  # The text gates: one binary per surface. The ABI gate needs its own TU
  # (it compiles a generated table beside lk_text_metrics.h); the raster gates
  # share one binary and are registered one per CTest entry below.
  leafos_test(leafos-text-abi-tests
    SOURCES tests/test_text_abi.c
    INCLUDES tests include include/leafos
    LIBS leafos_core)

  # The spring primitive: second-order motion, and the first-order defect it
  # replaces. Standalone so it needs no core state — it is pure arithmetic.
  leafos_test(leafos-spring-tests
    SOURCES tests/test_spring.c
    INCLUDES include include/leafos
    LIBS leafos_core)

  # E1 attach (tests/test_adopt.c): the wire doors bound to a CALLER's core.
  # It links the NATIVE build of src/wasm_bridge.c — proving at link time that
  # the TU compiles without its arena and without gyrfalcon's test-only colour
  # scenes — and it is the only row that drives lk_wasm_attach/lk_wasm_detach,
  # which are not wasm exports by design.
  leafos_test(leafos-adopt-tests
    SOURCES tests/test_adopt.c
    INCLUDES include include/leafos
    LIBS leafos_core)

  # The integer math kit: clamp / lerp / norm / map / isqrt / fract / atan2 /
  # lerp_color / 1-D noise. Standalone like the spring suite — it is pure
  # arithmetic over no core state, so the "look at it" tools and the firmware
  # share one implementation and one proof. atan2 comes here because it is
  # implemented AGAINST lk_bam_sincos (the renderer's one sine table), so the
  # inverse cannot disagree with the forward transform.
  leafos_test(leafos-math-tests
    SOURCES tests/test_math.c
    INCLUDES include include/leafos
    LIBS leafos_core)

  # HSB colour (docs: include/leafos/leafos_hsb.h): the six-sector projection,
  # its inverse, and the HUE-AWARE lerp. Standalone like the math and spring
  # suites — it is pure arithmetic over no core state, so it borrows
  # lk_clamp/lk_lerp_q16 from the same kit instead of owning a second copy and
  # proves the one claim lk_lerp_color cannot make: a two-colour fade travels
  # through HUE (red -> 64000 at t=0.5 lands near the turn, not at the linear
  # midpoint 32000) instead of through grey.
  leafos_test(leafos-hsb-tests
    SOURCES tests/test_hsb.c
    INCLUDES include include/leafos
    LIBS leafos_core)

  # The Q16 2-D vector kit (include/leafos/leafos_vec2.h): add/sub/scale/dot,
  # mag via lk_isqrt, heading via lk_atan2_bam, rotate via lk_bam_sincos, lerp
  # via lk_lerp_q16. Standalone like the math, spring and HSB suites — it is
  # pure arithmetic over no core state (value in, value out, no allocation), and
  # it OWNS no arithmetic of its own: every square root, sine, angle and Q16
  # multiply it uses is the math kit's, which is why vec2-gate measures the
  # round-trip error it actually meets instead of restating the table's bound.
  leafos_test(leafos-vec2-tests
    SOURCES tests/test_vec2.c
    INCLUDES include include/leafos
    LIBS leafos_core)

  # lk_pen (include/leafos/leafos_pen.h, src/pen.c): the drawing pen as WIRE
  # STATE. It links leafos_core because the pen's whole job is to call the pin's
  # generated emitters — the frame it produces is executed by gfx_exec_frame and
  # compared with the direct c_* path, byte for byte, so this binary is the one
  # place the pen's "emits, does not simulate" claim is measured. gyrfalcon's
  # include dirs (including ops/generated) travel through leafos_core's PUBLIC
  # dependency, so no path is restated here.
  leafos_test(leafos-pen-tests
    SOURCES tests/test_pen.c
    INCLUDES tests include include/leafos
    LIBS leafos_core)

  # THE 8-BIT PEN COLOUR (leafos_pen.h lk_pen_rgb888, the wire's pen_rgb888 op
  # 83). A SECOND binary, not a gate inside the suite above, because its claim
  # is a comparison between two PRODUCERS of the same frame — the frozen u16
  # field of `fill`/`stroke` and op 83's four u8 channels — and a failure here
  # has to name which of the two moved the pixels. It links leafos_core for the
  # same reason the pen suite does: gyrfalcon's include dirs (ops/generated
  # included) travel through leafos_core's PUBLIC dependency, so no path is
  # restated here.
  leafos_test(leafos-pen-rgb888-tests
    SOURCES tests/test_pen_rgb888.c
    INCLUDES tests include include/leafos
    LIBS leafos_core)

  # THE STATE CHANNEL (leafos_core.h, src/state.c): the record the core emits
  # in every tick, and the shell's lane at its tail. It walks the bytes with the
  # PIN's own gfx_record_* readers (gyrfalcon_ops.h travels through
  # leafos_core's PUBLIC dependency), so "the record is the wire's" is measured
  # against one implementation rather than against a second decoder here.
  leafos_test(leafos-state-tests
    SOURCES tests/test_state.c
    INCLUDES tests include include/leafos
    LIBS leafos_core)

  # lk_sketch (include/leafos/leafos_sketch.h, src/sketch.c): the p5-shaped
  # verbs over the pen's wire ops. It links leafos_core because the sketch's
  # state IS the core's arena tail and its flush executes into the core's
  # canvas — the bytes it emits and the pixels they draw are the two halves of
  # the claim this binary measures, and neither exists without a core. It needs
  # no gyrfalcon include path restated: those travel through leafos_core's
  # PUBLIC dependency.
  leafos_test(leafos-sketch-tests
    SOURCES tests/test_sketch.c
    INCLUDES tests include include/leafos
    LIBS leafos_core)

  # text-wire (tests/test_text_wire.c): the text façade's WIRE half — one
  # `text` op (0x06) per upright glyph run, one `text_angle` (0xC2) per rotated
  # one, plus one `font_face` per segment, and the proof that executing the
  # segment into a copy of the canvas moves no pixel (the pinned executor
  # refuses 0x06 BY NAME for its size and 0xC2 for the rotated-text verb it
  # does not have). It needs a
  # core (the seam writes into the core's sketch region and the atlas/metrics
  # binding is the core's) and no src/ include path: every symbol it reads is a
  # published one.
  leafos_test(leafos-text-wire-tests
    SOURCES tests/test_text_wire.c
    INCLUDES tests include include/leafos
    LIBS leafos_core)

  # tests/scenes_expect.c names the CD preset the cd_hover row arms (src/cd.h),
  # the same way every other test target sees src/.
  leafos_test(leafos-text-raster-tests
    SOURCES tests/test_text_raster.c tests/scenes_expect.c
    INCLUDES tests include include/leafos src
    LIBS leafos_core)

  # The MSDF outline band reads the COMMITTED Book artefact, so this gate
  # owns its own CTest row: em 8 and em 32 must measure the same requested
  # screen band width from atlas.rgb, and the one v6 style record must be the
  # only source of the band's ink. No generated font or second rasteriser.
  leafos_test(leafos-text-stroke-tests
    SOURCES tests/test_text_stroke.c
    INCLUDES tests include include/leafos src
    DEFINES LEAFOS_SRCDIR="${CMAKE_CURRENT_SOURCE_DIR}"
    LIBS leafos_core)

  # The style surface (styles/leafos.styles.json, tools/genstyles): T1 is
  # additive — no screen reads the generated header yet (that migration is
  # T2) — so this TU only proves the table compiles and its relations hold.
  # tests/test_styles.c includes include/leafos/leafos_styles.h and
  # static-asserts the geometry/em/alpha relations, so a nonsensical style
  # is a COMPILE error here, not a wrong frame later. Header-only: links
  # nothing, measures nothing, owns no state.
  # The BROWSE grid gates: one binary for the cursor-grid model, the
  # save round-trip in place of crate.selected, and the render contract
  # (52 px tiles in the inscribed square, cursor accented).
  # The pack gate inside it reads the PIN's fixture image (committed in the
  # submodule, no network), so the checkout path is baked in like the no-magic
  # gate's root.
  leafos_test(leafos-browse-tests
    SOURCES tests/test_browse.c
    INCLUDES tests include include/leafos src
    DEFINES LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)

  # The generated page/link table's own gate: the C side consumes the rows
  # generated from the AS pages while lk_nav_resolve/lk_nav_stack read them.
  leafos_test(leafos-nav-tests
    SOURCES tests/test_nav.c
    INCLUDES tests include include/leafos src
    LIBS leafos_core)

  # The REACH gate (v0.12.5): the one BROWSE suite that MOVES the cursor
  # instead of setting it. Every gate above parks the cursor with
  # lk_browse_set, which is exactly how a wheel that could not leave row 0
  # shipped: the model was proved and the input was not (GROUNDWORK §10). This
  # binary drives LK_EV_ROTATE through lk_tick one detent at a time and
  # requires cells 0..count-1 to be reached exactly once, each one visible in
  # the model AND inside the drawn 3-row window AND under its own centre
  # pixel — for the SHIPPED catalogue (the pinned fixture, ten releases), a
  # 4-cell grid and a 13-cell odd tail, plus the unmounted and empty crates.
  # It reads the pinned image for the same reason the pack gate does: the
  # shipped count must be the fixture's answer, not a literal.
  leafos_test(leafos-reach-tests
    SOURCES tests/test_browse_reach.c
    INCLUDES tests include include/leafos src
    DEFINES LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)

  # THE SCREEN PAGE TABLE'S OWN GATE (tests/test_screen_table.c): every
  # LK_SCREEN_* id has a row through `lk_page`, every row carries a name and its
  # cursor readback, every row draws exactly one face (`draw` OR a legacy pass —
  # a row with neither is a blank screen), and an id past the enum answers NULL.
  # The table's element count is not checked here: it is a `_Static_assert` in
  # src/screens/table.h, because that is the compiler's half. Own binary rather
  # than a gate inside another suite because the table is the subject and its
  # one accessor is the whole surface. It includes screens/table.h, so it needs
  # the src/ include path below.
  leafos_test(leafos-screen-table-tests
    SOURCES tests/test_screen_table.c
    INCLUDES tests include include/leafos src
    LIBS leafos_core)
  add_test(NAME screen-table COMMAND leafos-screen-table-tests)

  # The fixture pack lives in the pin, the atlas is synthetic (built in the
  # test): the only baked paths are the repo root and the pin, so the binary
  # works from any working directory.
  leafos_test(leafos-transport-wire-tests
    SOURCES tests/test_transport_wire.c
    INCLUDES tests include include/leafos src
    DEFINES LEAFOS_SRCDIR="${CMAKE_CURRENT_SOURCE_DIR}"
            LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)

  # The mounted catalog (leafos_pack.h, src/pack.c): the bind, the release
  # enumeration, the two draw sites and every refusal. It reads the PINNED
  # fixture pack (the pin's fixtures/catalog.seed.pack, committed above it in
  # the submodule) so the gate runs with no network, and it binds the real
  # baked face (fonts/ppneuemontreal-book) only for the two review frames.
  # Paths are baked from the source root so the binary works from any working
  # directory: the fixture pack lives in the pin, the face and atlas in this
  # repo (both committed).
  leafos_test(leafos-pack-tests
    SOURCES tests/test_pack_bind.c tests/scenes_expect.c
    INCLUDES tests include include/leafos src fonts/ppneuemontreal-book
    DEFINES LEAFOS_SRCDIR="${CMAKE_CURRENT_SOURCE_DIR}"
            LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)

  # lk_image (include/leafos/leafos_image.h, src/image.c): the handle, the pixel,
  # the rectangle and the draw. One row, claims named in its CHECK text —
  # the RGB444 expansion against two independent formulas, put/at round-trips
  # plus the commit that makes a put reach the panel flush, a rectangle out of a
  # PADDED source, lk_image_draw of the pack's own MEDALLION byte-identical to
  # what lk_pack_draw_medallion draws from the same bytes, and a 240x240 RGB222
  # cover binding through the handle exactly as it binds by raw pointer. It
  # mounts the same PINNED fixture pack the pack gate does (committed in the
  # submodule, no network), so "the same bytes" means the shipped art.
  leafos_test(leafos-image-tests
    SOURCES tests/test_image.c
    INCLUDES tests include include/leafos src
    DEFINES LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)

  # The no-magic gate reads the tree at runtime: the source root is baked in
  # so the binary works from any working directory, and ctest also runs it
  # from the source root (the allowlist path is resolved the same way). No
  # LIBS: this suite is header-only and links nothing.
  leafos_test(leafos-styles-tests
    SOURCES tests/test_styles.c
    INCLUDES include include/leafos
    DEFINES LEAFOS_SRCDIR="${CMAKE_CURRENT_SOURCE_DIR}")
endif()

enable_testing()
if(NOT LEAFOS_CORE_WASM AND LEAFOS_HOST_TOOLS)
  # ── the old golden row and everything else, as TWO rows ────────────────
  # golden-frames-core now runs only the D5 checks: its 14 scene hashes and
  # the bound PLAYING/PAUSED pins were C-page pictures and were retired with
  # those pages. The row has no skip code and is enforced in every mode.
  # core-gate owns every property and invariant and also has no skip code.
  add_test(NAME golden-frames-core COMMAND leafos-core-tests --gate design)
  add_test(NAME core-gate COMMAND leafos-core-tests --gate status)
  # THE TABLE'S OWN ROW. Every committed frame in this tree is now ONE row in
  # tests/scenes_expect.c, so the table can be wrong in ways no single gate
  # would notice: a duplicate name, an unanswered number, a scene with no op
  # stream, or a scene registry that drifted from the rows it names. This row
  # checks the table against itself and against both registries, and it never
  # reads LEAFOS_DESIGN_GOLDENS — the table's shape is not a design change.
  add_test(NAME scenes-expect-table COMMAND leafos-core-tests --gate expect)
  # The rows split out of test_core.c by subject. Each binary runs its whole
  # subject with no gate word, the way the other one-row suites do.
  add_test(NAME core-input-gate COMMAND leafos-core-input-tests)
  add_test(NAME core-text-gate COMMAND leafos-core-text-tests)
  add_test(NAME core-pack-gate COMMAND leafos-core-pack-tests)
  add_test(NAME core-status-gate COMMAND leafos-core-status-tests)
  add_test(NAME core-playing-gate COMMAND leafos-core-playing-tests)
  # ── text: the record, then the sampler (docs/GLYPH_RUN.md §5) ──────────
  # text-metrics-abi is the compile-time gate that keeps the generated record
  # and lk_text_metrics.h identical; the rest prove the pixel path.
  add_test(NAME text-metrics-abi COMMAND leafos-text-abi-tests)
  add_test(NAME text-stroke-band COMMAND leafos-text-stroke-tests)
  # The style-surface gate: the generated header compiles and its range
  # asserts hold (a nonsensical style fails the build, not a frame).
  # image-gate: lk_image is a REPLACEMENT for the pack's medallion decode, not a
  # second path — the gate draws the pack's own 176x176 RGB444 MEDALLION through
  # lk_image_draw and compares it with lk_pack_draw_medallion's output byte for
  # byte inside the image's own square. The sampler's clamped rim lies outside
  # that square and is a different drawing path, not part of the comparison.
  add_test(NAME image-gate COMMAND leafos-image-tests)
  add_test(NAME spring-gate COMMAND leafos-spring-tests)
  # adopt-gate: one core per process. attach binds a caller's core and the doors
  # draw into IT (the drawn segment is read back through the caller's own
  # lk_sketch_frame pointer, and a wheel sweep moves the caller's odometer); a
  # second attach, and an attach after the init path bound the slot, are refused
  # BY NAME; detach leaves every compiled door refusing, with the core still the
  # caller's. scripts/gate.sh's nm row is the other half: the native archive
  # carries lk_wasm_attach and no g_arena/lk_wasm_init.
  add_test(NAME adopt-gate COMMAND leafos-adopt-tests)
  add_test(NAME math-gate COMMAND leafos-math-tests)
  add_test(NAME hsb-gate COMMAND leafos-hsb-tests)
  add_test(NAME vec2-gate COMMAND leafos-vec2-tests)
  # pen-gate: the pen EMITS the pin's state ops (0x45-0x4A) and the four draws
  # that consume them (0x4B-0x4E), and the frame those ops draw is
  # BYTE-IDENTICAL to the same scene drawn with explicit colours. It also pins
  # the four rules that make the pen a vocabulary: a balanced push/pop restores
  # exactly, fill off draws no ellipse/polygon pixel, stroke off draws no
  # ring/arc pixel (and a weight change never enables it), and the DEFAULT pen
  # is fill ON / stroke OFF, so a sketch may draw before it sets a pen.
  add_test(NAME pen-gate COMMAND leafos-pen-tests)
  # pen-rgb888-identical: for any colour an RGB565 word can express, the 8-bit
  # pen (op 83) must draw the SAME frame the 565 setter draws — the RGB888 work
  # buffer, the RGB222 panel bytes and the hash — compared against the OLD PATH
  # in an independent canvas, not against itself. It also sweeps all 65,536
  # words on the producer's side, pins the argument order to the ops table's
  # (which, r, g, b), and measures the two limits the op has: it enables
  # nothing, and the stroke mirror does not hold an 8-bit ink.
  add_test(NAME pen-rgb888-identical COMMAND leafos-pen-rgb888-tests)
  # state-gate: the core emits the pin's state_core lane itself, the values are
  # the core's own readers, and the shell's state_host lane cannot reach the
  # core's half.
  add_test(NAME state-gate COMMAND leafos-state-tests)
  # motion-gate: the core-owned two-slot registry, retarget from current value
  # and velocity, cancel/mask, and the third motion_state lane including the
  # shell append that must preserve it.
  leafos_test(leafos-motion-tests
    SOURCES tests/test_motion_state.c
    INCLUDES tests include include/leafos src
    LIBS leafos_core)
  add_test(NAME motion-gate COMMAND leafos-motion-tests)
  # sketch-ops: the p5-shaped verbs emit EXACTLY the bytes the pen kit emits for
  # the same picture (compared against a writer built by hand, not against
  # themselves), a segment with no content ops costs nothing, an immediate draw
  # before a flush lands UNDER the segment's ops and one after lands OVER, and a
  # forced FULL flushes-and-retries into the same pixels an unbuffered build
  # draws.
  add_test(NAME sketch-ops COMMAND leafos-sketch-tests)

  # text-wire: the six rows tests/test_text_wire.c owns. Each is its own CTest
  # entry so a red names the half that broke — the emitted ops, the executor's
  # counted refusal, the face declaration, the two counted losses, the segment
  # the text joined, or determinism.
  leafos_gate_suite(leafos-text-wire-tests
    text-wire-ops text-wire-execute text-wire-face
    text-wire-losses text-wire-segment text-wire-determinism)

  # HOME's band parity is gone with the retired C page painter: it needed
  # lk_home_ring, which only frame_proof.c defined. The engine's shape-drawing
  # scenes remain proven in gyrfalcon's own suite.

  # THE FIVE WHOLE-FRAME PARITY ROWS ARE GONE. They were written to prove the
  # SCREEN page migration moved no pixel; when the legacy pass pipeline was
  # deleted there was nothing left to diff against, so the frame numbers became
  # historical constants and five CTest rows started failing on unrelated UI
  # work (their confinement arms pinned HOME's, PLAYING's and BROWSE's frames
  # by value). The UI is being redesigned around op streams now, so freezing
  # its pixels would freeze the design. What replaces them: the op-surface and
  # op-table checks below, and the native-vs-wasm determinism gate in the
  # release lane (tests/release/leafos-wasm.test.mjs). No row here pins a frame.

  add_test(NAME styles-header COMMAND leafos-styles-tests)
  # T2: the no-magic gate — fails on a NEW hardcoded visual literal in the
  # migrated surfaces and on a stale baseline entry. It scans sources at
  # runtime against tests/style-allowlist.json (see tests/test_styles.c).
  add_test(NAME style-no-magic COMMAND leafos-styles-tests --no-magic)
  set_tests_properties(style-no-magic PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  )
  leafos_gate_suite(leafos-text-raster-tests
    text-atlas-bind
    text-raster-full-coverage
    text-raster-alpha-ramp
    text-raster-golden
    text-raster-rotation
    text-raster-determinism
    text-raster-headroom
    # Sub-pixel pen, tracking, alignment and optical weight (GLYPH_RUN §2.1,
    # §2.6, §2.7): one entry per claim, so a red gate names what broke.
    text-subpixel-jitter
    text-subpixel-monotone
    text-tracking-exact
    text-word-space
    text-align
    text-tracking-zero-identity
    text-optical-weight
    # ── the drop shadow (v0.10.0, leafos_core.h lk_text_shadow_t) ──────────
    # One extra tap in the SAME sampler: no second renderer, no blurred copy,
    # no CSS. Shadow-off is byte-identical by construction, which the offset
    # gate pins against the pre-shadow golden hash.
    text-shadow-offset
    text-shadow-spread
    text-shadow-ramp
    text-shadow-determinism
    text-shadow-headroom
    # ── the three SYSTEM COLOURS (v0.11.0, leafos_core.h LK_TOKEN_*) ───────
    # text = fg = slot 0, base = bg = slot 1, selection = ac = slot 2: the
    # constants the Look page's roles and the sampler's slots must share.
    text-palette-tokens
  )
  # The polar renderer and its status-band C-page gates are retired;
  # no CTest rows remain for that layer.
  # ── BROWSE: the cursor grid (leafos_browse.h) ──────────────────────────
  # Row-major cursor, wrap at the row end, virtual rows, liked-only filter,
  # the cell geometry, the render contract, and the save round-trip where
  # the cursor persists in place of crate.selected.
  leafos_gate_suite(leafos-browse-tests
    browse-cursor browse-filter browse-cell browse-render browse-save
    # The grid's item source follows the mounted catalog: one cell per RELEASE
    # (16), not per record (165) — and the unmounted frame stays the placeholder.
    browse-pack
  )
  # The REACH gate: the cursor is MOVED one detent at a time (LK_EV_ROTATE
  # through lk_tick), never set, and every cell 0..count-1 must be reached
  # exactly once, visible on the panel and addressable by the finger. This is
  # the row the defect (cell 9 unreachable with ten releases) would have failed.
  add_test(NAME browse-reach COMMAND leafos-reach-tests)
  # nav-resolve/nav-back are NOT C-page gates: they prove the generated
  # compatibility resolver and stack, which back native hosts. The old helper
  # lived in the retired radial renderer, so that row went with it.
  leafos_gate_suite(leafos-browse-tests nav-resolve nav-back)
  leafos_gate_suite(leafos-nav-tests
    nav-generated-table
    # Phase 3a: the core's own record (not a guest buffer) after a tap and a
    # rotate; the generated links are the expected hit fields.
    nav-record nav-ring-hold nav-action-target nav-guest-owner
  )
  # status-band-placement was retired with the C composition.
  # ── the mounted catalog (leafos_pack.h, src/pack.c) ────────────────────
  # One entry per claim, so a red gate names what broke: the no-pack frame
  # (the pre-pack golden, unmounted), the mount and its bounded window, the
  # named refusals, the release tiles with their art and captions, and the
  # rotating medallion.
  # The rows are `pack-<gate>` while the binary's gate word is `<gate>`, which is
  # what PREFIX names: the catalogue's rows are named for the surface they prove.
  leafos_gate_suite(leafos-pack-tests PREFIX pack-
    no-mount-golden mount refusals
    # pack-tiles was retired with the C BROWSE carousel it measured (side slivers,
    # medallion signatures, source-text adoption check). Release enumeration and
    # cursor readbacks survive in browse-pack. Reason in tests/README.md.
    tile-fallback medallion
    # The centre's three rungs (pack -> cover -> disc) and the grid's
    # operability: every one of the 16 releases selectable, and the unmounted
    # grid refusing cell 8 again.
    medallion-fallback reach
    # A SECOND successful mount must not corrupt the unmount baseline: mount,
    # mount, unmount returns the crate's eight AND the pre-mount frame (a page
    # that re-binds through lk_wasm_pack_bind is the real case). Not covered by
    # `pack-mount` (one success) or `pack-no-mount-golden` (one round trip).
    remount
    # THE MISSING HALF OF the placeholder golden: committed full-frame pins for a
    # MOUNTED pack (BROWSE's nine tiles + captions + cursor with the real face
    # bound, and PLAYING's decoded medallion), plus the teeth that a single
    # refused TILE/MEDALLION descriptor moves each pin.
    mounted-frames
  )
  # The four PACK rows that pinned a rendered C-page frame (the unmounted
  # placeholder, the decoded medallion and its fallback, and a mounted pack's
  # full frames) no longer have frame pins or skip codes. Pack integrity —
  # mount, state and refusals — stays enforced in every mode.

  # ── the transport the pips drive (input.c + media time) ────────────────
  # The transport verbs through the event wire: play/pause toggles, NEXT/PREV
  # walk the queue then the catalogue, the legacy addressless tap keeps
  # working, the element's seconds derive the seek and the time tab, and the
  # tab renders UNKNOWN distinctly inside its own rect (and not at all
  # unbound). One binary, no gates: every CHECK names what broke.
  add_test(NAME transport-wire COMMAND leafos-transport-wire-tests)

  # ── the current record's AUDIO descriptor (leafos_pack.h lk_audio_desc_t) ─
  # One binary, one entry: the descriptor of the record the TRANSPORT is on,
  # read from the pack's AUDIO frame. It mounts the same PINNED fixture as the
  # pack and weaver gates, because "the id reached the frame" is only a real
  # claim against a pack whose audio is real (fixtures/audio/mp3/*.mp3). The
  # refusals are the same-shape ones: no mount, and an entry that names no
  # record — both return 0 and write nothing.
  leafos_test(leafos-audio-desc-tests
    SOURCES tests/test_audio_desc.c
    INCLUDES tests include include/leafos src
    DEFINES LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)
  add_test(NAME test_audio_desc COMMAND leafos-audio-desc-tests)

  # ── PLAYING's transport queue (weaver, leafos_core.h) ──────────────────
  # The one gate that pins "next/prev step TRACKS, inside one release": the
  # queue a mount loads (a 3-track release in the pinned fixture), the three
  # repeat outcomes, and the two ways the old crate.count arithmetic leaked
  # into the transport (an empty queue now refuses instead of modulo-ing, and
  # a step never moves the release).
  leafos_test(leafos-queue-tests
    SOURCES tests/test_weaver_queue.c
    INCLUDES tests include include/leafos src
    DEFINES LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)
  add_test(NAME test_weaver_queue COMMAND leafos-queue-tests)

  # ── The user image (leafos_user.h, src/user.c) ─────────────────────────
  # LIKED, eight playlists and 64 history sessions as a SECOND, versioned
  # image over a caller buffer — the LK01 settings blob does not grow a byte.
  # One gate per claim: the layout and the byte budget, every named refusal
  # (with "a refused load writes nothing" proved by snapshotting the image
  # around it), the LIKED bound and its idempotence under save -> load, each
  # playlist op and its refusal, the host-clock event (saturating, monotonic,
  # and UNTIMED rather than epoch 0 when no host time arrives), and the
  # 30-minute session gap driven in ticks.
  leafos_test(leafos-user-tests
    SOURCES tests/test_user_image.c
    INCLUDES tests include include/leafos src
    LIBS leafos_core)
  add_test(NAME test_user_image COMMAND leafos-user-tests)

  # THE TWO LIST SCREENS (v0.16.0): PLAYLIST (make / load / edit over the user
  # image's eight playlists, plus the LIKED row) and LISTENING HISTORY (the
  # session timeline, newest first, with UNTIMED drawn as UNTIMED). They are
  # screen modules, so they are linked against the same core the device gets:
  # the rows are the model's (leafos_user.h) and the render is the ONE text
  # pipeline. tests/test_screens_lists.c carries one named CASE per claim.
  # ADD appends the TRANSPORT'S current entry, so the append path and the
  # "PLAYLIST FULL" refusal need a mounted catalog: the same PINNED fixture the
  # weaver gate mounts (pica/fixtures/catalog.seed.pack), never a hand-built
  # queue. Without a mount the gate still runs — it asserts the EMPTY refusal.
  leafos_test(leafos-screens-tests
    SOURCES tests/test_screens_lists.c
    INCLUDES tests include include/leafos src
    DEFINES LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)
  add_test(NAME test_screens_lists COMMAND leafos-screens-tests)

  # The six C/AS page-parity harnesses were retired with the C pages. The
  # live World runtime is proven by tests/leafos-as-world.test.mjs and the
  # replay door by tests/leafos-replay-export.test.mjs.

  # ── ONE LIKED, NOT TWO (v0.16.1) ────────────────────────────────────────
  # The PLAYING hold and the PLAYLIST screen's LIKED row used to count two
  # different bitsets (`playing_liked` over crate row, the user image's LIKED
  # over record index), so a like on the transport screen never reached the
  # playlist. This gate is the one place that proves the unification end to end:
  # hold -> image bit -> row count, the named-refusal path (no record named, and
  # a mounted-but-unmapped catalog), the byte-identical double toggle, the
  # bitset bound (256 refuses, writes nothing), that the drawn pip follows the
  # IMAGE rather than the gesture, and that a moved transport entry drops the
  # name instead of liking the track the user left.
  #
  # It mounts the PINNED fixture (pica/fixtures/catalog.seed.pack) for the two
  # mounted cases — the same image the weaver and screens gates mount, never a
  # hand-built queue — because "the (release, track) -> record map is missing"
  # is only a real claim against a real catalog.
  leafos_test(leafos-liked-tests
    SOURCES tests/test_liked_unify.c
    INCLUDES tests include include/leafos src
    DEFINES LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
    LIBS leafos_core)
  add_test(NAME test_liked_unify COMMAND leafos-liked-tests)

  # ── THE SYNTHETIC HISTORY FIXTURE (docs/RADIAL_OS.md §14) ────────────────
  # tests/fixtures/history.synthetic.bin is an LU01 user image with SEVEN
  # FABRICATED listening sessions whose bytes were written by DRIVING the pinned
  # wasm module (dist/leafos-core.wasm) through tests/fixtures/history.synthetic.json
  # — the core's own lk_wasm_user_save, no CRC or layout re-implemented here.
  # This row is the artefact's LOCK. scripts/stamp-history-fixture.mjs --check
  # first checks the CONTENT KEY in tests/fixtures/history.synthetic.json (spec,
  # generator, dist/leafos-core.wasm, pinned pack) and the image sha256 pin, then
  # drives the generator with --check: regenerate in memory and compare byte for
  # byte. A stale key or a drifted blob fails HERE, and the refusal names
  # `node scripts/stamp-history-fixture.mjs --write` — the only writer. The gate
  # never re-stamps: the v0.36.0 post-release gate did, and dirtied a tracked
  # file in the release commit's tree. A miss may spend the 13 s proving the
  # image is still deterministic, but it changes nothing.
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

# S3 wasm module (LEAFOS S3): freestanding objects for the core + the wasm
# bridge + the same-code S1b colour scenes the native runner uses
# (gyrfalcon tests/scenes_color.c is a read-only compile input — no S1
# file is modified), linked with wasm-ld --no-entry through the compiler
# driver into leafos-core.wasm. Hosted runners above stay behind
# if(NOT LEAFOS_CORE_WASM) and never build under wasm.
if(LEAFOS_CORE_WASM)
  # src/wasm_bridge.c arrives through LEAFOS_CORE_SOURCES (it is the same TU for
  # both builds); scenes_color.c does not, because it is gyrfalcon's test input
  # and only the module's colour-scene entries name it.
  add_library(leafos_core_wasm OBJECT
    ${LEAFOS_CORE_SOURCES}
    "${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon/tests/scenes_color.c"
  )
  # The browser core is the one hosted caller of the KDP resource store: the
  # v7 text op resolves its MSDF face from that store. Without the bank, the
  # resource ops are emitted and replayed but gfx_res_view_msdf_face() sees
  # no face and the native text path draws nothing — the blank-font bug.
  target_compile_definitions(leafos_core_wasm PRIVATE LEAFOS_HOST_RESOURCE_STORE=1)
  target_include_directories(leafos_core_wasm PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    # src/screens/layout.h: LEAFOS_CORE_SOURCES still carries sources that
    # include it, so the wasm object list must see the path the hosted build
    # gets.
    "${CMAKE_CURRENT_SOURCE_DIR}/src/screens"
    "${LEAFOS_SEPIA_DIR}/include"
    "${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon/include"
    # gyrfalcon's ops/generated is part of its PUBLIC surface (gyrfalcon's own
    # CMakeLists says so): gyrfalcon_ops.h includes ops_wire.h and ops_emit.h
    # from there. src/pen.c — in LEAFOS_CORE_SOURCES, so compiled into this
    # object list too — emits through that header, so the module needs the same
    # include pair the hosted build gets from `target_link_libraries(...
    # gyrfalcon)`. Without it the wasm configure is the only one that fails,
    # which is exactly the shape of failure that ships.
    "${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon/ops/generated"
    "${LEAFOS_NAUTILUS_DIR}/include"
    "${LEAFOS_MORPHO_DIR}/include"
    "${LEAFOS_PICA_DIR}/include"
    "${LEAFOS_WEAVER_DIR}/include"
  )

  # The navigation C view is in LEAFOS_CORE_SOURCES, so the module compiles the
  # same generated rows and integer resolver as the native archive (no extra
  # object library or include dirs).

  # nautilus in the module: OBJECT (never the `nautilus` archive) and the
  # INTEGER-ONLY TUs only. Both halves are measured, not assumed:
  #
  #  1. An archive of wasm objects cannot be linked by this toolchain at all.
  #     CMAKE_AR resolves to Apple's /usr/bin/ar, whose ranlib cannot read
  #     wasm objects — `ranlib: archive library: libx.a the table of contents
  #     is empty` — and wasm-ld then reads the archive as garbage
  #     (`wasm-ld: error: a.o: section too large`). Same reason gyrfalcon's
  #     wasm target is OBJECT. No llvm-ar is installed on the pinned host.
  #  2. src/nt_ring.c and src/nt_polar.c `#include <math.h>`, which does not
  #     exist under this toolchain's -nostdlib -ffreestanding flags (no
  #     sysroot): those two TUs cannot even COMPILE here, so "the linker will
  #     discard them" is not available as an answer. nt_wheel.c (the absolute
  #     slider front-end), nt_polar_i.c (the integer polar twin) and
  #     nt_scroll.c (the staged distance model the wheel path feeds) are the
  #     integer-only TUs this core needs; none pulls in a libm symbol, so no
  #     cosf/sinf/atan2f/expf can reach the module. The float twins stay
  #     host-only — a wasm build is also a proof that the integer path is
  #     genuinely integer.
  add_library(nautilus_wasm OBJECT
    "${LEAFOS_NAUTILUS_DIR}/src/nt_wheel.c"
    "${LEAFOS_NAUTILUS_DIR}/src/nt_polar_i.c"
    "${LEAFOS_NAUTILUS_DIR}/src/nt_scroll.c"
    "${LEAFOS_NAUTILUS_DIR}/src/nt_motion.c"
    "${LEAFOS_NAUTILUS_DIR}/src/nt_spring.c"
  )
  target_include_directories(nautilus_wasm PUBLIC
    "${LEAFOS_NAUTILUS_DIR}/include"
  )

  # morpho in the module: OBJECT for the same archive reason, and it is one
  # integer-only TU with no libm symbol (docs/MORPHO_ARCHITECTURE.md), so it
  # compiles freestanding like the rest of this module.
  add_library(morpho_wasm OBJECT "${LEAFOS_MORPHO_DIR}/src/mg_cd_effect.c")
  target_include_directories(morpho_wasm PUBLIC
    "${LEAFOS_MORPHO_DIR}/include"
    "${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon/include"
  )

  # pica in the module: OBJECT for the same archive reason as nautilus and
  # morpho, and it is four integer-only TUs (catalog.c, reader.c, art.c,
  # audio.c — the AUDIO frame accessor src/pack.c calls) with no libm symbol
  # and no heap (pica's own library-purity gate proves both), so they compile
  # freestanding like the rest of this module. The pin's headers travel with it,
  # so src/pack.c sees <pica/pica.h> in the wasm build exactly as it does
  # natively: one parser, two link shapes.
  #
  # audio.c is listed because the hosted archive carries it and an OBJECT list
  # does not: without it, `wasm-ld: undefined symbol: pica_audio_at`. The
  # native build never noticed (it links libpica.a), which is exactly why this
  # list has to name every TU the core calls.
  add_library(pica_wasm OBJECT
    "${LEAFOS_PICA_DIR}/src/catalog.c"
    "${LEAFOS_PICA_DIR}/src/reader.c"
    "${LEAFOS_PICA_DIR}/src/art.c"
    "${LEAFOS_PICA_DIR}/src/audio.c"
  )
  target_include_directories(pica_wasm PUBLIC
    "${LEAFOS_PICA_DIR}/include"
  )

  # weaver in the module: OBJECT for the same archive reason, and the same four
  # integer-only TUs the hosted `weaver` archive is built from — no heap, no
  # float, no libm, no clock (weaver's own library-purity gate proves it). It
  # calls pica_record_at and nothing else from pica, which pica_wasm above
  # already provides: one parser, two link shapes, and the queue's order stays
  # the pin's answer in the module exactly as it does natively.
  add_library(weaver_wasm OBJECT
    "${LEAFOS_WEAVER_DIR}/src/queue.c"
    "${LEAFOS_WEAVER_DIR}/src/cursor.c"
    "${LEAFOS_WEAVER_DIR}/src/persist.c"
    "${LEAFOS_WEAVER_DIR}/src/load_pica.c"
  )
  target_include_directories(weaver_wasm PUBLIC
    "${LEAFOS_WEAVER_DIR}/include"
    "${LEAFOS_PICA_DIR}/include"
  )

  # Minimal export list: tick / input in, framebuffer / cost out
  # (mirrors include/leafos_wasm.h — keep the two in sync). The text entries at
  # the end are the glyph-run surface + the sampler (docs/GLYPH_RUN.md §1.1,
  # §4).
  set(LEAFOS_WASM_EXPORTS
    lk_wasm_init lk_wasm_event lk_wasm_tick lk_wasm_motion_ease
    # Phase B1: the guest's three integer COMMAND doors into the core-owned
    # registry (there are deliberately no read doors — state lanes answer that).
    lk_wasm_motion_to lk_wasm_motion_spring lk_wasm_motion_cancel
    lk_wasm_frame lk_wasm_frame_len lk_wasm_work lk_wasm_work_len
    # The sketch segment out (leafos_sketch.h, src/sketch.c): the OPS a frame
    # drew, in the same shape as the pixel readers above — offset, length, and
    # the segment's own wire frame_seq. lk_sketch_frame already owns the
    # answer; these three are the host's door to it, and the buffer lasts only
    # until the next verb.
    lk_wasm_sketch lk_wasm_sketch_len lk_wasm_sketch_seq
    # Scalar sketch IN: every i32-only door the shipped AS module imports,
    # linked explicitly or wasm-ld dead-strips them from the published module.
    # The three spike verbs stay by name; the rest are the full p5 surface.
    lk_wasm_fill lk_wasm_box lk_wasm_sketch_flush
    lk_wasm_sketch_scratch_ptr lk_wasm_sketch_scratch_cap
    lk_wasm_sketch_capture_set lk_wasm_sketch_capture_ptr
    lk_wasm_sketch_capture_cap lk_wasm_sketch_capture_len
    lk_wasm_sketch_capture_overflow lk_wasm_sketch_color
    lk_wasm_rect_mode lk_wasm_ellipse_mode lk_wasm_image_mode
    lk_wasm_colour_mode lk_wasm_text_font lk_wasm_text_size
    lk_wasm_text_align lk_wasm_text_slot lk_wasm_tint
    # Phase A: the four existing KDP state doors. Explicitly linked or
    # wasm-ld dead-strips them from the published core.
    lk_wasm_style lk_wasm_fill_rect lk_wasm_circle lk_wasm_clear
    lk_wasm_text lk_wasm_coverage_blit lk_wasm_image
    lk_wasm_push lk_wasm_pop
    # KDP v8 transform state (opcodes 0x43/0x44): explicit or wasm-ld strips
    # it from the freestanding core and the AS guest loses its matrix doors.
    lk_wasm_transform lk_wasm_transform_reset
    lk_wasm_no_fill lk_wasm_stroke
    lk_wasm_no_stroke lk_wasm_ring lk_wasm_arc lk_wasm_arc_p5
    lk_wasm_ellipse
    lk_wasm_circle_d lk_wasm_rect lk_wasm_line lk_wasm_triangle
    lk_wasm_background lk_wasm_line_rgba lk_wasm_point
    lk_wasm_rect_outline lk_wasm_coverage
    lk_wasm_text_p5 lk_wasm_font_face
    lk_wasm_res_declare lk_wasm_res_chunk
    lk_wasm_res_commit lk_wasm_res_evict
    lk_wasm_shape_begin lk_wasm_shape_vertex lk_wasm_shape_end
    lk_wasm_sprite lk_wasm_image_scaled
    # AS ops IN (the creative template): the same gyrfalcon executor, driven
    # by a host-written segment stream instead of a C page. Added to the
    # explicit export list or wasm-ld dead-strips it.
    lk_wasm_replay_ops
    lk_wasm_hash_lo lk_wasm_hash_hi
    lk_wasm_dirty_lines lk_wasm_panel_bytes lk_wasm_gfx_ops
    lk_wasm_touched_pixels lk_wasm_cycles lk_wasm_audio_margin lk_wasm_power
    lk_wasm_tick_index lk_wasm_playing lk_wasm_selection lk_wasm_screen
    # Phase 3a: the core's one HIT / SCROLL fact, read as scalar fields.
    lk_wasm_nav_event
    lk_wasm_menu_polar lk_wasm_menu_polar_get
    # v0.7.0 state readback (the read side of every write-only control):
    # sticky overflow + its acknowledge verb, the entry transition by field,
    # the motion odometer, and layer visibility (the one control that had no
    # code path at all). All state-only — no render, no tick, no heap.
    lk_wasm_overflow lk_wasm_overflow_clear lk_wasm_motion_pos
    lk_wasm_transition lk_wasm_layer_visible lk_wasm_layer_visible_get
    lk_wasm_screen_req lk_wasm_token_fg lk_wasm_token_bg lk_wasm_token_ac
    lk_wasm_token_dither lk_wasm_token_get lk_wasm_token_dither_get
    lk_wasm_cd_config lk_wasm_cd_preset lk_wasm_cd_get
    lk_wasm_color_scene lk_wasm_save lk_wasm_load lk_wasm_blob
    lk_wasm_blob_len
    # The two GENERIC settings doors: keyed by int32, not one door per key.
    lk_wasm_setting_get lk_wasm_setting_set
    lk_wasm_wheel_cfg lk_wasm_wheel_pos lk_wasm_wheel_vel
    lk_wasm_wheel_detents lk_wasm_wheel_period lk_wasm_wheel_detents_cfg
    lk_wasm_wheel_reversal lk_wasm_radial_steps lk_wasm_radial_select
    lk_wasm_radial_select_bam lk_wasm_radial_count
    lk_wasm_browse_cursor lk_wasm_browse_filter lk_wasm_browse_filter_set
    lk_wasm_volume lk_wasm_volume_set lk_wasm_seek lk_wasm_seek_set
    # v0.17.0: media time — the element is the authority. One call carries
    # the track's duration AND the element's position (seconds, integers);
    # the readbacks are the time tab's own numbers (-1 = UNKNOWN total).
    lk_wasm_media_set lk_wasm_media_duration lk_wasm_media_position
    # Additive C-side door for the browser host: the signed-ms -> whole-s
    # conversion stays in src/playback.c; a guest never imports this door.
    lk_wasm_alb_ms_to_s
    lk_wasm_battery_pct lk_wasm_battery_charging
    lk_wasm_playing_liked lk_wasm_playing_liked_mask
    lk_wasm_last_reason lk_wasm_reason_text lk_wasm_reason_len
    lk_wasm_reason_ticks lk_wasm_hint_ticks
    lk_wasm_heap_base lk_wasm_cover_bind lk_wasm_cover_clear
    # v0.14.0: the mounted catalog — a pica pack in linear memory. Mount reads
    # a bounded window through pica's reader; every entry here answers
    # "nothing" before a successful mount, so the unmounted module is
    # byte-identical to the one published before this surface.
    lk_wasm_pack_bind lk_wasm_pack_clear lk_wasm_pack_status lk_wasm_pack_count
    lk_wasm_pack_reads lk_wasm_pack_art_reads lk_wasm_pack_release
    lk_wasm_pack_title lk_wasm_pack_title_ptr
    # v0.12.3: the CURRENT RECORD's audio asset id, read from the pack's AUDIO
    # frame (leafos_pack.h lk_audio_desc_t, src/pack.c lk_audio_current). The
    # page turns it into `audio/<sha256>.mp3` through the pack's asset manifest;
    # deriving that in TypeScript would be a second pack parser in a consumer.
    # -1 = no descriptor, 0 = declared but unprovisioned: two different answers
    # a playback refusal must not conflate.
    lk_wasm_audio_asset
    lk_wasm_text_bind lk_wasm_text_layout lk_wasm_text_layout_styled
    lk_wasm_runs_ptr
    lk_wasm_runs_count lk_wasm_text_gen
    lk_wasm_atlas_bind lk_wasm_text_draw lk_wasm_text_draw_styled
    # v0.10.0: the drop shadow — one extra tap in the SAME sampler (no second
    # renderer, no blurred copy). Scalar-only, like every other record here.
    lk_wasm_text_shadow_set lk_wasm_text_shadow_get
    lk_wasm_text_draw_shadowed
    lk_wasm_radial_shadow lk_wasm_radial_shadow_get
    # v0.15.0: THE USER IMAGE (leafos_user.h, src/user.c) — LIKED, the eight
    # playlists and the history sessions as a SECOND, versioned image, so the
    # browser can persist user state without a byte of it entering the 46-byte
    # LK01 settings blob. The four user-image entries are the image itself
    # (size query, save into the module's user scratch, load out of it, and the
    # scratch's offset); the rest are the MODEL that fills it. All state-only:
    # no UI exists yet and nothing here draws, so every frame golden is
    # byte-identical to the artefact published before this surface.
    lk_wasm_user_size lk_wasm_user_save lk_wasm_user_load lk_wasm_user_blob
    lk_wasm_time_set lk_wasm_time_known lk_wasm_time_lo
    lk_wasm_liked lk_wasm_liked_toggle
    lk_wasm_playlist_create lk_wasm_playlist_delete lk_wasm_playlist_append
    lk_wasm_playlist_len lk_wasm_playlist_count
    lk_wasm_playback_advance lk_wasm_history_count lk_wasm_history_field
    # v0.16.0: THE TWO LIST SCREENS — PLAYLIST (make / load / edit over the
    # eight playlists, plus the LIKED row) and LISTENING HISTORY (the session
    # timeline, newest first, UNTIMED drawn as UNTIMED). These are the SCREEN
    # rows and the SCREEN cursor, not a second model: the page draws what the
    # device draws, and a tap runs the screen's own verb and returns its status.
    # A label or a stamp is bytes through lk_wasm_list_text, never a struct.
    lk_wasm_list_text
    lk_wasm_playlist_rows lk_wasm_playlist_edit_rows lk_wasm_playlist_open_slot
    lk_wasm_playlist_cursor lk_wasm_playlist_step lk_wasm_playlist_tap
    lk_wasm_playlist_row_len lk_wasm_playlist_row_label
    lk_wasm_history_rows lk_wasm_history_cursor lk_wasm_history_step
    lk_wasm_history_tap lk_wasm_history_stamp
    lk_wasm_liked_count
    # v0.16.1: ONE LIKED. The hold writes the USER IMAGE's bit for the record the
    # catalog NAMES; these two are the host's half — name it (and read the answer
    # back), so the like gesture is reachable from the published module and not
    # only from a C caller. The readbacks above (`lk_wasm_playing_liked`, `_mask`,
    # `lk_wasm_liked`, `lk_wasm_liked_count`) all report the same bitset.
    # v0.12.4 adds `lk_wasm_record_current`: the ORDINAL the bind wants, answered
    # by the catalog owner (src/pack.c lk_record_ordinal_current) so a host never
    # assumes a release index is a record ordinal. These three are in the header
    # after leafos_wasm.h's audio accessor.
    lk_wasm_record_bind lk_wasm_record lk_wasm_record_current
    # v0.28.0: THE STATE CHANNEL — the record the core now emits itself
    # (leafos_core.h, src/state.c) replaces the hand-mirrored 64-byte block a
    # consumer used to parse. Two lanes in one arena-carved channel: the core's
    # state_core (0xC9) and the shell's state_host (0xCB) at its tail. ptr/len
    # are the read side; core_len is the tail offset the shell appends at, and
    # state_host is the one door that can write there — it cannot reach the
    # core half, and the next tick clears the shell's lane.
    lk_wasm_state_ptr lk_wasm_state_len lk_wasm_state_core_len
    lk_wasm_state_host
    # The transport verbs a SKETCH could not reach: the queue's cursor and
    # entries, the repeat mode, the user's scrub, and a toggle with no screen
    # in the way (the addressless tap is REFUSED off PLAYING).
    lk_wasm_queue_count lk_wasm_queue_index lk_wasm_queue_track
    lk_wasm_queue_release lk_wasm_queue_next lk_wasm_queue_prev
    lk_wasm_queue_repeat lk_wasm_queue_set_repeat
    lk_wasm_playing_scrub lk_wasm_seek_take lk_wasm_toggle_play
  )
  set(LEAFOS_WASM_EXPORT_FLAGS "")
  foreach(sym IN LISTS LEAFOS_WASM_EXPORTS)
    list(APPEND LEAFOS_WASM_EXPORT_FLAGS "LINKER:--export=${sym}")
  endforeach()

  # The artefact lands in THIS repo's dist/ — the consumer (the website)
  # pins it by sha256, it does not build it.
  if(NOT DEFINED LEAFOS_WASM_OUT)
    set(LEAFOS_WASM_OUT "${CMAKE_CURRENT_SOURCE_DIR}/dist")
  endif()

  # Real link target (not a custom command): the driver invokes wasm-ld
  # with --no-entry and the explicit export list. OBJECT libs feed their
  # objects straight into the link — no archive round-trip (this
  # toolchain's llvm-ar cannot index wasm objects).
  add_executable(leafos-core-wasm
    $<TARGET_OBJECTS:leafos_core_wasm>
    $<TARGET_OBJECTS:gyrfalcon_wasm>
    $<TARGET_OBJECTS:nautilus_wasm>
    $<TARGET_OBJECTS:morpho_wasm>
    $<TARGET_OBJECTS:pica_wasm>
    $<TARGET_OBJECTS:weaver_wasm>
  )
  target_link_options(leafos-core-wasm PRIVATE
    "LINKER:--no-entry"
    ${LEAFOS_WASM_EXPORT_FLAGS}
  )
  set_target_properties(leafos-core-wasm PROPERTIES
    OUTPUT_NAME "leafos-core"
    SUFFIX ".wasm"
    RUNTIME_OUTPUT_DIRECTORY "${LEAFOS_WASM_OUT}"
  )
  message(STATUS "LEAFOS_CORE_WASM=ON — module links to ${LEAFOS_WASM_OUT}/leafos-core.wasm")
endif()
