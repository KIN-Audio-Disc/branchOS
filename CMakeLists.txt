# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026, Ambiq
cmake_minimum_required(VERSION 3.24)
project(ap510dl_template LANGUAGES C CXX ASM)

set(NSX_BOARD "apollo510dL_evb" CACHE STRING "Target board")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL
    "Export commands for clangd and static-analysis tools" FORCE)

# Keep the edit/build cycle short. Change this cache value to a semicolon-
# separated list (for example "activation;convolution;nnsupport") or to ALL
# once the application needs more heliaCORE/CMSIS-NN operators.
set(NSX_CMSIS_NN_GROUPS "activation" CACHE STRING
    "ns-cmsis-nn operator groups compiled into the firmware")

include(${CMAKE_CURRENT_LIST_DIR}/cmake/nsx/modules.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/nsx/nsx_app_bootstrap.cmake)

nsx_bootstrap_app(
    APP_ROOT "${CMAKE_CURRENT_LIST_DIR}"
    BOARD "${NSX_BOARD}"
    MODULES ${NSX_APP_MODULES}
)

# NSX 0.7.8's packaged Lite board describes STACK_SIZE as bytes, while its
# startup source uses it as a uint32_t element count. Replace the generated
# definition at the application boundary without modifying registry content.
get_target_property(_nsx_board_definitions
    nsx_board_apollo510dL_evb_flags INTERFACE_COMPILE_DEFINITIONS)
list(REMOVE_ITEM _nsx_board_definitions STACK_SIZE=4096)
list(APPEND _nsx_board_definitions STACK_SIZE=1024)
set_target_properties(nsx_board_apollo510dL_evb_flags PROPERTIES
    INTERFACE_COMPILE_DEFINITIONS "${_nsx_board_definitions}")
unset(_nsx_board_definitions)

# The SDK's performance defaults are intentionally aggressive. Override them
# last for Debug builds so breakpoints, stepping, and floating-point behavior
# remain predictable while leaving Release unchanged.
target_compile_options(nsx_board_apollo510dL_evb_flags INTERFACE
    $<$<CONFIG:Debug>:-Og>
    $<$<CONFIG:Debug>:-fno-omit-frame-pointer>
    $<$<CONFIG:Debug>:-fno-fast-math>
)

add_executable(ap510dl_template
    src/cmsis_nn_result.c
    src/cmsis_nn_smoke.c
    src/main.c
    src/stdio_itm.c
)

target_include_directories(ap510dl_template PRIVATE src)

target_link_libraries(ap510dl_template PRIVATE
    nsx::board_apollo510dL_evb
    nsx::runtime_core
    nsx::cmsis_nn
)

target_compile_options(ap510dl_template PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Werror
    -fstack-usage
    -fno-builtin-printf
)

nsx_finalize_app(ap510dl_template)
