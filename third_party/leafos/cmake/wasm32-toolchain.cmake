# Toolchain: wasm32 — RETIRED / HISTORICAL (Phase 4, AS cutover).
#
# No gate, workflow or release configures the `wasm32` preset any more; it is
# hidden in CMakePresets.json, CMakeLists.txt refuses LEAFOS_CORE_WASM=ON, and
# the C product sources this file compiled are gone. The AS World is the build
# authority for wasm bytes and dist/leafos-core.wasm is the pinned published
# artefact. This file is kept only with the hidden preset for historical
# inspection: nothing below is a release build authority.
#
# WHY THIS FILE EXISTED
# ---------------------
# CMakePresets.json named this path since the presets were written, and the file
# did not exist: `cmake --preset wasm32` could not configure. The historical
# browser artefact was built by the now-retired scripts/build-leafos-wasm.mjs
# (which pinned emscripten's clang and recorded the toolchain in
# dist/leafos-core.pin.json); this preset configured and compiled the same C
# sources under CMake, for a build inspectable with the rest of the project.
#
# THE COMPILER CHOICE IS DELIBERATE. A compiler whose DEFAULT target is wasm32 is used
# (emscripten's bundled clang, installed as `wasm32-clang` on this machine), not a
# multi-target clang with `--target=wasm32`: Apple clang cannot target wasm at all, and
# a multi-target clang silently resolves to its host default when the target flag is
# lost. The retired build-leafos-wasm.mjs probed that capability for the same reason.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR wasm32)

# No wasi libc here: the modules are linked by the build script, which supplies math
# members from the wasi-sdk sysroot explicitly. Compile probes only.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

find_program(_WASM_CC NAMES wasm32-clang
  HINTS /opt/homebrew/bin /usr/local/bin ENV LEAFOS_WASM_CLANG)
if(NOT _WASM_CC)
  message(FATAL_ERROR
    "wasm32-capable clang not found. The pinned compiler is emscripten's bundled "
    "clang (dist/leafos-core.pin.json records the exact one). Install it, or pass "
    "-DLEAFOS_WASM_CLANG=<path> / set the LEAFOS_WASM_CLANG environment variable.")
endif()

set(CMAKE_C_COMPILER "${_WASM_CC}")
set(CMAKE_C_COMPILER_TARGET "wasm32")

# THE SYSROOT IS NOT OPTIONAL. `--target=wasm32` alone finds no headers at all
# ("'math.h' file not found"), because a freestanding wasm triple has no libc; the
# headers come from emscripten's sysroot, which is what the shipped build uses for the
# musl math members. Resolved here rather than hardcoded to one Cellar revision:
#   1. -DLEAFOS_WASM_SYSROOT=... or $ENV{LEAFOS_WASM_SYSROOT}
#   2. emcc's own sysroot (authoritative: it is the toolchain the pin names)
#   3. the brew Cellar glob, newest last (a fallback, not the plan)
set(_LEAFOS_WASM_SYSROOT "" CACHE PATH "wasi/emscripten sysroot for the wasm32 build")
if(NOT _LEAFOS_WASM_SYSROOT AND DEFINED ENV{LEAFOS_WASM_SYSROOT})
  set(_LEAFOS_WASM_SYSROOT "$ENV{LEAFOS_WASM_SYSROOT}")
endif()
if(NOT _LEAFOS_WASM_SYSROOT)
  find_program(_EMCC NAMES emcc)
  if(_EMCC)
    execute_process(COMMAND "${_EMCC}" -print-sysroot
      OUTPUT_VARIABLE _emcc_sysroot OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET RESULT_VARIABLE _emcc_rc)
    if(_emcc_rc EQUAL 0 AND EXISTS "${_emcc_sysroot}/include/math.h")
      set(_LEAFOS_WASM_SYSROOT "${_emcc_sysroot}")
    endif()
  endif()
endif()
if(NOT _LEAFOS_WASM_SYSROOT)
  file(GLOB _candidates "/opt/homebrew/Cellar/emscripten/*/libexec/cache/sysroot")
  foreach(_c IN LISTS _candidates)
    if(EXISTS "${_c}/include/math.h")
      set(_LEAFOS_WASM_SYSROOT "${_c}")
    endif()
  endforeach()
endif()
if(NOT _LEAFOS_WASM_SYSROOT OR NOT EXISTS "${_LEAFOS_WASM_SYSROOT}/include/math.h")
  message(FATAL_ERROR
    "wasm32 sysroot not found (no include/math.h). Install emscripten (`brew install "
    "emscripten`) or pass -DLEAFOS_WASM_SYSROOT=<path to .../libexec/cache/sysroot>. "
    "Without it not even nautilus compiles: a freestanding wasm triple has no libc.")
endif()
message(STATUS "wasm32: sysroot ${_LEAFOS_WASM_SYSROOT}")
# -D_DEFAULT_SOURCE for the same reason as the arm toolchain: with -ffreestanding the
# libc hides M_PI, and nautilus (nt_ring.c) uses it. Same flag, same cause, both
# presets — the core must compile identically for the two targets it claims.
set(CMAKE_C_FLAGS_INIT "-O2 -ffreestanding -D_DEFAULT_SOURCE --sysroot=${_LEAFOS_WASM_SYSROOT}")

# stdlib-free on purpose: an import appearing in the module breaks the AudioWorklet
# contract (instantiated with an empty import object), and the build script's import
# check exists because that failure is silent otherwise.
# llvm-ranlib, NOT the host's. The host ranlib cannot index wasm objects: it emits
# "the table of contents is empty (no object file members ... define global symbols)"
# and the archive then links to nothing — a failure that looks like an empty library
# rather than a wrong tool. leafos's own CMakeLists warns about this around the pica
# module; the toolchain should have made it impossible instead of documenting it.
find_program(_WASM_RANLIB NAMES llvm-ranlib
  HINTS /opt/homebrew/opt/emscripten/libexec/llvm/bin /opt/homebrew/opt/llvm/bin)
find_program(_WASM_AR NAMES llvm-ar
  HINTS /opt/homebrew/opt/emscripten/libexec/llvm/bin /opt/homebrew/opt/llvm/bin)
if(_WASM_RANLIB)
  set(CMAKE_RANLIB "${_WASM_RANLIB}" CACHE FILEPATH "" FORCE)
endif()
if(_WASM_AR)
  set(CMAKE_AR "${_WASM_AR}" CACHE FILEPATH "" FORCE)
endif()

set(CMAKE_C_STANDARD_LIBRARIES "")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
