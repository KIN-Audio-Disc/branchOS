cmake_minimum_required(VERSION 3.24)

# Version: read from the umbrella header, never restated here — the same
# single-source treatment gyrfalcon and noctilio already use.
# docs/VERSIONING.md.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/include/nautilus/nautilus.h" NAUTILUS_VERSION_H)
foreach(_part MAJOR MINOR PATCH)
  string(REGEX MATCH "#define NAUTILUS_VERSION_${_part} +([0-9]+)" _m "${NAUTILUS_VERSION_H}")
  set(NAUTILUS_VERSION_${_part} "${CMAKE_MATCH_1}")
endforeach()
project(nautilus VERSION ${NAUTILUS_VERSION_MAJOR}.${NAUTILUS_VERSION_MINOR}.${NAUTILUS_VERSION_PATCH} LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Switchable so a cross configure never links a host-only binary; default ON.
# The convention (and why) lives in ONE place: docs/TEST_SUITES.md.
option(NAUTILUS_BUILD_TESTS "Build CTest suite" ON)

add_library(nautilus
  src/nt_cursor.c
  src/nt_ring.c
  src/nt_polar.c
  src/nt_polar_i.c
  src/nt_wheel.c
  src/nt_scroll.c
  src/nt_motion.c
  src/nt_spring.c
)
# Split include dirs: the build tree keeps the source path (tests and any
# add_subdirectory consumer), the exported package gets a prefix-relative path
# so an installed tree is relocatable. The headers include each other by bare
# name ("nt_cursor.h"), which resolves inside include/nautilus/, so a consumer
# spells #include <nautilus/nautilus.h>. docs/PACKAGING.md.
target_include_directories(nautilus PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
)

# No _DEFAULT_SOURCE, deliberately. It was set on Linux so glibc would expose
# M_PI under -std=c11; nt_ring.c now carries its own constant, and no TU in this
# target uses any other MISC-namespace name (the define was PRIVATE, so only
# these sources could have needed it). Strict ANSI is the point: a library that
# drops into a freestanding cortex-m55 build must not depend on a hosted C
# library's namespace macros. Adding one back is a regression, not a fix.

# nt_polar.c / nt_ring.c call sinf/cosf; a STATIC archive cannot carry libm in
# its own link step, so the dependency travels with the exported target.
# nt_wheel.c, nt_polar_i.c and nt_scroll.c are integer-only and
# need none of it (decisions 9-13, 14, 19 and 20).
if(UNIX)
  target_link_libraries(nautilus PUBLIC m)
endif()

if(NAUTILUS_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# ── Install / CMake package ──────────────────────────────────────────────
# find_package(nautilus) + nautilus::nautilus. Only the static archive and the
# public headers under include/nautilus/ ship; tests/ never does.
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS nautilus
  EXPORT nautilusTargets
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(DIRECTORY include/nautilus DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# The export file *is* the package config (libm travels with the target).
install(EXPORT nautilusTargets
  FILE nautilusConfig.cmake
  NAMESPACE nautilus::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nautilus)

# Version comes from include/nautilus/nautilus.h via project(VERSION) above.
write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/nautilusConfigVersion.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion)

install(FILES "${CMAKE_CURRENT_BINARY_DIR}/nautilusConfigVersion.cmake"
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nautilus)
