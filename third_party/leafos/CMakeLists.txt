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
# (GYRFALCON_/NAUTILUS_/MORPHO_/PICA_/WEAVER_/KESTREL_BUILD_TESTS, kin-engines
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
  set(KESTREL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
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

# kestrel — the KIN navigation view (the single navigation authority).
# Read-only, same rule as gyrfalcon and nautilus: pulled in by pin from the
# kin-engines submodule, never vendored, never edited here. leafos links the
# `kestrel` archive natively and compiles its three integer-only TUs as
# OBJECTs under wasm (same archive reason as nautilus_wasm: this toolchain's
# ar cannot index wasm objects). The table (views/views.json) is compiled in
# via views/generated/views.c — generated code, but the pin's, not leafos's.
set(LEAFOS_KESTREL_DIR "${LEAFOS_KIN_ENGINES_DIR}/kestrel")
if(NOT EXISTS "${LEAFOS_KESTREL_DIR}/CMakeLists.txt")
  message(FATAL_ERROR
    "kin-engines pin missing kestrel: ${LEAFOS_KESTREL_DIR}/CMakeLists.txt not found.\n"
    "  Fetch the pin:  git submodule update --init --recursive")
endif()
add_subdirectory("${LEAFOS_KESTREL_DIR}" "${CMAKE_BINARY_DIR}/kestrel-build")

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
  src/browse.c
  src/coverflow.c
  src/input.c
  src/prng.c
  src/registry.c
  src/screens.c
  src/layers.c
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
  # lk_image (include/leafos/leafos_image.h): p5.Image's object model as a C
  # handle — a BORROWED buffer, w/h/format/stride describing it, and the four
  # verbs the cover path needs (at/put/region/touch/draw). In the core rather
  # than in a test because it draws into the core's one canvas and quantises
  # with the core's dither token; it owns no bytes and allocates nothing.
  src/image.c
  src/draw.c
  # The layout's chrome (SCREEN.md step 2, 'hoist the layout'): the backdrop
  # wash, the 1:1 cover site, the touch scrim, the bezel and the status band,
  # moved out of src/draw.c and src/layers.c. Byte-identical — it is a move,
  # and the goldens are what say so. src/screens/layout.h is its only header
  # and is on this target's include path below (the layout is internal, not
  # part of include/leafos/, so it adds nothing to the published surface).
  src/screens/layout.c
  # THE SCREEN PAGES (docs/SCREEN.md, 'Move one page at a time'). A page's own
  # cells live in its directory, src/screens/<dir>/page.c, and its row in
  # src/screens/table.h names its hooks: the table is one static const array of
  # designated initialisers beside the accessor that reads it, so a page is a
  # file here and not a static body of a layer. The moved body is byte-identical
  # — the goldens are what say so. BROWSE's page is the narrowest of them: it
  # owns the frame's SEQUENCE and calls the grid's exported painter
  # (lk_browse_draw, src/browse.c) unchanged.
  src/screens/browse/page.c
  src/screens/home/page.c
  src/screens/playing/page.c
  src/screens/playlist/page.c
  src/screens/history/page.c
  src/screens/settings/page.c
  src/save.c
  src/cost.c
  src/wheel.c
  src/cd.c
  src/radial.c
  src/text.c
  src/text_raster.c
  src/kin_icons.c
  src/user.c
  src/screens_playlist.c
  src/screens_history.c
)

add_library(leafos_core STATIC
  ${LEAFOS_CORE_SOURCES}
)

# The radial HOME menu (docs/RADIAL_OS.md) is part of LEAFOS_CORE_SOURCES:
# lk_layer_menu draws it on HOME and lk_tick/lk_apply_event feed it. It is
# therefore in the published module. The separate `leafos-radial-wasm`
# target below keeps compiling its own bridge (src/radial_wasm.c) for the
# frame-determinism gate, but it reuses the core objects' radial.c — adding
# it to that object list again would be a duplicate-symbol link error.
set_source_files_properties(src/radial.c PROPERTIES COMPILE_OPTIONS
  "-fno-strict-aliasing")
target_include_directories(leafos_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  # src/screens, for layout.h: src/draw.c and src/layers.c call the layout's
  # chrome verbs out of it. A code unit's own directory is not an include path
  # here (draw.c's sibling radial.h is found by the quoted-include rule), but
  # screens/ is a subdirectory, so the path has to be named.
  "${CMAKE_CURRENT_SOURCE_DIR}/src/screens"
)
# gyrfalcon (renderer) + nautilus (nt_wheel: the absolute-slider front-end,
# nt_polar_i: the standalone polar model) + morpho (the CD face effect) +
# kestrel (the navigation view: sectors, wedges, links, stack). All four
# travel with their include dirs, so this is also how src/*.c sees
# <kestrel/kestrel.h>, <nautilus/nt_wheel.h> and <morpho/mg_cd_effect.h>.
target_link_libraries(leafos_core PUBLIC gyrfalcon nautilus morpho kestrel)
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

