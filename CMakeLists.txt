# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026, Ambiq
cmake_minimum_required(VERSION 3.24)
project(ap510dl_template LANGUAGES C CXX ASM)

set(NSX_BOARD "apollo510dL_evb" CACHE STRING "Target board")
# Feature toggles. These now switch features on and off inside ONE application;
# they no longer select between separate, mutually exclusive runtimes.
option(AP510_ENABLE_BLE "Build the Cordio BLE stack and the KDP mirror" ON)
option(AP510_ENABLE_NEMAGFX "Build the Apollo510 NemaGFX GPU backend" ON)
option(AP510_ENABLE_WASM "Build the WAMR creative-code runtime" ON)
# The ASR bridge replaces the creative runtime rather than joining it: the
# model needs the SRAM that display/WASM/BLE statics occupy, and --gc-sections
# only reclaims it if main() never reaches app_runtime_start().
option(AP510_ENABLE_MICROZIP_BRIDGE
    "Boot straight into the MicroZip ASR RTT bridge instead of the creative runtime" OFF)
# Phase 0 is a ~13-minute measurement, not something to run on every boot.
option(AP510_RUN_PHASE0 "Run the MicroZip Phase 0 feasibility suite at startup" OFF)
option(AP510_ENABLE_USB_AUDIO "Build the TinyUSB UAC2/vendor transport (experimental)" OFF)
option(AP510_ENABLE_USB_MSC "Expose the eMMC as a USB mass-storage drive" ON)
option(AP510_PRESERVE_BLE_FLASH
    "Keep the existing BLE controller/storage region outside the application image" ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL
    "Export commands for clangd and static-analysis tools" FORCE)

# Keep the edit/build cycle short. Change this cache value to a semicolon-
# separated list (for example "activation;convolution;nnsupport") or to ALL
# once the application needs more heliaCORE/CMSIS-NN operators.
set(NSX_CMSIS_NN_GROUPS "activation;basicmath;convolution;fullyconnected;svd;nnsupport;transpose" CACHE STRING
    "ns-cmsis-nn operator groups compiled into the firmware")

include(${CMAKE_CURRENT_LIST_DIR}/cmake/nsx/modules.cmake)

# FreeRTOS is the single scheduling substrate for the whole application: audio
# services, the WASM sketch, the display and Cordio all run as tasks. It owns
# SysTick; the WSF port derives its millisecond clock from the kernel tick via
# ports/cordio/wsf_platform_freertos.c rather than owning the timer itself.
# The application owns priorities, heap, and isolation through FreeRTOSConfig.h.
add_library(nsx_freertos_config INTERFACE)
add_library(nsx::freertos_config ALIAS nsx_freertos_config)
target_include_directories(nsx_freertos_config INTERFACE
    "${CMAKE_CURRENT_LIST_DIR}/config"
)
if(NOT nsx-freertos IN_LIST NSX_APP_MODULES)
    list(APPEND NSX_APP_MODULES nsx-freertos)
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
endif()

include(${CMAKE_CURRENT_LIST_DIR}/cmake/nsx/nsx_app_bootstrap.cmake)

nsx_bootstrap_app(
    APP_ROOT "${CMAKE_CURRENT_LIST_DIR}"
    BOARD "${NSX_BOARD}"
    MODULES ${NSX_APP_MODULES}
)

# One application. Each option adds a feature to it; none of them selects a
# different runtime, and every combination links.
if(AP510_ENABLE_BLE)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/Bluetooth.cmake)
endif()
if(AP510_ENABLE_NEMAGFX)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/NemaGFX.cmake)
endif()
if(AP510_ENABLE_WASM)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/WAMR.cmake)
endif()
if(AP510_ENABLE_USB_AUDIO)
    message(FATAL_ERROR
        "AP510_ENABLE_USB_AUDIO is not hardware-ready yet. The UAC2 descriptors "
        "and isochronous PHY validation are still outstanding.")
endif()
if(AP510_ENABLE_USB_MSC)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/TinyUSB.cmake)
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

add_subdirectory(microzip)

add_executable(ap510dl_template
    src/cmsis_nn_result.c
    src/cmsis_nn_smoke.c
    src/main.c
    src/stdio_itm.c
    microzip/src/phase0/phase0.c
)

target_sources(ap510dl_template PRIVATE
    src/app_runtime.c
    src/audio_service.c
    src/default_sketch.c
    src/display_service.c
    src/emmc_store.c
    src/fs_storage.c
    src/id3.c
    src/kin_catalog.c
    src/kin_catalog_format.c
    third_party/fatfs/ff.c
    third_party/fatfs/ffsystem.c
    third_party/fatfs/ffunicode.c
    src/kdp_encoder.c
    src/kdp_stream.c
    src/kdp_transport.c
    src/kin_input.c
    src/library_manager.c
    src/native_mailbox.c
    src/wasm_engine.c
)

if(AP510_ENABLE_BLE)
    target_sources(ap510dl_template PRIVATE
        src/ble_peripheral.c
        src/bond_store.c
        src/bond_store_format.c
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

target_include_directories(ap510dl_template PRIVATE
    src
    third_party/fatfs
    microzip/src
    microzip/src/executor
    microzip/src/model
    microzip/src/frontend
    microzip/src/decoder
    microzip/src/app
    microzip/src/bridge
    microzip/src/phase0
)

if(AP510_ENABLE_MICROZIP_BRIDGE)
    target_compile_definitions(ap510dl_template PRIVATE MZ_ASR_BRIDGE=1)
endif()

if(AP510_RUN_PHASE0)
    target_compile_definitions(ap510dl_template PRIVATE MZ_RUN_PHASE0=1)
endif()
target_compile_definitions(ap510dl_template PRIVATE MZ_HOST_BUILD=0)

target_link_libraries(ap510dl_template PRIVATE
    microzip
    nsx::board_apollo510dL_evb
    nsx::runtime_core
    nsx::cmsis_nn
    nsx::cmsis_dsp
    "${NSX_BSP_LIB}"
    "${NSX_HAL_LIB}"
)

# FreeRTOS is unconditional: it is the scheduler for every task in the
# application, and NemaGFX and WAMR depend on its heap and mutexes regardless.
target_link_libraries(ap510dl_template PRIVATE nsx::freertos)

if(AP510_ENABLE_BLE)
    target_link_libraries(ap510dl_template PRIVATE ap510_ble_stack)
    # AP510_ENABLE_KDP gates the KDP characteristic in ble_peripheral.c. The
    # encoder and transport themselves are plain C with no switch: they are
    # always compiled, and always host-tested.
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_BLE=1 AP510_ENABLE_KDP=1)
    target_compile_options(ap510dl_template PRIVATE
        -include
        "${CMAKE_CURRENT_LIST_DIR}/ports/cordio/nsx_ble_compat.h"
    )
endif()

if(AP510_ENABLE_NEMAGFX)
    target_link_libraries(ap510dl_template PRIVATE ap510_nemagfx)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_NEMAGFX=1)
endif()

if(AP510_ENABLE_WASM)
    target_link_libraries(ap510dl_template PRIVATE ap510_wamr)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_WASM=1)
endif()

if(AP510_ENABLE_USB_MSC)
    target_sources(ap510dl_template PRIVATE
        src/usb_msc.c
        src/usb/usb_descriptors.c
    )
    target_link_libraries(ap510dl_template PRIVATE ap510_tinyusb)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_USB_MSC=1)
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
