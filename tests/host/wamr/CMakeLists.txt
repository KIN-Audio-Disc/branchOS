# Host-only WAMR build for the creative-template gate. Kept in its own
# directory because WAMR's runtime_lib.cmake appends -std=gnu99 to directory
# flags; leaking that into the main host suite breaks its C11 _Static_asserts.
cmake_minimum_required(VERSION 3.24)

get_filename_component(TEMPLATE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(WAMR_ROOT_DIR "${TEMPLATE_ROOT}/third_party/wamr")
if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "arm64|ARM64|aarch64|AARCH64")
    # Key on the PROCESSOR, not on APPLE. The original condition required
    # APPLE, so a Linux arm64 container (the dev-env image on Apple Silicon)
    # fell through to X86_64 and WAMR's posix_memmap.c reached MAP_32BIT,
    # which does not exist on aarch64. Linux CI runners need this too.
    set(WAMR_BUILD_TARGET "AARCH64")
else()
    set(WAMR_BUILD_TARGET "X86_64")
endif()
# Upstream's vendored platform directories are lowercase. Passing CMake's
# raw system name works on a case-insensitive macOS desk ("Darwin" finds
# "darwin"), but a Linux runner is case-sensitive and "Linux" finds nothing.
# Lowercase here, as upstream's own CMakeLists.txt does.
string(TOLOWER "${CMAKE_HOST_SYSTEM_NAME}" WAMR_BUILD_PLATFORM)
set(WAMR_BUILD_INTERP 1)
set(WAMR_BUILD_FAST_INTERP 1)
set(WAMR_BUILD_AOT 0)
set(WAMR_BUILD_FAST_JIT 0)
set(WAMR_BUILD_JIT 0)
set(WAMR_BUILD_LIBC_BUILTIN 1)
set(WAMR_BUILD_LIBC_WASI 0)
set(WAMR_BUILD_MULTI_MODULE 0)
set(WAMR_BUILD_LIB_PTHREAD 0)
set(WAMR_BUILD_THREAD_MGR 0)
set(WAMR_BUILD_SIMD 0)
set(WAMR_BUILD_REF_TYPES 0)
set(WAMR_BUILD_BULK_MEMORY 1)
set(WAMR_BUILD_SHARED_MEMORY 0)
# The device platform (platform/wasm/wamr, AP510) does NOT define
# OS_ENABLE_HW_BOUND_CHECK, so a guest door may call the core wasm's exports
# from inside a native import through the core's own exec_env (the pure-WAMR
# bridge in src/creative_guest.c). Darwin/Linux posix builds enable
# signal-based HW bound check by default, which refuses a nested call with a
# different exec_env ("invalid exec env"); disable it here so the host proves
# the same nesting contract the device has.
set(WAMR_DISABLE_HW_BOUND_CHECK 1)
include("${WAMR_ROOT_DIR}/build-scripts/runtime_lib.cmake")

add_library(host_wamr STATIC ${WAMR_RUNTIME_LIB_SOURCE})
target_include_directories(host_wamr PUBLIC "${WAMR_ROOT_DIR}/core/iwasm/include")
target_compile_options(host_wamr PRIVATE -w)