# Native golden-frame runner (the thing tests/leafos.test.mjs drives).
# Skipped under a wasm configuration: hosted executables cannot link there.
if(NOT LEAFOS_CORE_WASM AND LEAFOS_HOST_TOOLS)
  add_executable(leafos-core-tests tests/test_core.c tests/scenes_core.c
                   tests/scenes_expect.c)
  target_include_directories(leafos-core-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/host"
  )
  # The pack-state check inside the runner reads the PIN's fixture image.
  target_compile_definitions(leafos-core-tests PRIVATE
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-core-tests PRIVATE leafos_core)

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

  # The radial gates: one binary, one CTest entry per claim (RADIAL_OS.md §8).
  add_executable(leafos-radial-tests tests/test_radial.c tests/scenes_expect.c)
  target_include_directories(leafos-radial-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_link_libraries(leafos-radial-tests PRIVATE leafos_core)

  # tools/radialpreview: the "look at it" host program for the pie menu. Host
  # only (tools/README.md rule 1), and deliberately NOT a test: it writes PPMs
  # a human looks at and prints hashes and timings beside them.
  add_executable(radialpreview tools/radialpreview/main.c)
  target_include_directories(radialpreview PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_link_libraries(radialpreview PRIVATE leafos_core)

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
  add_executable(leafos-text-abi-tests tests/test_text_abi.c)
  target_include_directories(leafos-text-abi-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  target_link_libraries(leafos-text-abi-tests PRIVATE leafos_core)

  # The spring primitive: second-order motion, and the first-order defect it
  # replaces. Standalone so it needs no core state — it is pure arithmetic.
  add_executable(leafos-spring-tests tests/test_spring.c)
  target_include_directories(leafos-spring-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  target_link_libraries(leafos-spring-tests PRIVATE leafos_core)

  # The integer math kit: clamp / lerp / norm / map / isqrt / fract / atan2 /
  # lerp_color / 1-D noise. Standalone like the spring suite — it is pure
  # arithmetic over no core state, so the "look at it" tools and the firmware
  # share one implementation and one proof. atan2 comes here because it is
  # implemented AGAINST lk_bam_sincos (the renderer's one sine table), so the
  # inverse cannot disagree with the forward transform.
  add_executable(leafos-math-tests tests/test_math.c)
  target_include_directories(leafos-math-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  target_link_libraries(leafos-math-tests PRIVATE leafos_core)

  # HSB colour (docs: include/leafos/leafos_hsb.h): the six-sector projection,
  # its inverse, and the HUE-AWARE lerp. Standalone like the math and spring
  # suites — it is pure arithmetic over no core state, so it borrows
  # lk_clamp/lk_lerp_q16 from the same kit instead of owning a second copy and
  # proves the one claim lk_lerp_color cannot make: a two-colour fade travels
  # through HUE (red -> 64000 at t=0.5 lands near the turn, not at the linear
  # midpoint 32000) instead of through grey.
  add_executable(leafos-hsb-tests tests/test_hsb.c)
  target_include_directories(leafos-hsb-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  target_link_libraries(leafos-hsb-tests PRIVATE leafos_core)

  # The Q16 2-D vector kit (include/leafos/leafos_vec2.h): add/sub/scale/dot,
  # mag via lk_isqrt, heading via lk_atan2_bam, rotate via lk_bam_sincos, lerp
  # via lk_lerp_q16. Standalone like the math, spring and HSB suites — it is
  # pure arithmetic over no core state (value in, value out, no allocation), and
  # it OWNS no arithmetic of its own: every square root, sine, angle and Q16
  # multiply it uses is the math kit's, which is why vec2-gate measures the
  # round-trip error it actually meets instead of restating the table's bound.
  add_executable(leafos-vec2-tests tests/test_vec2.c)
  target_include_directories(leafos-vec2-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  target_link_libraries(leafos-vec2-tests PRIVATE leafos_core)

  # lk_pen (include/leafos/leafos_pen.h, src/pen.c): the drawing pen as WIRE
  # STATE. It links leafos_core because the pen's whole job is to call the pin's
  # generated emitters — the frame it produces is executed by gfx_exec_frame and
  # compared with the direct c_* path, byte for byte, so this binary is the one
  # place the pen's "emits, does not simulate" claim is measured. gyrfalcon's
  # include dirs (including ops/generated) travel through leafos_core's PUBLIC
  # dependency, so no path is restated here.
  add_executable(leafos-pen-tests tests/test_pen.c)
  target_include_directories(leafos-pen-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  target_link_libraries(leafos-pen-tests PRIVATE leafos_core)

  # THE 8-BIT PEN COLOUR (leafos_pen.h lk_pen_rgb888, the wire's pen_rgb888 op
  # 83). A SECOND binary, not a gate inside the suite above, because its claim
  # is a comparison between two PRODUCERS of the same frame — the frozen u16
  # field of `fill`/`stroke` and op 83's four u8 channels — and a failure here
  # has to name which of the two moved the pixels. It links leafos_core for the
  # same reason the pen suite does: gyrfalcon's include dirs (ops/generated
  # included) travel through leafos_core's PUBLIC dependency, so no path is
  # restated here.
  add_executable(leafos-pen-rgb888-tests tests/test_pen_rgb888.c)
  target_include_directories(leafos-pen-rgb888-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  target_link_libraries(leafos-pen-rgb888-tests PRIVATE leafos_core)

  # lk_sketch (include/leafos/leafos_sketch.h, src/sketch.c): the p5-shaped
  # verbs over the pen's wire ops. It links leafos_core because the sketch's
  # state IS the core's arena tail and its flush executes into the core's
  # canvas — the bytes it emits and the pixels they draw are the two halves of
  # the claim this binary measures, and neither exists without a core. It needs
  # no gyrfalcon include path restated: those travel through leafos_core's
  # PUBLIC dependency.
  add_executable(leafos-sketch-tests tests/test_sketch.c)
  target_include_directories(leafos-sketch-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  target_link_libraries(leafos-sketch-tests PRIVATE leafos_core)

  # text-wire (tests/test_text_wire.c): the text façade's WIRE half — one
  # `text` op (0x06) per upright glyph run, one `text_angle` (0xC2) per rotated
  # one, plus one `font_face` per segment, and the proof that executing the
  # segment into a copy of the canvas moves no pixel (the pinned executor
  # refuses 0x06 BY NAME for its size and 0xC2 for the rotated-text verb it
  # does not have). It needs a
  # core (the seam writes into the core's sketch region and the atlas/metrics
  # binding is the core's) and no src/ include path: every symbol it reads is a
  # published one.
  add_executable(leafos-text-wire-tests tests/test_text_wire.c)
  target_include_directories(leafos-text-wire-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  target_link_libraries(leafos-text-wire-tests PRIVATE leafos_core)

  add_executable(leafos-text-raster-tests tests/test_text_raster.c
                 tests/scenes_expect.c)
  target_include_directories(leafos-text-raster-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    # tests/scenes_expect.c names the CD preset the cd_hover row arms
    # (src/cd.h), the same way every other test target sees src/.
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_link_libraries(leafos-text-raster-tests PRIVATE leafos_core)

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
  add_executable(leafos-browse-tests tests/test_browse.c)
  target_include_directories(leafos-browse-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  # The pack gate reads the PIN's fixture image (committed in the submodule, no
  # network), so the checkout path is baked in like the no-magic gate's root.
  target_compile_definitions(leafos-browse-tests PRIVATE
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-browse-tests PRIVATE leafos_core)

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
  add_executable(leafos-reach-tests tests/test_browse_reach.c)
  target_include_directories(leafos-reach-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(leafos-reach-tests PRIVATE
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-reach-tests PRIVATE leafos_core)

  # The status line's ring-band placement (contract: centre collision on
  # HOME/PLAYING/HISTORY/PLAYLIST): the model-level proof — the per-screen
  # free arc mapping, the placed strings' runs, the band/disc/row/content
  # disjointness, and the armed-vs-cleared frame diffs. Own binary (not a
  # gate inside the radial suite) because it owns its own face + screens.
  add_executable(leafos-layers-tests tests/test_layers.c tests/scenes_expect.c)
  target_include_directories(leafos-layers-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_link_libraries(leafos-layers-tests PRIVATE leafos_core)

  # THE SCREEN PAGE TABLE'S OWN GATE (tests/test_screen_table.c): every
  # LK_SCREEN_* id has a row through `lk_page`, every row carries a name and its
  # cursor readback, every row draws exactly one face (`draw` OR a legacy pass —
  # a row with neither is a blank screen), and an id past the enum answers NULL.
  # The table's element count is not checked here: it is a `_Static_assert` in
  # src/screens/table.h, because that is the compiler's half. Own binary rather
  # than a gate inside another suite because the table is the subject and its
  # one accessor is the whole surface. It includes screens/table.h, so it needs
  # the src/ include path below.
  add_executable(leafos-screen-table-tests tests/test_screen_table.c)
  target_include_directories(leafos-screen-table-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_link_libraries(leafos-screen-table-tests PRIVATE leafos_core)
  add_test(NAME screen-table COMMAND leafos-screen-table-tests)

  add_executable(leafos-transport-wire-tests tests/test_transport_wire.c)
  target_include_directories(leafos-transport-wire-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  # The fixture pack lives in the pin, the atlas is synthetic (built in the
  # test): the only baked path is the repo root, so the binary works from
  # any working directory.
  target_compile_definitions(leafos-transport-wire-tests PRIVATE
    LEAFOS_SRCDIR="${CMAKE_CURRENT_SOURCE_DIR}"
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-transport-wire-tests PRIVATE leafos_core)

  # The re-baselined frame goldens for the same move: font-bound per-screen
  # frames pinned after the relocation (centre -> ring band), plus the
  # frame-level proof that the old centre line is empty on band screens
  # and inked on the two centre-kept refusals.
  add_executable(leafos-frame-golden-tests tests/test_frame_golden.c
                 tests/scenes_expect.c)
  target_include_directories(leafos-frame-golden-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_link_libraries(leafos-frame-golden-tests PRIVATE leafos_core)

  # The mounted catalog (leafos_pack.h, src/pack.c): the bind, the release
  # enumeration, the two draw sites and every refusal. It reads the PINNED
  # fixture pack (the pin's fixtures/catalog.seed.pack, committed above it in
  # the submodule) so the gate runs with no network, and it binds the real
  # baked face (fonts/ppneuemontreal-book) only for the two review frames.
  add_executable(leafos-pack-tests tests/test_pack_bind.c tests/scenes_expect.c)
  target_include_directories(leafos-pack-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/fonts/ppneuemontreal-book"
  )
  # Paths are baked from the source root so the binary works from any working
  # directory: the fixture pack lives in the pin, the face and atlas in this
  # repo (both committed).
  target_compile_definitions(leafos-pack-tests PRIVATE
    LEAFOS_SRCDIR="${CMAKE_CURRENT_SOURCE_DIR}"
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-pack-tests PRIVATE leafos_core)

  # lk_image (include/leafos/leafos_image.h, src/image.c): the handle, the pixel,
  # the rectangle and the draw. One row, five claims named in its CHECK text —
  # the RGB444 expansion against two independent formulas, put/at round-trips
  # plus the commit that makes a put reach the panel flush, a rectangle out of a
  # PADDED source, lk_image_draw of the pack's own MEDALLION byte-identical to
  # what lk_pack_draw_medallion draws from the same bytes, and a 240x240 RGB222
  # cover binding through the handle exactly as it binds by raw pointer. It
  # mounts the same PINNED fixture pack the pack gate does (committed in the
  # submodule, no network), so "the same bytes" means the shipped art.
  add_executable(leafos-image-tests tests/test_image.c)
  target_include_directories(leafos-image-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(leafos-image-tests PRIVATE
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-image-tests PRIVATE leafos_core)

  add_executable(leafos-styles-tests tests/test_styles.c)
  target_include_directories(leafos-styles-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
  )
  # The no-magic gate reads the tree at runtime: the source root is baked in
  # so the binary works from any working directory, and ctest also runs it
  # from the source root (the allowlist path is resolved the same way).
  target_compile_definitions(leafos-styles-tests PRIVATE
    LEAFOS_SRCDIR="${CMAKE_CURRENT_SOURCE_DIR}"
  )
endif()

enable_testing()
if(NOT LEAFOS_CORE_WASM AND LEAFOS_HOST_TOOLS)
  # ── the composition pins and everything else, as TWO rows ──────────────
  # golden-frames-core owns ONLY the pins (the 14 unbound scene hashes and
  # the bound PLAYING/PAUSED frames), so LEAFOS_DESIGN_GOLDENS can excuse them
  # through ctest's own skip primitive: the binary returns 77, SKIP_RETURN_CODE
  # records the row Skipped, and the DEFAULT summary counts it without -V.
  # core-gate owns every property and invariant and has no skip code and no
  # branch on the switch, so it is enforced in every mode.
  add_test(NAME golden-frames-core COMMAND leafos-core-tests --gate design)
  add_test(NAME core-gate COMMAND leafos-core-tests --gate status)
  set_tests_properties(golden-frames-core PROPERTIES SKIP_RETURN_CODE 77)
  # THE TABLE'S OWN ROW. Every committed frame in this tree is now ONE row in
  # tests/scenes_expect.c, so the table can be wrong in ways no single gate
  # would notice: a duplicate name, an unanswered number, a scene with no op
  # stream, or a scene registry that drifted from the rows it names. This row
  # checks the table against itself and against both registries, and it never
  # reads LEAFOS_DESIGN_GOLDENS — the table's shape is not a design change.
  add_test(NAME scenes-expect-table COMMAND leafos-core-tests --gate expect)
  # ── text: the record, then the sampler (docs/GLYPH_RUN.md §5) ──────────
  # text-metrics-abi is the compile-time gate that keeps the generated record
  # and lk_text_metrics.h identical; the rest prove the pixel path.
  add_test(NAME text-metrics-abi COMMAND leafos-text-abi-tests)
  # The style-surface gate: the generated header compiles and its range
  # asserts hold (a nonsensical style fails the build, not a frame).
  # image-gate: lk_image is a REPLACEMENT for the pack's medallion decode, not a
  # second path — the gate draws the pack's own 176x176 RGB444 MEDALLION through
  # lk_image_draw and compares it with lk_pack_draw_medallion's output byte for
  # byte (the only differing pixels in the frame are the sampler's clamped rim
  # column and row, which lie outside the image's own square; the gate names
  # them and requires exactly those two).
  add_test(NAME image-gate COMMAND leafos-image-tests)
  add_test(NAME spring-gate COMMAND leafos-spring-tests)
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
  add_test(NAME text-wire-ops COMMAND leafos-text-wire-tests --gate text-wire-ops)
  add_test(NAME text-wire-execute COMMAND leafos-text-wire-tests --gate
                   text-wire-execute)
  add_test(NAME text-wire-face COMMAND leafos-text-wire-tests --gate
                   text-wire-face)
  add_test(NAME text-wire-losses COMMAND leafos-text-wire-tests --gate
                   text-wire-losses)
  add_test(NAME text-wire-segment COMMAND leafos-text-wire-tests --gate
                   text-wire-segment)
  add_test(NAME text-wire-determinism COMMAND leafos-text-wire-tests --gate
                   text-wire-determinism)

  # HOME's BAND PARITY (tests/test_home_band_parity.c): the reference band
  # painter (radial.c lk_radial_band_fill, §10's sp_rays ornament) and the
  # shipped wedge path (src/screens/home/page.c lk_home_ring, twelve sketch ops)
  # run over the SAME model on the same core, and their frames are diffed pixel
  # by pixel over the annulus. It is its own binary because it is the only row
  # that runs two painters of one band and reports the differing pixels by
  # location: a red says whether the gap, the separator ink or the slice cut is
  # what moved, which no frame hash can. It needs src/ on the include path (the
  # reference painter's header) and leafos_core for the canvas.
  add_executable(leafos-band-parity-tests tests/test_home_band_parity.c)
  target_include_directories(leafos-band-parity-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_link_libraries(leafos-band-parity-tests PRIVATE leafos_core)
  add_test(NAME home-band-parity COMMAND leafos-band-parity-tests)

  # PLAYING's WHOLE-FRAME PARITY (tests/test_playing_parity.c): the shipped
  # legacy painter (lk_playing_gfx / lk_playing_ctrl, frozen and callable for
  # exactly this comparison) and the page's one draw() run over the same core
  # and the same model, and the two frames are diffed pixel by pixel over the
  # whole work buffer — plus op 11 against c_cd_disc on the plate's own disc, and
  # the divider drift the port REFUSED, measured. Its own binary because a red
  # here must say WHERE the picture moved and which emission moved it, which a
  # frame hash cannot. It needs src/ and src/screens on the include path (the
  # page bodies and the layout's chrome verbs) and leafos_core for the canvas.
  add_executable(leafos-playing-parity-tests tests/test_playing_parity.c)
  target_include_directories(leafos-playing-parity-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/screens"
  )
  target_link_libraries(leafos-playing-parity-tests PRIVATE leafos_core)
  add_test(NAME playing-parity COMMAND leafos-playing-parity-tests)

  # BROWSE's WHOLE-FRAME PARITY (tests/test_browse_parity.c): the legacy
  # sequence (wash, cover, lk_browse_draw under the two lk_layer_menu gates,
  # scrim, band) and the page's one draw() run over the same core and the same
  # grid, and the two frames are diffed pixel by pixel over the whole work
  # buffer — plus gfx_ops, touched_pixels, cycles_est and the frame hash. Its
  # own binary because a red here must say WHERE the picture moved, which a
  # frame hash cannot, and because the confinement arm pins HOME's and
  # PLAYING's frames BY VALUE so this port cannot leak into another page.
  # It needs src/ and src/screens on the include path (the page bodies and the
  # layout's chrome verbs) and leafos_core for the canvas.
  add_executable(leafos-browse-parity-tests tests/test_browse_parity.c)
  target_include_directories(leafos-browse-parity-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/screens"
  )
  target_link_libraries(leafos-browse-parity-tests PRIVATE leafos_core)
  add_test(NAME browse-parity COMMAND leafos-browse-parity-tests)

  # PLAYLIST's WHOLE-FRAME PARITY (tests/test_playlist_parity.c): the legacy
  # sequence (wash, cover, lk_playlist_draw under the two lk_layer_menu gates,
  # scrim, band) and the page's one draw() run over the same core and the same
  # list state, and the two frames are diffed pixel by pixel over the whole work
  # buffer — plus gfx_ops, touched_pixels, cycles_est and the frame hash. Its own
  # binary because a red here must say WHERE the picture moved, which a frame
  # hash cannot, and because the confinement arm pins HOME's, PLAYING's and
  # BROWSE's frames BY VALUE so this port cannot leak into another page. It needs
  # src/ and src/screens on the include path (the page bodies and the layout's
  # chrome verbs) and leafos_core for the canvas.
  add_executable(leafos-playlist-parity-tests tests/test_playlist_parity.c)
  target_include_directories(leafos-playlist-parity-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/screens"
  )
  target_link_libraries(leafos-playlist-parity-tests PRIVATE leafos_core)
  add_test(NAME playlist-parity COMMAND leafos-playlist-parity-tests)

  # HISTORY's WHOLE-FRAME PARITY (tests/test_history_parity.c): the legacy
  # sequence (wash, cover, lk_history_draw under the two lk_layer_menu gates,
  # scrim, band) and the page's one draw() run over the same core and the same
  # timeline, and the two frames are diffed pixel by pixel over the whole work
  # buffer — plus gfx_ops, touched_pixels, cycles_est and the frame hash. Its
  # own binary because a red here must say WHERE the picture moved, which a
  # frame hash cannot, and because the confinement arm pins HOME's, PLAYING's,
  # BROWSE's and PLAYLIST's frames BY VALUE so this port cannot leak into
  # another page. It is also the row that reads the COMMITTED history fixture
  # (tests/fixtures/history.synthetic.bin, seven fabricated sessions) through
  # the core's own lk_user_load and paints it — the fixture's json says the
  # bytes are the core's, so a HISTORY frame that agreed with itself over a
  # hand-built model only would not be the shipped picture. The path is baked
  # from the source root (LEAFOS_SRCDIR) exactly as the pack gate bakes the
  # pin's fixture path, so the binary works from any working directory. It
  # needs src/ and src/screens on the include path (the page bodies and the
  # layout's chrome verbs) and leafos_core for the canvas.
  add_executable(leafos-history-parity-tests tests/test_history_parity.c)
  target_include_directories(leafos-history-parity-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/screens"
  )
  target_compile_definitions(leafos-history-parity-tests PRIVATE
    LEAFOS_SRCDIR="${CMAKE_CURRENT_SOURCE_DIR}"
  )
  target_link_libraries(leafos-history-parity-tests PRIVATE leafos_core)
  add_test(NAME history-parity COMMAND leafos-history-parity-tests)

  # SETTINGS' WHOLE-FRAME PARITY (tests/test_settings_parity.c): the legacy
  # sequence (wash, cover, lk_settings_menu under the two lk_layer_menu gates,
  # scrim, lk_settings_ctrl under the same two gates, band) and the page's one
  # draw() run over the same core and the same picture, and the two frames are
  # diffed pixel by pixel over the whole work buffer — plus gfx_ops,
  # touched_pixels, cycles_est and the frame hash. It is the SIXTH and last
  # screen to move and the only one whose frame carries a control ABOVE the
  # scrim as well as a face BELOW it, so it is also the row that MEASURES the
  # scrim's position: an arm paints the same shapes with the name line under the
  # scrim and asserts the pixels move, which is what gives the touched state its
  # teeth. Its own binary because a red here must say WHERE the picture moved,
  # which a frame hash cannot, and because the confinement arm pins HOME's,
  # PLAYING's, BROWSE's, PLAYLIST's and HISTORY's frames BY VALUE so this port
  # cannot leak into another page. It binds its own seven-glyph text fixture
  # (lk_settings_ctrl's name line is a lk_text_draw_styled run and an unbound
  # face draws nothing) and reads no file, so it needs no baked source path. It
  # needs src/ and src/screens on the include path (the page bodies and the
  # layout's chrome verbs) and leafos_core for the canvas.
  add_executable(leafos-settings-parity-tests tests/test_settings_parity.c)
  target_include_directories(leafos-settings-parity-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/screens"
  )
  target_link_libraries(leafos-settings-parity-tests PRIVATE leafos_core)
  add_test(NAME settings-parity COMMAND leafos-settings-parity-tests)

  add_test(NAME styles-header COMMAND leafos-styles-tests)
  # T2: the no-magic gate — fails on a NEW hardcoded visual literal in the
  # migrated surfaces and on a stale baseline entry. It scans sources at
  # runtime against tests/style-allowlist.json (see tests/test_styles.c).
  add_test(NAME style-no-magic COMMAND leafos-styles-tests --no-magic)
  set_tests_properties(style-no-magic PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  )
  add_test(NAME text-atlas-bind COMMAND leafos-text-raster-tests --gate text-atlas-bind)
  add_test(NAME text-raster-full-coverage COMMAND leafos-text-raster-tests --gate text-raster-full-coverage)
  add_test(NAME text-raster-alpha-ramp COMMAND leafos-text-raster-tests --gate text-raster-alpha-ramp)
  add_test(NAME text-raster-golden COMMAND leafos-text-raster-tests --gate text-raster-golden)
  add_test(NAME text-raster-rotation COMMAND leafos-text-raster-tests --gate text-raster-rotation)
  add_test(NAME text-raster-determinism COMMAND leafos-text-raster-tests --gate text-raster-determinism)
  add_test(NAME text-raster-headroom COMMAND leafos-text-raster-tests --gate text-raster-headroom)
  # Sub-pixel pen, tracking, alignment and optical weight (GLYPH_RUN §2.1,
  # §2.6, §2.7): one entry per claim, so a red gate names what broke.
  add_test(NAME text-subpixel-jitter COMMAND leafos-text-raster-tests --gate text-subpixel-jitter)
  add_test(NAME text-subpixel-monotone COMMAND leafos-text-raster-tests --gate text-subpixel-monotone)
  add_test(NAME text-tracking-exact COMMAND leafos-text-raster-tests --gate text-tracking-exact)
  add_test(NAME text-word-space COMMAND leafos-text-raster-tests --gate text-word-space)
  add_test(NAME text-align COMMAND leafos-text-raster-tests --gate text-align)
  add_test(NAME text-tracking-zero-identity COMMAND leafos-text-raster-tests --gate text-tracking-zero-identity)
  add_test(NAME text-optical-weight COMMAND leafos-text-raster-tests --gate text-optical-weight)
  # ── the drop shadow (v0.10.0, leafos_core.h lk_text_shadow_t) ──────────
  # One extra tap in the SAME sampler: no second renderer, no blurred copy,
  # no CSS. Shadow-off is byte-identical by construction, which the offset gate
  # pins against the pre-shadow golden hash.
  add_test(NAME text-shadow-offset COMMAND leafos-text-raster-tests --gate text-shadow-offset)
  add_test(NAME text-shadow-spread COMMAND leafos-text-raster-tests --gate text-shadow-spread)
  add_test(NAME text-shadow-ramp COMMAND leafos-text-raster-tests --gate text-shadow-ramp)
  add_test(NAME text-shadow-determinism COMMAND leafos-text-raster-tests --gate text-shadow-determinism)
  add_test(NAME text-shadow-headroom COMMAND leafos-text-raster-tests --gate text-shadow-headroom)
  # ── the three SYSTEM COLOURS (v0.11.0, leafos_core.h LK_TOKEN_*) ───────
  # text = fg = slot 0, base = bg = slot 1, selection = ac = slot 2: the
  # constants the Look page's roles and the sampler's slots must share.
  add_test(NAME text-palette-tokens COMMAND leafos-text-raster-tests --gate text-palette-tokens)
  # ── the polar OS skeleton (docs/RADIAL_OS.md §8) ───────────────────────
  add_test(NAME radial-sectors-tile COMMAND leafos-radial-tests --gate radial-sectors-tile)
  add_test(NAME radial-selection-moves COMMAND leafos-radial-tests --gate radial-selection-moves)
  # A clockwise finger must reach a HIGHER index: the wheel path and the
  # absolute/geometry path have to name the same item (radial.c turn_steps
  # negates into phi for exactly this reason).
  add_test(NAME radial-wheel-direction COMMAND leafos-radial-tests --gate radial-wheel-direction)
  # The ring is an ABSOLUTE slider (owner directive 2026-10-31): an index is
  # SET, not accumulated, and the highlight is measured to follow it.
  add_test(NAME radial-select-absolute COMMAND leafos-radial-tests --gate radial-select-absolute)
  # A bound cover owns the hub as the WHOLE image SCALED into its circle
  # (v0.11.0: not a 1:1 crop — the mapping reaches both cover edges).
  add_test(NAME radial-cover-hub COMMAND leafos-radial-tests --gate radial-cover-hub)
  add_test(NAME radial-seam COMMAND leafos-radial-tests --gate radial-seam)
  add_test(NAME radial-labels-rotated COMMAND leafos-radial-tests --gate radial-labels-rotated)
  add_test(NAME radial-frame-determinism COMMAND leafos-radial-tests --gate radial-frame-determinism)
  # THE ARMED FLASH'S OWN PIXELS. RDLEDGE above proves the bezel ring is lit in
  # every clock bucket while the flash lives; it does not pin the ring's INK, so
  # a pen migration that moved 47 RGB222 panel bytes there stayed 105/105 green.
  # This row compares the armed frame against a COMMITTED hash constant.
  add_test(NAME radial-armed-flash-golden
           COMMAND leafos-radial-tests --gate radial-armed-flash-golden)
  add_test(NAME radial-budget COMMAND leafos-radial-tests --gate radial-budget)
  # The sector labels' drop shadow is OFF by default, so the five polar goldens
  # are byte-identical to the pre-shadow renderer. This gate pins those hashes
  # AND shows the shadow changes the frame when armed (teeth).
  add_test(NAME radial-shadow-off-golden
           COMMAND leafos-radial-tests --gate radial-shadow-off-golden)
  # The three COMPOSITION pins in the radial binary: the medallion hub's rim
  # geometry, the armed flash's frames and the shadow-off polar goldens. They
  # pin the shipped pixels, so LEAFOS_DESIGN_GOLDENS may excuse them — and the
  # excuse is recorded by ctest itself through SKIP_RETURN_CODE (the binary
  # returns 77), which is what its DEFAULT summary counts without -V.
  set_tests_properties(radial-cover-hub radial-armed-flash-golden
    radial-shadow-off-golden PROPERTIES SKIP_RETURN_CODE 77)
  # ── the staged wheel path: nt_scroll drives selection and the collapse ──
  # (RADIAL_OS.md §4/§5/§10, nautilus NT_SCROLL.md). One entry per claim, so a
  # red gate names what broke.
  add_test(NAME radial-scroll-slow-exact
           COMMAND leafos-radial-tests --gate radial-scroll-slow-exact)
  add_test(NAME radial-scroll-accelerates
           COMMAND leafos-radial-tests --gate radial-scroll-accelerates)
  add_test(NAME radial-scroll-index-trigger
           COMMAND leafos-radial-tests --gate radial-scroll-index-trigger)
  add_test(NAME radial-scroll-index-dwell
           COMMAND leafos-radial-tests --gate radial-scroll-index-dwell)
  add_test(NAME radial-scroll-inert
           COMMAND leafos-radial-tests --gate radial-scroll-inert)
  add_test(NAME radial-scroll-budget
           COMMAND leafos-radial-tests --gate radial-scroll-budget)
  # The status band's CLOCK is the only indicator whose ink comes from the text
  # engine, so "it draws" needs a fixture with DIGITS; it lives in the radial unit
  # for that reason (v0.12.0).
  add_test(NAME status-band-clock
           COMMAND leafos-radial-tests --gate status-band-clock)
  # The hold-to-return hint: armed by arrival, expired by itself, beaten by a
  # refusal for the hub's one spare line (v0.12.0).
  add_test(NAME status-band-hint
           COMMAND leafos-radial-tests --gate status-band-hint)
  # ── BROWSE: the cursor grid (leafos_browse.h) ──────────────────────────
  # Row-major cursor, wrap at the row end, virtual rows, liked-only filter,
  # the cell geometry, the render contract, and the save round-trip where
  # the cursor persists in place of crate.selected.
  add_test(NAME browse-cursor COMMAND leafos-browse-tests --gate browse-cursor)
  add_test(NAME browse-filter COMMAND leafos-browse-tests --gate browse-filter)
  add_test(NAME browse-cell COMMAND leafos-browse-tests --gate browse-cell)
  add_test(NAME browse-render COMMAND leafos-browse-tests --gate browse-render)
  add_test(NAME browse-save COMMAND leafos-browse-tests --gate browse-save)
  # The grid's item source follows the mounted catalog: one cell per RELEASE
  # (16), not per record (165) — and the unmounted frame stays the placeholder.
  add_test(NAME browse-pack COMMAND leafos-browse-tests --gate browse-pack)
  # The REACH gate: the cursor is MOVED one detent at a time (LK_EV_ROTATE
  # through lk_tick), never set, and every cell 0..count-1 must be reached
  # exactly once, visible on the panel and addressable by the finger. This is
  # the row the defect (cell 9 unreachable with ten releases) would have failed.
  add_test(NAME browse-reach COMMAND leafos-reach-tests)
  # The status line's ring-band placement: model proof (placement, runs,
  # band/disc/row/content disjointness, armed-vs-cleared wiring) and the
  # re-baselined frame goldens (what moved: centre -> ring band).
  add_test(NAME status-band-placement COMMAND leafos-layers-tests --gate status)
  # Its ONE composition pin (HOME composed with the six sector words), split
  # into its own row so the switch can excuse it without excusing the model
  # proofs in the row above — which has no SKIP_RETURN_CODE and never reads
  # the switch.
  add_test(NAME status-band-label-pin COMMAND leafos-layers-tests --gate design)
  set_tests_properties(status-band-label-pin PROPERTIES SKIP_RETURN_CODE 77)
  add_test(NAME frame-golden-status COMMAND leafos-frame-golden-tests --gate status)
  # THE DESIGN PINS ARE THEIR OWN ROWS, and that is what makes
  # LEAFOS_DESIGN_GOLDENS visible instead of merely true. ctest's own skip
  # primitive is SKIP_RETURN_CODE: a switched-on run has the binary return 77,
  # ctest records the row as Skipped, and its DEFAULT summary counts it
  # ("***Skipped" per row, then "The following tests did not run:") — no -V,
  # no stdout archaeology. A passing row's stdout is discarded by ctest, which
  # is exactly why the previous attempt's DESIGN SKIP lines were invisible.
  # The properties stay in frame-golden-status above, which has NO
  # SKIP_RETURN_CODE and no branch on the switch: a switched-on run still
  # proves the aperture, the flush edge, the rim, the tap flash, the
  # determinism memcmp and the centre-line relocation.
  add_test(NAME frame-golden-home-clock COMMAND leafos-frame-golden-tests --golden home_clock)
  add_test(NAME frame-golden-playing-refusal COMMAND leafos-frame-golden-tests --golden playing_refusal)
  set_tests_properties(frame-golden-home-clock frame-golden-playing-refusal
    PROPERTIES SKIP_RETURN_CODE 77)
  # Kestrel as the single navigation authority: every sector and every
  # PLAYING wedge resolves through kestrel_resolve, back is the stack, and
  # pop at root is refused. The resolver test lives in the browse binary so
  # the navigation cut has one home (it needs a core + the generated table).
  add_test(NAME kestrel-resolve COMMAND leafos-browse-tests --gate kestrel-resolve)
  add_test(NAME kestrel-back COMMAND leafos-browse-tests --gate kestrel-back)
  add_test(NAME kestrel-agree COMMAND leafos-browse-tests --gate kestrel-agree)
  # ── the mounted catalog (leafos_pack.h, src/pack.c) ────────────────────
  # One entry per claim, so a red gate names what broke: the no-pack frame
  # (the pre-pack golden, unmounted), the mount and its bounded window, the
  # named refusals, the release tiles with their art and captions, and the
  # rotating medallion.
  add_test(NAME pack-no-mount-golden COMMAND leafos-pack-tests --gate no-mount-golden)
  add_test(NAME pack-mount COMMAND leafos-pack-tests --gate mount)
  add_test(NAME pack-refusals COMMAND leafos-pack-tests --gate refusals)
  add_test(NAME pack-tiles COMMAND leafos-pack-tests --gate tiles)
  add_test(NAME pack-tile-fallback COMMAND leafos-pack-tests --gate tile-fallback)
  add_test(NAME pack-medallion COMMAND leafos-pack-tests --gate medallion)
  # The centre's three rungs (pack -> cover -> disc) and the grid's
  # operability: every one of the 16 releases selectable, and the unmounted
  # grid refusing cell 8 again.
  add_test(NAME pack-medallion-fallback
           COMMAND leafos-pack-tests --gate medallion-fallback)
  add_test(NAME pack-reach COMMAND leafos-pack-tests --gate reach)
  # A SECOND successful mount must not corrupt the unmount baseline: mount,
  # mount, unmount returns the crate's eight AND the pre-mount frame (a page
  # that re-binds through lk_wasm_pack_bind is the real case). Not covered by
  # `pack-mount` (one success) or `pack-no-mount-golden` (one round trip).
  add_test(NAME pack-remount COMMAND leafos-pack-tests --gate remount)
  # THE MISSING HALF OF the placeholder golden: committed full-frame pins for a
  # MOUNTED pack (BROWSE's nine tiles + captions + cursor with the real face
  # bound, and PLAYING's decoded medallion), plus the teeth that a single
  # refused TILE/MEDALLION descriptor moves each pin.
  add_test(NAME pack-mounted-frames COMMAND leafos-pack-tests --gate mounted-frames)
  # The four PACK rows that pin a rendered frame: the unmounted placeholder, the
  # decoded medallion and its fallback, and a mounted pack's full frames. They
  # are composition, so the design switch may excuse them; pack integrity
  # (mount, refusals, tiles, tile-fallback, reach, remount) is NOT here and has
  # no skip code.
  set_tests_properties(pack-no-mount-golden pack-medallion
    pack-medallion-fallback pack-mounted-frames PROPERTIES SKIP_RETURN_CODE 77)

  # ── the transport the pips drive (input.c + media time) ────────────────
  # The PLAYING wedges through the event wire: play/pause toggles, NEXT/PREV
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
  add_executable(leafos-audio-desc-tests tests/test_audio_desc.c)
  target_include_directories(leafos-audio-desc-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(leafos-audio-desc-tests PRIVATE
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-audio-desc-tests PRIVATE leafos_core)
  add_test(NAME test_audio_desc COMMAND leafos-audio-desc-tests)

  # ── PLAYING's transport queue (weaver, leafos_core.h) ──────────────────
  # The one gate that pins "next/prev step TRACKS, inside one release": the
  # queue a mount loads (a 3-track release in the pinned fixture), the three
  # repeat outcomes, and the two ways the old crate.count arithmetic leaked
  # into the transport (an empty queue now refuses instead of modulo-ing, and
  # a step never moves the release).
  add_executable(leafos-queue-tests tests/test_weaver_queue.c)
  target_include_directories(leafos-queue-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(leafos-queue-tests PRIVATE
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-queue-tests PRIVATE leafos_core)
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
  add_executable(leafos-user-tests tests/test_user_image.c)
  target_include_directories(leafos-user-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_link_libraries(leafos-user-tests PRIVATE leafos_core)
  add_test(NAME test_user_image COMMAND leafos-user-tests)

  # THE TWO LIST SCREENS (v0.16.0): PLAYLIST (make / load / edit over the user
  # image's eight playlists, plus the LIKED row) and LISTENING HISTORY (the
  # session timeline, newest first, with UNTIMED drawn as UNTIMED). They are
  # screen modules, so they are linked against the same core the device gets:
  # the rows are the model's (leafos_user.h) and the render is the ONE text
  # pipeline. tests/test_screens_lists.c carries one named CASE per claim.
  add_executable(leafos-screens-tests tests/test_screens_lists.c)
  target_include_directories(leafos-screens-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  # ADD appends the TRANSPORT'S current entry, so the append path and the
  # "PLAYLIST FULL" refusal need a mounted catalog: the same PINNED fixture the
  # weaver gate mounts (pica/fixtures/catalog.seed.pack), never a hand-built
  # queue. Without a mount the gate still runs — it asserts the EMPTY refusal.
  target_compile_definitions(leafos-screens-tests PRIVATE
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-screens-tests PRIVATE leafos_core)
  add_test(NAME test_screens_lists COMMAND leafos-screens-tests)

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
  add_executable(leafos-liked-tests tests/test_liked_unify.c)
  target_include_directories(leafos-liked-tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/tests"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(leafos-liked-tests PRIVATE
    LEAFOS_KIN_ENGINES_DIR_BUILD="${LEAFOS_KIN_ENGINES_DIR}"
  )
  target_link_libraries(leafos-liked-tests PRIVATE leafos_core)
  add_test(NAME test_liked_unify COMMAND leafos-liked-tests)

  # ── THE SYNTHETIC HISTORY FIXTURE (docs/RADIAL_OS.md §14) ────────────────
  # tests/fixtures/history.synthetic.bin is an LU01 user image with SEVEN
  # FABRICATED listening sessions whose bytes were written by DRIVING the pinned
  # wasm module (dist/leafos-core.wasm) through tests/fixtures/history.synthetic.json
  # — the core's own lk_wasm_user_save, no CRC or layout re-implemented here.
  # This row is the artefact's LOCK: the generator regenerates in memory
  # (`--check`) and compares byte for byte, so a drifted blob, or a core change
  # that moves the image, fails HERE instead of in a screen nobody re-rendered.
  #
  # It needs NODE (it drives the published wasm), which is hosted and separate
  # from the C toolchain. A missing node is not a silent skip: under CI it is a
  # configure FAILURE (LEAFOS §8 F16 — a gate that cannot run must not read as
  # one that passed); locally it is a status line and the row is simply absent.
  find_program(LEAFOS_NODE node)
  if(LEAFOS_NODE)
    add_test(NAME history-fixture
      COMMAND "${LEAFOS_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/make-history-fixture.mjs" --check)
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
  add_library(leafos_core_wasm OBJECT
    ${LEAFOS_CORE_SOURCES}
    src/wasm_bridge.c
    "${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon/tests/scenes_color.c"
  )
  target_include_directories(leafos_core_wasm PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    # src/screens/layout.h: LEAFOS_CORE_SOURCES now carries
    # src/screens/layout.c, and draw.c/layers.c include its header — the wasm
    # object list must see the same include path the hosted build gets.
    "${CMAKE_CURRENT_SOURCE_DIR}/src/screens"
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
    "${LEAFOS_KESTREL_DIR}/include"
    "${LEAFOS_KESTREL_DIR}/views/generated"
    "${LEAFOS_PICA_DIR}/include"
    "${LEAFOS_WEAVER_DIR}/include"
  )

  # kestrel in the module: OBJECT for the same archive reason, and it is
  # three integer-only TUs with no libm symbol (kestrel's own purity gate
  # proves it), so they compile freestanding like the rest of this module.
  add_library(kestrel_wasm OBJECT
    "${LEAFOS_KESTREL_DIR}/src/stack.c"
    "${LEAFOS_KESTREL_DIR}/src/hit.c"
    "${LEAFOS_KESTREL_DIR}/views/generated/views.c"
  )
  target_include_directories(kestrel_wasm PUBLIC
    "${LEAFOS_KESTREL_DIR}/include"
    "${LEAFOS_KESTREL_DIR}/views/generated"
  )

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
    lk_wasm_init lk_wasm_event lk_wasm_tick
    lk_wasm_frame lk_wasm_frame_len lk_wasm_work lk_wasm_work_len
    # The sketch segment out (leafos_sketch.h, src/sketch.c): the OPS a frame
    # drew, in the same shape as the pixel readers above — offset, length, and
    # the segment's own wire frame_seq. lk_sketch_frame already owns the
    # answer; these three are the host's door to it, and the buffer lasts only
    # until the next verb.
    lk_wasm_sketch lk_wasm_sketch_len lk_wasm_sketch_seq
    lk_wasm_hash_lo lk_wasm_hash_hi
    lk_wasm_dirty_lines lk_wasm_panel_bytes lk_wasm_gfx_ops
    lk_wasm_touched_pixels lk_wasm_cycles lk_wasm_audio_margin lk_wasm_power
    lk_wasm_tick_index lk_wasm_playing lk_wasm_selection lk_wasm_screen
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
    $<TARGET_OBJECTS:kestrel_wasm>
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

  # The radial skeleton's module: NOT published, NOT in dist/. It exists so
  # radial-frame-determinism can compare a real wasm frame with the native one
  # without moving the bytes of the pinned artefact (see src/radial_wasm.c).
  # It links the same core objects plus src/radial.c and its own bridge, and
  # exports nothing but the radial surface and the frame/hash readers.
  add_library(leafos_radial_wasm OBJECT
    "${CMAKE_CURRENT_SOURCE_DIR}/src/radial_wasm.c"
  )
  target_include_directories(leafos_radial_wasm PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/leafos"
    "${LEAFOS_KIN_ENGINES_DIR}/gyrfalcon/include"
    "${LEAFOS_NAUTILUS_DIR}/include"
    "${LEAFOS_MORPHO_DIR}/include"
  )
  set(LEAFOS_RADIAL_WASM_EXPORTS
    lk_radial_wasm_init lk_radial_wasm_count lk_radial_wasm_em
    lk_radial_wasm_label_mode lk_radial_wasm_label lk_radial_wasm_index
    lk_radial_wasm_turn lk_radial_wasm_tick lk_radial_wasm_sel
    lk_radial_wasm_select
    lk_radial_wasm_angle lk_radial_wasm_sector_at lk_radial_wasm_draw
    lk_radial_wasm_hash_lo lk_radial_wasm_hash_hi
    lk_radial_wasm_frame lk_radial_wasm_frame_len
    lk_radial_wasm_work lk_radial_wasm_work_len lk_radial_wasm_heap_base
    lk_radial_wasm_text_bind lk_radial_wasm_atlas_bind
  )
  set(LEAFOS_RADIAL_EXPORT_FLAGS "")
  foreach(sym IN LISTS LEAFOS_RADIAL_WASM_EXPORTS)
    list(APPEND LEAFOS_RADIAL_EXPORT_FLAGS "LINKER:--export=${sym}")
  endforeach()
  add_executable(leafos-radial-wasm
    $<TARGET_OBJECTS:leafos_core_wasm>
    $<TARGET_OBJECTS:gyrfalcon_wasm>
    $<TARGET_OBJECTS:nautilus_wasm>
    $<TARGET_OBJECTS:morpho_wasm>
    $<TARGET_OBJECTS:kestrel_wasm>
    $<TARGET_OBJECTS:pica_wasm>
    $<TARGET_OBJECTS:weaver_wasm>
    $<TARGET_OBJECTS:leafos_radial_wasm>
  )
  target_link_options(leafos-radial-wasm PRIVATE
    "LINKER:--no-entry"
    ${LEAFOS_RADIAL_EXPORT_FLAGS}
  )
  set_target_properties(leafos-radial-wasm PROPERTIES
    OUTPUT_NAME "leafos-radial"
    SUFFIX ".wasm"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/radial"
  )
  message(STATUS "LEAFOS_CORE_WASM=ON — radial skeleton module links to ${CMAKE_CURRENT_BINARY_DIR}/radial/leafos-radial.wasm (not published)")
endif()
