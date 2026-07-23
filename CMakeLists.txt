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

# Apollo510L reserves 0x00530000..0x005fffff for radio OTA staging,
# descriptors, bond storage, and the CM4 BLE controller image. Generate a
# constrained copy of the NSX linker script so an oversized application can
# never overlap or erase radio firmware.
if(CMAKE_C_COMPILER_ID MATCHES "ARMClang|ArmClang")
    set(_ap510_vendor_linker
        "${CMAKE_CURRENT_LIST_DIR}/modules/nsx-ambiq-sdk/modules/nsx-core/src/apollo510L/armclang/linker_script_sbl.sct")
    set(_ap510_linker_match "MCU_MRAM 0x00410000 0x001F0000")
    set(_ap510_linker_replacement "MCU_MRAM 0x00410000 0x00120000")
    set(_ap510_linker_name "ap510l_ble_reserved.sct")
else()
    set(_ap510_vendor_linker
        "${CMAKE_CURRENT_LIST_DIR}/modules/nsx-ambiq-sdk/modules/nsx-core/src/apollo510L/gcc/linker_script_sbl.ld")
    set(_ap510_linker_match
        "MCU_MRAM     (rx)  : ORIGIN = 0x00410000, LENGTH = 2031616")
    set(_ap510_linker_replacement
        "MCU_MRAM     (rx)  : ORIGIN = 0x00410000, LENGTH = 1179648")
    set(_ap510_linker_name "ap510l_ble_reserved.ld")
endif()
file(READ "${_ap510_vendor_linker}" _ap510_linker_contents)
string(FIND "${_ap510_linker_contents}" "${_ap510_linker_match}" _ap510_linker_offset)
if(_ap510_linker_offset EQUAL -1)
    message(FATAL_ERROR "Expected Apollo510L MRAM region not found in ${_ap510_vendor_linker}")
endif()
string(REPLACE "${_ap510_linker_match}" "${_ap510_linker_replacement}"
    _ap510_linker_contents "${_ap510_linker_contents}")
set(NSX_LINKER_SCRIPT "${CMAKE_BINARY_DIR}/${_ap510_linker_name}")
file(WRITE "${NSX_LINKER_SCRIPT}" "${_ap510_linker_contents}")
unset(_ap510_linker_contents)
unset(_ap510_linker_match)
unset(_ap510_linker_replacement)
unset(_ap510_linker_offset)
unset(_ap510_linker_name)
unset(_ap510_vendor_linker)

include(${CMAKE_CURRENT_LIST_DIR}/cmake/nsx/nsx_app_bootstrap.cmake)

nsx_bootstrap_app(
    APP_ROOT "${CMAKE_CURRENT_LIST_DIR}"
    BOARD "${NSX_BOARD}"
    MODULES ${NSX_APP_MODULES}
)

include(${CMAKE_CURRENT_LIST_DIR}/cmake/Bluetooth.cmake)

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
    src/ble_peripheral.c
    src/bond_store.c
    src/bond_store_format.c
    src/cmsis_nn_result.c
    src/cmsis_nn_smoke.c
    src/main.c
    src/stdio_itm.c
)

target_include_directories(ap510dl_template PRIVATE src)

target_link_libraries(ap510dl_template PRIVATE
    ap510_ble_stack
    nsx::board_apollo510dL_evb
    nsx::runtime_core
    nsx::cmsis_nn
    "${NSX_BSP_LIB}"
    "${NSX_HAL_LIB}"
)

target_compile_options(ap510dl_template PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Werror
    -fstack-usage
    -fno-builtin-printf
    -include
    "${CMAKE_CURRENT_LIST_DIR}/ports/cordio/nsx_ble_compat.h"
)

nsx_finalize_app(ap510dl_template)
