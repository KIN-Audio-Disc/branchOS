# kin-engines — the repository-root gate.
#
# This repository is deliberately NOT one CMake project. Every engine is its own
# CMake root with its own presets, its own build tree and its own
# compile_commands.json (docs/REPO_TOPOLOGY.md; the header of each engine's
# CMakeLists.txt says "One CMake root => one compile_commands.json").
#
# So this root does NOT add_subdirectory() an engine. A superbuild would move
# CMAKE_SOURCE_DIR to this directory, and the engines that resolve paths against
# it would break — noctilio/tests/CMakeLists.txt alone does so in 18 places, and
# it is not this file's business to rewrite another engine's paths.
#
# What this root does instead is run the same per-engine triple that
# .github/workflows/gates.yml runs, so that ONE command at the repository root
# proves every engine:
#
#   cmake --preset host-debug
#   cmake --build --preset host-debug
#   ctest --preset host-tests
#
# Each engine keeps its own build directory (build/<preset>/ inside the engine,
# unchanged); nothing here is linked, installed, exported or consumed by a
# library. Adding an engine means adding one row to KIN_GATE_ENGINES.
cmake_minimum_required(VERSION 3.24)

project(kin-engines LANGUAGES NONE)

# ── The lane ─────────────────────────────────────────────────────────────
# Only host-debug is wired at the root. noctilio names its test presets
# host-tests* rather than after their configure preset, so a second lane needs a
# second row in the map below; nothing has asked for one, and a half-wired lane
# that silently ran the wrong suite would be worse than no lane.
set(KIN_GATE_PRESET "host-debug" CACHE STRING
    "Configure/build preset run inside every engine")
if(NOT KIN_GATE_PRESET STREQUAL "host-debug")
  message(FATAL_ERROR
    "the root gate only wires the host-debug lane (got KIN_GATE_PRESET="
    "'${KIN_GATE_PRESET}'). Add the matching row to the test-preset map below "
    "before exposing another lane here.")
endif()

# ── The engines ──────────────────────────────────────────────────────────
# Order is the order the summaries print in, not a build dependency: the engines
# are independent roots, and each one builds the sibling source it needs itself
# (weaver compiles ../pica/src, morpho builds ../gyrfalcon).
set(KIN_GATE_ENGINES "kdp;gyrfalcon;noctilio;nautilus;pica;weaver;morpho;arachnid;sepia;catalog"
    CACHE STRING "Engines the root gate configures, builds and tests")

# A cached list from before a new engine was added would silently green the
# root gate without that engine. Fail loudly instead of trusting stale state.
set(_kin_declared_engines "kdp;gyrfalcon;noctilio;nautilus;pica;weaver;morpho;arachnid;sepia;catalog")
foreach(_engine IN LISTS _kin_declared_engines)
  if(NOT _engine IN_LIST KIN_GATE_ENGINES)
    message(FATAL_ERROR
      "KIN_GATE_ENGINES is stale: '${_engine}' is missing. Remove the root "
      "build tree and reconfigure so the gate proves every engine.")
  endif()
endforeach()

# engine -> the CTest preset that engine itself uses for this lane. Every engine
# but noctilio reuses its configure preset name; noctilio's suite has always been
# named host-tests (docs/CI.md §1).
set(_kin_test_preset_kdp       host-debug)
set(_kin_test_preset_gyrfalcon host-debug)
set(_kin_test_preset_noctilio  host-tests)
set(_kin_test_preset_nautilus  host-debug)
set(_kin_test_preset_pica      host-debug)
set(_kin_test_preset_weaver    host-debug)
set(_kin_test_preset_morpho    host-debug)
set(_kin_test_preset_arachnid  host-debug)
set(_kin_test_preset_sepia     host-debug)
set(_kin_test_preset_catalog   host-debug)

enable_testing()

foreach(_engine IN LISTS KIN_GATE_ENGINES)
  if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_engine}/CMakePresets.json")
    message(FATAL_ERROR
      "KIN_GATE_ENGINES names '${_engine}', but "
      "${CMAKE_CURRENT_SOURCE_DIR}/${_engine}/CMakePresets.json does not exist. "
      "A gate that cannot configure an engine it claims to gate is unproven.")
  endif()
  if(NOT DEFINED _kin_test_preset_${_engine})
    message(FATAL_ERROR
      "no CTest preset is mapped for '${_engine}' in the root gate; add "
      "_kin_test_preset_${_engine} above.")
  endif()

  # Configure + build, in the engine's own source directory so its own presets
  # are the ones read. ALL, and a custom target with no OUTPUT, so the gate
  # re-configures and re-builds on every invocation instead of trusting a stale
  # build tree.
  add_custom_target(${_engine}-gate ALL
    COMMAND ${CMAKE_COMMAND} --preset ${KIN_GATE_PRESET}
    COMMAND ${CMAKE_COMMAND} --build --preset ${KIN_GATE_PRESET}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${_engine}"
    COMMENT "kin-engines gate: ${_engine} (configure + build, ${KIN_GATE_PRESET})"
    VERBATIM)

  # One CTest entry per engine, running that engine's own suite in its own build
  # tree. A red engine fails this test by name, so the report says which engine
  # broke instead of "the gate failed".
  add_test(NAME ${_engine}
    COMMAND ${CMAKE_CTEST_COMMAND} --preset ${_kin_test_preset_${_engine}}
            --output-on-failure
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${_engine}")
  set_tests_properties(${_engine} PROPERTIES LABELS "engine")
endforeach()
