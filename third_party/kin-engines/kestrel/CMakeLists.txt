# kestrel — the KIN navigation view table, owned in C.
#
# Screens, ring sectors, screen wedges, links and actions are declared in
# views/views.json and generated to C by tools/genviews/genviews.py (genops
# pattern, --check gate). src/ is the pure integer core: a fixed-capacity
# screen stack (stack.c) and the (angle, radius) hit-test resolver (hit.c).
# No heap, no float, no clock, no dependency on leafos.
#
# One CMake root => one compile_commands.json. The native build needs only
# cmake + clang.
cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED CMAKE_C_COMPILER)
  find_program(KESTREL_CLANG clang)
  if(KESTREL_CLANG)
    set(CMAKE_C_COMPILER "${KESTREL_CLANG}" CACHE FILEPATH "C compiler" FORCE)
  endif()
endif()

project(kestrel VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Freestanding, no float (guarded by -Werror=float-conversion), warnings are
# errors.
add_compile_options(-Wall -Wextra -Werror -ffreestanding -fno-builtin -Werror=float-conversion)

# Host sanitizers (never under a freestanding-only consumers' toolchain).
option(KESTREL_SANITIZE "Enable ASan + UBSan on host builds" OFF)
if(KESTREL_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer
                      -fno-sanitize-recover=undefined)
  add_link_options(-fsanitize=address,undefined)
endif()

# Switchable so a cross configure never links a host-only binary; default ON.
# The convention (and why) lives in ONE place: docs/TEST_SUITES.md.
option(KESTREL_BUILD_TESTS "Build CTest suite" ON)

# The navigation view and nothing else. views/generated/views.c is the
# generated table half (compiled in: generated or not, a float that reaches
# the archive is a purity violation, so the gate scans it as library source).
set(KESTREL_SOURCES
  src/stack.c
  src/hit.c
  views/generated/views.c
)

add_library(kestrel STATIC ${KESTREL_SOURCES})
target_include_directories(kestrel PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/views/generated"
)

if(KESTREL_BUILD_TESTS)
  enable_testing()

  add_executable(kestrel-stack-tests tests/test_stack.c)
  target_link_libraries(kestrel-stack-tests PRIVATE kestrel)
  add_test(NAME screen-stack COMMAND kestrel-stack-tests)

  add_executable(kestrel-hit-tests tests/test_hit.c)
  target_link_libraries(kestrel-hit-tests PRIVATE kestrel)
  add_test(NAME pointer-resolution COMMAND kestrel-hit-tests)

  # README.md promises both checks in CI; a check that can skip is not a check.
  # REQUIRED makes a missing interpreter a configure failure, and each command
  # fails the named CTest row on drift or a corrupt table.
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  add_test(NAME genviews-check
    COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/genviews/genviews.py --check
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME genviews-selftest
    COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/genviews/genviews.py --selftest
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

  # "Freestanding, integer-only, allocation-free: no float, no heap, no RNG, no
  # clock" (README.md, kin-engines AGENTS.md §2) is a *link* fact, so this gate
  # inspects the archive the build just produced: every undefined symbol must be
  # defined by libkestrel.a itself (sanitizer instrumentation is the one allowed
  # class), a named deny-list names heap/RNG/clock/libm/stdio, and a source scan
  # rejects float/double outside comments. Mirrors
  # gyrfalcon/tests/check_purity.cmake, but lives here instead of in tests/: the
  # contract's file list is closed, so the script is written to the binary dir
  # at configure time (build/ is never committed) rather than checked in.
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/check_purity.cmake" [===[
  # check_purity.cmake (generated at configure time by kestrel/CMakeLists.txt).
  # Inputs: NM, ARCHIVE, SRC_DIR, INC_DIR, GEN_DIR. A gate that cannot run must
  # fail: if nm is missing or unparsable the claim is unproven.
  set(failures 0)

  execute_process(
    COMMAND "${NM}" -P -u "${ARCHIVE}"
    OUTPUT_VARIABLE undef_out
    ERROR_VARIABLE undef_err
    RESULT_VARIABLE undef_rc)
  execute_process(
    COMMAND "${NM}" -P --defined-only "${ARCHIVE}"
    OUTPUT_VARIABLE def_out
    ERROR_VARIABLE def_err
    RESULT_VARIABLE def_rc)

  if(NOT undef_rc EQUAL 0 OR NOT def_rc EQUAL 0)
    message(SEND_ERROR
      "library-purity: cannot inspect ${ARCHIVE} with ${NM} "
      "(rc=${undef_rc}/${def_rc}: ${undef_err}${def_err}); the claim is unproven")
    return()
  endif()

  set(defined_syms "")
  string(REPLACE "\n" ";" def_lines "${def_out}")
  foreach(line IN LISTS def_lines)
    if(line MATCHES "^([^ \t]+)[ \t]+([A-Za-z])([ \t]|$)")
      if(NOT CMAKE_MATCH_2 STREQUAL "U")
        list(APPEND defined_syms "${CMAKE_MATCH_1}")
      endif()
    endif()
  endforeach()

  if(defined_syms STREQUAL "")
    message(SEND_ERROR
      "library-purity: no defined symbols parsed from ${ARCHIVE}; nm output "
      "format not understood, so the claim is unproven")
    return()
  endif()

  set(banned
    malloc calloc realloc reallocarray free reallocf
    rand srand random srandom arc4random rand_r drand48
    time clock gettimeofday clock_gettime times
    pow powf exp expf log logf log2 log10 sin sinf cos cosf tan tanf
    sqrt sqrtf cbrt hypot floor floorf ceil ceilf round roundf fmod fmodf
    printf fprintf sprintf snprintf vprintf puts putchar fwrite fopen
  )

  set(undef_names "")
  string(REPLACE "\n" ";" undef_lines "${undef_out}")
  foreach(line IN LISTS undef_lines)
    if(line MATCHES "^([^ \t]+)[ \t]+U([ \t]|$)")
      list(APPEND undef_names "${CMAKE_MATCH_1}")
    endif()
  endforeach()

  foreach(sym IN LISTS undef_names)
    string(REGEX REPLACE "^_+" "" bare "${sym}")
    list(FIND banned "${bare}" banned_idx)
    if(NOT banned_idx EQUAL -1)
      message(SEND_ERROR
        "library-purity: README.md forbids heap/RNG/clock/libm/stdio "
        "use in the library, but libkestrel.a references '${bare}'")
      math(EXPR failures "${failures}+1")
      continue()
    endif()
    if(bare MATCHES "^(asan|ubsan|sanitizer|stack_chk|cxa_|gcc_personality|dyld)")
      continue()
    endif()
    list(FIND defined_syms "${sym}" defined_idx)
    if(defined_idx EQUAL -1)
      message(SEND_ERROR
        "library-purity: README.md says the engine is freestanding and "
        "allocation-free, but '${sym}' is undefined and not defined by "
        "libkestrel.a (a new external dependency)")
      math(EXPR failures "${failures}+1")
    endif()
  endforeach()

  file(GLOB_RECURSE purity_sources "${SRC_DIR}/*.c" "${INC_DIR}/*.h"
       "${GEN_DIR}/*.c" "${GEN_DIR}/*.h")
  if(purity_sources STREQUAL "")
    message(SEND_ERROR "library-purity: no sources under ${SRC_DIR}")
    return()
  endif()
  foreach(src IN LISTS purity_sources)
    file(STRINGS "${src}" src_lines)
    set(lineno 0)
    foreach(line IN LISTS src_lines)
      math(EXPR lineno "${lineno}+1")
      string(REGEX REPLACE "/\\*.*\\*/" "" line "${line}")
      string(REGEX REPLACE "//.*$" "" line "${line}")
      if(line MATCHES "^[ \t]*\\*")
        continue()
      endif()
      if(line MATCHES "(^|[^A-Za-z0-9_])(float|double)([^A-Za-z0-9_]|$)")
        message(SEND_ERROR
          "library-purity: README.md says the engine is integer-only, but "
          "${src}:${lineno} uses a floating-point type: ${line}")
        math(EXPR failures "${failures}+1")
      endif()
    endforeach()
  endforeach()

  if(failures GREATER 0)
    message(SEND_ERROR "library-purity: ${failures} purity violation(s)")
    return()
  endif()
  message(STATUS "library-purity: freestanding — no heap/RNG/clock/libm/stdio "
                 "symbol, no external dependency, no float in src/, include/ "
                 "or views/generated/")
  ]===])
  add_test(NAME library-purity
    COMMAND ${CMAKE_COMMAND}
      -DNM=${CMAKE_NM}
      -DARCHIVE=$<TARGET_FILE:kestrel>
      -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src
      -DINC_DIR=${CMAKE_CURRENT_SOURCE_DIR}/include
      -DGEN_DIR=${CMAKE_CURRENT_SOURCE_DIR}/views/generated
      -P ${CMAKE_CURRENT_BINARY_DIR}/check_purity.cmake)
endif()
