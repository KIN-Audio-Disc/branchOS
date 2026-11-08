# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026, Ambiq
cmake_minimum_required(VERSION 3.24)

# Host-only entry point: `cmake --preset host-debug` builds the host unit tests
# with the native compiler and never touches the ARM toolchain or the NSX
# module registry. Everything below the guard is the firmware application.
if(AP510_HOST_TESTS)
    project(ap510dl_host_tests LANGUAGES C)
    enable_testing()
    add_subdirectory(tests/host)
    return()
endif()

project(ap510dl_template LANGUAGES C CXX ASM)

set(NSX_BOARD "apollo510dL_evb" CACHE STRING "Target board")
option(AP510_ENABLE_BLE "Build the preserved Cordio BLE application path" OFF)
option(AP510_ENABLE_NEMAGFX "Build the Apollo510 NemaGFX GPU backend" ON)
option(AP510_ENABLE_WASM "Build the WAMR creative-code runtime" ON)
option(AP510_ENABLE_USB_AUDIO "Build the TinyUSB UAC2/vendor transport (experimental)" OFF)
option(AP510_PRESERVE_BLE_FLASH
    "Keep the existing BLE controller/storage region outside the application image" ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL
    "Export commands for clangd and static-analysis tools" FORCE)

# ---- littlefs on a block device (docs/STORAGE.md) ----
#
# Vendored verbatim as third_party/littlefs (upstream v2.9.3, BSD-3-Clause).
# LFS_NO_MALLOC is not a preference here: this template has no heap to give a
# filesystem, so every cache littlefs would allocate is a static buffer in
# src/storage_lfs.c. The block device arrives from the caller as a
# kin_blockdev_io_t; the eMMC binding and the partition it lives in are a later
# stage, so nothing below is wired to a physical device yet.
#
# cache_size is derived from the device's page size at mount
# (kin_lfs_cache_size_for in src/storage_lfs.h), so the four page-sized static
# caches are sized by the largest page the build can serve. 4096 is the ULP NAND
# page — the product media — and a device that states a bigger page is refused
# with KIN_LFS_ERR_GEOMETRY. Lower it to 256 only for a build that must not pay
# the 16,672 B of statics; the firmware target keeps 4096.
set(AP510_LFS_MAX_PAGE_SIZE "4096" CACHE STRING
    "Largest device page size (bytes) the static littlefs caches are sized for")
set(AP510_LITTLEFS_DIR "${CMAKE_CURRENT_LIST_DIR}/third_party/littlefs")
add_library(ap510_littlefs STATIC
    "${AP510_LITTLEFS_DIR}/lfs.c"
    "${AP510_LITTLEFS_DIR}/lfs_util.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/storage_lfs.c"
)
target_include_directories(ap510_littlefs PUBLIC
    "${AP510_LITTLEFS_DIR}"
    "${CMAKE_CURRENT_LIST_DIR}/src"
)
target_compile_definitions(ap510_littlefs PUBLIC
    LFS_NO_MALLOC=1
    LFS_NO_DEBUG=1
    LFS_NO_WARN=1
    LFS_NO_ERROR=1
    KIN_LFS_MAX_PAGE_SIZE=${AP510_LFS_MAX_PAGE_SIZE}
)

# Keep the edit/build cycle short. Change this cache value to a semicolon-
# separated list (for example "activation;convolution;nnsupport") or to ALL
# once the application needs more heliaCORE/CMSIS-NN operators.
set(NSX_CMSIS_NN_GROUPS "activation" CACHE STRING
    "ns-cmsis-nn operator groups compiled into the firmware")

include(${CMAKE_CURRENT_LIST_DIR}/cmake/nsx/modules.cmake)

# The preserved Cordio application is a bare-metal build and owns SysTick.
# Keep FreeRTOS and the creative runtime out of that compatibility path so
# neither scheduler changes the timing assumptions of the existing BLE work.
if(AP510_ENABLE_BLE)
    list(REMOVE_ITEM NSX_APP_MODULES nsx-freertos)
else()
    # FreeRTOS is the scheduling substrate for native services and WASM. The
    # application owns priorities, heap, and isolation through FreeRTOSConfig.h.
    add_library(nsx_freertos_config INTERFACE)
    add_library(nsx::freertos_config ALIAS nsx_freertos_config)
    target_include_directories(nsx_freertos_config INTERFACE
        "${CMAKE_CURRENT_LIST_DIR}/config"
    )
    if(NOT nsx-freertos IN_LIST NSX_APP_MODULES)
        list(APPEND NSX_APP_MODULES nsx-freertos)
    endif()
endif()
set(NSX_APP_MODULE_DIR_nsx_freertos
    "modules/nsx-ambiq-sdk/modules/nsx-freertos")

# Apollo510L may already contain valuable radio work in
# 0x00530000..0x005fffff. Preserve it independently of whether BLE is part of
# this build. AP510_PRESERVE_BLE_FLASH=OFF is an explicit reclaim operation;
# the flashing tool remains conservative until it is changed separately.
if(AP510_PRESERVE_BLE_FLASH)
if(CMAKE_C_COMPILER_ID MATCHES "ARMClang|ArmClang")
    set(_ap510_vendor_linker
        "${CMAKE_CURRENT_LIST_DIR}/modules/nsx-ambiq-sdk/modules/nsx-core/src/apollo510L/armclang/linker_script_sbl.sct")
    set(_ap510_linker_match "MCU_MRAM 0x00410000 0x001F0000")
    set(_ap510_linker_replacement "MCU_MRAM 0x00410000 0x00120000")
    set(_ap510_linker_name "ap510l_ble_reserved.sct")
else()
    set(_ap510_vendor_linker
        "${CMAKE_CURRENT_LIST_DIR}/modules/nsx-ambiq-sdk/modules/nsx-core/src/apollo510L/gcc/linker_script_sbl.ld")
    # The vendor script's MRAM length moved with the nsx module bump
    # (2,031,616 -> 1,589,248 at nsx-core 7001d92132). Match the CURRENT vendor
    # text rather than a remembered one, and keep shrinking it to 1,179,648 so
    # the BLE area above 0x00530000 is preserved.
    set(_ap510_linker_match
        "MCU_MRAM     (rx)  : ORIGIN = 0x00410000, LENGTH = 1589248")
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
endif()

include(${CMAKE_CURRENT_LIST_DIR}/cmake/nsx/nsx_app_bootstrap.cmake)

nsx_bootstrap_app(
    APP_ROOT "${CMAKE_CURRENT_LIST_DIR}"
    BOARD "${NSX_BOARD}"
    MODULES ${NSX_APP_MODULES}
)

if(AP510_ENABLE_BLE)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/Bluetooth.cmake)
    message(STATUS
        "AP510_ENABLE_BLE=ON selects the preserved bare-metal BLE application; "
        "creative-runtime feature options are not linked")
else()
    if(AP510_ENABLE_NEMAGFX)
        include(${CMAKE_CURRENT_LIST_DIR}/cmake/NemaGFX.cmake)
    endif()

    if(AP510_ENABLE_WASM)
        include(${CMAKE_CURRENT_LIST_DIR}/cmake/WAMR.cmake)
    endif()

    if(AP510_ENABLE_USB_AUDIO)
        include(${CMAKE_CURRENT_LIST_DIR}/cmake/TinyUSB.cmake)
    endif()
endif()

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
    # catalog_mount lives in the image, not only in the host test: without this the
    # template passes test_catalog_mount while linking NO catalog code at all
    # (verified: 'nm ap510dl_template | grep catalog_mount' returned 0 symbols).
    src/catalog_mount.c
    src/cmsis_nn_result.c
    src/cmsis_nn_smoke.c
    src/main.c
    src/stdio_itm.c
)

if(AP510_ENABLE_BLE)
    target_sources(ap510dl_template PRIVATE
        src/ble_peripheral.c
        src/bond_store.c
        src/bond_store_format.c
    )
else()
    target_sources(ap510dl_template PRIVATE
        src/aic3204_i2c.c
        src/audio_service.c
        src/creative_runtime.c
        src/default_sketch.c
        src/display_service.c
        src/i2s_out.c
        src/kdp_encoder.c
        src/kdp_stream.c
        src/kdp_transport.c
        src/library_manager.c
        src/native_mailbox.c
        src/wasm_engine.c
    )
endif()

# Ambiq's prebuilt HAL archive contains a weak _sbrk stub that returns ENOSYS
# as a pointer. Since the HAL precedes nsx::system in this application's link
# order, it can satisfy newlib before the bounded NSX implementation is
# extracted from its archive. Compile that implementation directly into the
# executable so dynamic BLE attribute allocation always uses the real TCM heap.
if(AP510_ENABLE_BLE AND NOT CMAKE_C_COMPILER_ID MATCHES "ARMClang|ArmClang")
    target_sources(ap510dl_template PRIVATE
        modules/nsx-ambiq-sdk/modules/nsx-core/src/sbrk.c
    )
endif()

target_include_directories(ap510dl_template PRIVATE src)

target_link_libraries(ap510dl_template PRIVATE
    ap510_littlefs
    nsx::board_apollo510dL_evb
    nsx::runtime_core
    nsx::cmsis_nn
    "${NSX_BSP_LIB}"
    "${NSX_HAL_LIB}"
)

if(AP510_ENABLE_BLE)
    target_link_libraries(ap510dl_template PRIVATE ap510_ble_stack)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_BLE=1)
    target_compile_options(ap510dl_template PRIVATE
        -include
        "${CMAKE_CURRENT_LIST_DIR}/ports/cordio/nsx_ble_compat.h"
    )
else()
    target_link_libraries(ap510dl_template PRIVATE nsx::freertos)
endif()

if(NOT AP510_ENABLE_BLE AND AP510_ENABLE_NEMAGFX)
    target_link_libraries(ap510dl_template PRIVATE ap510_nemagfx)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_NEMAGFX=1)
endif()

if(NOT AP510_ENABLE_BLE AND AP510_ENABLE_WASM)
    target_link_libraries(ap510dl_template PRIVATE ap510_wamr)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_WASM=1)
endif()

if(NOT AP510_ENABLE_BLE AND AP510_ENABLE_USB_AUDIO)
    target_link_libraries(ap510dl_template PRIVATE ap510_tinyusb)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_USB_AUDIO=1)
endif()

target_compile_options(ap510dl_template PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Werror
    -fstack-usage
    -fno-builtin-printf
)

nsx_finalize_app(ap510dl_template)
