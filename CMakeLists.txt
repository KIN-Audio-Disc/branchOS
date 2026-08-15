# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026, Ambiq
cmake_minimum_required(VERSION 3.24)
project(ap510dl_template LANGUAGES C CXX ASM)

# ---------------------------------------------------------------------------
# Feature toggles
# ---------------------------------------------------------------------------
option(AP510_ENABLE_AIC3204 "Build the AIC3204 codec driver and audio DSP pipeline" OFF)
option(AP510_ENABLE_BLE "Build the BLE stack and the KDP mirror" ON)
set(AP510_BLE_HOST "miniBLE" CACHE STRING
    "BLE host stack: miniBLE (default) or cordio (legacy, pending removal). The
     migration of docs/BLE_MIGRATION.md is complete; cordio remains selectable
     only as a rollback lever until ble_peripheral.c's CM4-probe and recovery
     counters are ported (see the audit's step 3), then it is deleted.")
set_property(CACHE AP510_BLE_HOST PROPERTY STRINGS miniBLE cordio)
# Both host selection sites (below, and cmake/Bluetooth.cmake) branch on
# STREQUAL "miniBLE" with cordio as the else-fallthrough, so any other value --
# a typo, or a stale cache entry of the wrong type -- silently selects cordio
# instead of failing. That is how build/gcc-debug ended up carrying
# `AP510_BLE_HOST:BOOL=OFF` and quietly building the legacy host. Reject
# anything that is not one of the two hosts so the fallthrough cannot lie.
if(NOT AP510_BLE_HOST STREQUAL "miniBLE" AND NOT AP510_BLE_HOST STREQUAL "cordio")
    message(FATAL_ERROR
        "AP510_BLE_HOST must be 'miniBLE' or 'cordio', got '${AP510_BLE_HOST}'. "
        "A pre-existing build tree can hold a stale value of the wrong type: "
        "reconfigure with -DAP510_BLE_HOST=miniBLE, or delete the build "
        "directory. To build without Bluetooth use -DAP510_ENABLE_BLE=OFF.")
endif()

option(AP510_ENABLE_NEMAGFX "Build the Apollo510 NemaGFX GPU backend" ON)
option(AP510_ENABLE_WASM "Build the WAMR creative-code runtime" ON)
option(AP510_ENABLE_USB_AUDIO "Build the TinyUSB UAC2/vendor transport (experimental)" OFF)
option(AP510_ENABLE_USB_MSC "Expose the eMMC as a USB mass-storage drive" ON)
option(AP510_RENDERER_GYRFALCON
    "Run the Gyrfalcon software rasteriser (docs/GYRFALCON.md) instead of NemaGFX. Default ON: Gyrfalcon is the renderer; NemaGFX stays a rollback lever until the panel confirms, then is removed." ON)
option(AP510_PRESERVE_BLE_FLASH
    "Use the reduced (1.07 MiB) linker script to reserve space for the BLE controller" ON)
set(NSX_CMSIS_NN_GROUPS "activation;fullyconnected;softmax;nnsupport" CACHE STRING
    "ns-cmsis-nn operator groups compiled into the firmware (activation: smoke test; fullyconnected/softmax/nnsupport: heliaAOT audio_cmd model)")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL
    "Export commands for clangd and static-analysis tools" FORCE)

# ---------------------------------------------------------------------------
# Paths
# ---------------------------------------------------------------------------
set(VENDOR_DIR    "${CMAKE_CURRENT_LIST_DIR}/vendor")
set(SDK_DIR       "${VENDOR_DIR}/ambiq-sdk-5.2.0")
set(SDK_CMSIS_DIR "${SDK_DIR}/CMSIS/ARM/Include")
set(FREERTOS_DIR  "${VENDOR_DIR}/freertos/FreeRTOSv10.5.1")
set(CORDIO_DIR    "${VENDOR_DIR}/cordio/cordio")
set(UECC_DIR      "${VENDOR_DIR}/uecc/uecc")
set(SDK_HAL_DIR   "${SDK_DIR}/mcu/apollo510L/hal")
set(SDK_MCU_DIR   "${SDK_DIR}/mcu/apollo510L")
set(SDK_DEV_DIR   "${SDK_DIR}/devices")
set(SDK_UTILS_DIR "${SDK_DIR}/utils")
set(SDK_BSP_DIR   "${SDK_DIR}/boards/apollo510dL_evb/bsp")

# ---------------------------------------------------------------------------
# SoC + board compile definitions and flags
# ---------------------------------------------------------------------------
add_library(ap510_board_flags INTERFACE)
add_library(ap510::board_flags ALIAS ap510_board_flags)

target_compile_definitions(ap510_board_flags INTERFACE
    apollo510dL_evb
    AM_PACKAGE_BGA
    AM_PART_APOLLO510L
    ARMCM55
    PART_apollo510L
    gcc
    __FPU_PRESENT
    STACK_SIZE=4096
)
target_compile_options(ap510_board_flags INTERFACE
    -mthumb -mcpu=cortex-m55 -mfloat-abi=hard
    -fshort-enums -ffunction-sections -fdata-sections
    -fomit-frame-pointer -fno-exceptions
)
target_link_options(ap510_board_flags INTERFACE
    -mthumb -mcpu=cortex-m55 -mfloat-abi=hard
    -nostartfiles -static -fno-exceptions
    -Wl,--gc-sections,--entry,Reset_Handler

)

# ---------------------------------------------------------------------------
# CMSIS-Core headers
# ---------------------------------------------------------------------------
add_library(ap510_cmsis_core INTERFACE)
add_library(ap510::cmsis_core ALIAS ap510_cmsis_core)
target_include_directories(ap510_cmsis_core INTERFACE "${SDK_CMSIS_DIR}")

# ---------------------------------------------------------------------------
# Ambiq HAL headers + device headers
# ---------------------------------------------------------------------------
add_library(ap510_ambiq_headers INTERFACE)
target_include_directories(ap510_ambiq_headers INTERFACE
    "${SDK_DIR}/CMSIS/AmbiqMicro/Include"
    "${SDK_MCU_DIR}"
    "${SDK_HAL_DIR}"
    "${SDK_HAL_DIR}/mcu"
    "${SDK_DEV_DIR}"
    "${SDK_UTILS_DIR}"
)
target_link_libraries(ap510_ambiq_headers INTERFACE ap510::board_flags)

# ---------------------------------------------------------------------------
# Linker script
# ---------------------------------------------------------------------------
if(AP510_PRESERVE_BLE_FLASH)
    set(LINKER_SCRIPT "${VENDOR_DIR}/linker/apollo510l_ble.ld")
else()
    set(LINKER_SCRIPT "${VENDOR_DIR}/linker/apollo510l_full.ld")
endif()
message(STATUS "Linker script: ${LINKER_SCRIPT}")

# ---------------------------------------------------------------------------
# FreeRTOS kernel
# ---------------------------------------------------------------------------
set(FREERTOS_SRC_DIR "${FREERTOS_DIR}/Source")
set(FREERTOS_PORT_DIR "${FREERTOS_SRC_DIR}/portable/GCC/ARM_CM55_NTZ/non_secure")
add_library(ap510_freertos STATIC
    "${FREERTOS_SRC_DIR}/event_groups.c"
    "${FREERTOS_SRC_DIR}/list.c"
    "${FREERTOS_SRC_DIR}/queue.c"
    "${FREERTOS_SRC_DIR}/stream_buffer.c"
    "${FREERTOS_SRC_DIR}/tasks.c"
    "${FREERTOS_SRC_DIR}/timers.c"
    "${FREERTOS_PORT_DIR}/port.c"
    "${FREERTOS_PORT_DIR}/portasm.c"
    "${FREERTOS_SRC_DIR}/portable/MemMang/heap_4.c"
)
add_library(ap510::freertos ALIAS ap510_freertos)
target_compile_definitions(ap510_freertos PRIVATE
    $<TARGET_PROPERTY:ap510_board_flags,INTERFACE_COMPILE_DEFINITIONS>
)
target_compile_options(ap510_freertos PRIVATE
    $<TARGET_PROPERTY:ap510_board_flags,INTERFACE_COMPILE_OPTIONS>
)
target_include_directories(ap510_freertos PUBLIC
    "${FREERTOS_SRC_DIR}/include"
    "${FREERTOS_PORT_DIR}"
    "${CMAKE_CURRENT_LIST_DIR}/config"
)
target_link_libraries(ap510_freertos PUBLIC ap510::board_flags ap510::cmsis_core)

# ---------------------------------------------------------------------------
# Ambiq HAL library (built from SDK 5.2.0 source)
# ---------------------------------------------------------------------------
file(GLOB_RECURSE HAL_SOURCES "${SDK_HAL_DIR}/*.c")
# Exclude DSI (needs ThinkSi) only; TPIU is required for the SWO HIL
# printf path (am_hal_itm.c calls am_hal_tpiu_config()).
list(FILTER HAL_SOURCES EXCLUDE REGEX "am_hal_dsi\\.c$")
add_library(ap510_hal STATIC
    ${SDK_UTILS_DIR}/am_util_delay.c
    ${SDK_UTILS_DIR}/am_util_stdio.c
    ${HAL_SOURCES}
)
add_library(ap510::hal ALIAS ap510_hal)
target_link_libraries(ap510_hal PUBLIC ap510::board_flags ap510::cmsis_core)
target_include_directories(ap510_hal PUBLIC
    "${SDK_DIR}/CMSIS/AmbiqMicro/Include"
    "${SDK_DEV_DIR}"
    "${SDK_MCU_DIR}"
    "${SDK_HAL_DIR}"
    "${SDK_HAL_DIR}/mcu"
    "${SDK_UTILS_DIR}"
)
target_compile_definitions(ap510_hal PUBLIC NSX_AMBIQSUITE)
set_source_files_properties(${HAL_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
set_source_files_properties(
    ${SDK_UTILS_DIR}/am_util_delay.c
    ${SDK_UTILS_DIR}/am_util_stdio.c
    PROPERTIES COMPILE_OPTIONS "-w"
)

# ---------------------------------------------------------------------------
# Ambiq BSP library (built from SDK 5.2.0 source)
# ---------------------------------------------------------------------------
set(BSP_SOURCES
    "${SDK_BSP_DIR}/am_bsp.c"
    "${SDK_BSP_DIR}/am_bsp_pins.c"
)
add_library(ap510_bsp STATIC ${BSP_SOURCES})
add_library(ap510::bsp ALIAS ap510_bsp)
target_link_libraries(ap510_bsp PUBLIC ap510::board_flags ap510::hal)
target_include_directories(ap510_bsp PUBLIC
    "${SDK_BSP_DIR}"
    "${SDK_DEV_DIR}"
    "${SDK_MCU_DIR}"
)
target_compile_options(ap510_bsp PRIVATE -w)

# ---------------------------------------------------------------------------
# Startup + system code (from SDK 5.2.0)
# ---------------------------------------------------------------------------
set(STARTUP_SOURCES
    "${VENDOR_DIR}/startup/startup_gcc.c"
    "${VENDOR_DIR}/startup/system_apollo510L.c"
)

# ---------------------------------------------------------------------------
# BLE stack (optional)
# ---------------------------------------------------------------------------
if(AP510_ENABLE_BLE)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/Bluetooth.cmake)
endif()

# ---------------------------------------------------------------------------
# NemaGFX (optional)
# ---------------------------------------------------------------------------
if(AP510_ENABLE_NEMAGFX)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/NemaGFX.cmake)
endif()

# ---------------------------------------------------------------------------
# WAMR (optional)
# ---------------------------------------------------------------------------
if(AP510_ENABLE_WASM)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/WAMR.cmake)
endif()

# ---------------------------------------------------------------------------
# TinyUSB (optional)
# ---------------------------------------------------------------------------
if(AP510_ENABLE_USB_MSC)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/TinyUSB.cmake)
endif()

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
add_executable(ap510dl_template ${STARTUP_SOURCES}
    src/cmsis_dsp_smoke.c
    src/cmsis_nn_result.c
    src/cmsis_nn_smoke.c
    src/audio_cmd_aot_smoke.c
    src/main.c
    src/debug.c
    src/segger_rtt.c
    src/app_runtime.c
    src/audio_player.c
    src/audio_service.c
    src/cover_art.c
    src/coverflow_ui.c
    src/default_sketch.c
    src/display_service.c
    src/emmc_store.c
    src/fs_storage.c
    src/gyrfalcon_core.c
    src/gyrfalcon_raster.c
    src/gyrfalcon_prim.c
    src/gyrfalcon_compositor.c
    src/id3.c
    src/kin_catalog.c
    src/kin_catalog_format.c
    third_party/fatfs/ff.c
    third_party/fatfs/ffsystem.c
    third_party/fatfs/ffunicode.c
    src/kdp_encoder.c
    src/kdp_images.c
    src/kdp_jpeg_decode.c
    src/kdp_jpeg_encode.c
    src/kdp_lock.c
    src/kdp_resource_sender.c
    src/kdp_stream.c
    src/kdp_transport.c
    src/kdp_uplink.c
    src/kin_font.c
    src/kin_input.c
    src/library_manager.c
    src/beat_sync.c
    src/mixtape_format.c
    src/mixtape_sequencer.c
    src/mixtape_store.c
    src/mixtape_store_fatfs.c
    src/native_mailbox.c
    src/player_state.c
    src/track_list.c
    src/transition_engine.c
    src/trim_engine.c
    src/wasm_engine.c
)

target_include_directories(ap510dl_template PRIVATE
    src
    third_party/fatfs
    third_party/dr_libs
)

# Debug flags override (SDK performance defaults are aggressive)
target_compile_options(ap510_board_flags INTERFACE
    $<$<CONFIG:Debug>:-Og>
    $<$<CONFIG:Debug>:-fno-omit-frame-pointer>
    $<$<CONFIG:Debug>:-fno-fast-math>
)

target_link_libraries(ap510dl_template PRIVATE
    ap510::board_flags
    ap510::hal
    ap510::bsp
    ap510::freertos
)

target_link_options(ap510dl_template PRIVATE "-T${LINKER_SCRIPT}")

if(AP510_ENABLE_BLE)
    if(AP510_BLE_HOST STREQUAL "miniBLE")
        # miniBLE host (docs/BLE_MIGRATION.md §3 P0): standalone LE host +
        # raw-register transport. No ble_peripheral.c/nsx_ble_compat.h (those
        # are Cordio-only). Bond persistence is part of the miniBLE image
        # (docs/BLE_MIGRATION.md §3 P2 item 4): bond_store.c holds the
        # MRAM/PUF HAL and bond_store_core.c the host-neutral record logic,
        # with the Cordio shim compiled out via AP510_BLE_HOST_MINI. sbrk.c is
        # still compiled (shared block below): the app's dr_mp3 decoder needs a heap.
        target_sources(ap510dl_template PRIVATE
            src/ble_mini_host.c
            src/ble_mini_kdp.c
            src/ble_recovery.c
            src/bond_store.c
            src/bond_store_core.c
            src/bond_store_format.c
        )
        target_link_libraries(ap510dl_template PRIVATE miniBLE)
        target_compile_definitions(ap510dl_template PRIVATE
            AP510_ENABLE_BLE=1 AP510_ENABLE_KDP=1 AP510_BLE_HOST_MINI=1
        )
    else()
        target_sources(ap510dl_template PRIVATE
            src/ble_peripheral.c
            src/bond_store.c
            src/bond_store_core.c
            src/bond_store_format.c
        )
        target_link_libraries(ap510dl_template PRIVATE ap510_ble_stack)
        target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_BLE=1 AP510_ENABLE_KDP=1)
        target_compile_options(ap510dl_template PRIVATE
            -include "${CMAKE_CURRENT_LIST_DIR}/ports/cordio/nsx_ble_compat.h"
        )
    endif()

    # sbrk provides the heap for BOTH hosts. It is not Cordio-specific: the
    # app's dr_mp3 decoder (audio_player.c -> drmp3__malloc_default) calls
    # malloc, and without a bounded heap the newlib _sbrk writes past SRAM
    # (the miniBLE P0 image HardFaulted on exactly this). Compile directly so
    # the bounded heap wins over the prebuilt HAL's weak stub.
    target_sources(ap510dl_template PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/vendor/nsx-ambiq-sdk/modules/nsx-core/src/sbrk.c"
    )
endif()

if(AP510_ENABLE_NEMAGFX)
    target_link_libraries(ap510dl_template PRIVATE ap510_nemagfx)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_NEMAGFX=1)
endif()

if(AP510_RENDERER_GYRFALCON)
    # A/B swap (docs/GYRFALCON.md section 8 P2): display_service rasterises
    # with the Gyrfalcon software rasteriser + compositor instead of NemaGFX.
    # With this ON, the NemaGFX init/raster path is compiled out even if
    # AP510_ENABLE_NEMAGFX is also defined (the two never run together).
    target_compile_definitions(ap510dl_template PRIVATE AP510_RENDERER_GYRFALCON=1)
endif()

if(AP510_ENABLE_WASM)
    target_link_libraries(ap510dl_template PRIVATE ap510_wamr)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_WASM=1)
endif()

if(AP510_ENABLE_USB_MSC)
    target_sources(ap510dl_template PRIVATE
        src/cdc_protocol.c
        src/usb_cdc.c
        src/usb_msc.c
        src/usb/usb_descriptors.c
    )
    target_link_libraries(ap510dl_template PRIVATE ap510_tinyusb)
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_USB_MSC=1)
endif()

# ---------------------------------------------------------------------------
# AIC3204 codec + audio DSP pipeline (optional)
# ---------------------------------------------------------------------------
if(AP510_ENABLE_AIC3204)
    target_sources(ap510dl_template PRIVATE
        src/aic3204.c
        src/aic3204_dsp.c
        src/aic3204_peq.c
        src/aic3204_djm_eq.c
        src/audio_dsp.c
        src/tape_start.c
    )
    target_include_directories(ap510dl_template PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/src"
    )
    target_compile_definitions(ap510dl_template PRIVATE AP510_ENABLE_AIC3204=1)
endif()

target_compile_options(ap510dl_template PRIVATE
    -Wall -Wextra -Wpedantic -Werror
    -fstack-usage -fno-builtin-printf
)

# CMSIS-NN (vendored ns-cmsis-nn module)
set(NSX_BOARD_FLAGS_TARGET ap510_board_flags)
set(NSX_CMSIS_NN_GROUPS "${NSX_CMSIS_NN_GROUPS}")
add_subdirectory(
    "${CMAKE_CURRENT_LIST_DIR}/vendor/ns-cmsis-nn/nsx"
    "${CMAKE_CURRENT_BINARY_DIR}/_nsx/nsx_cmsis_nn")
target_link_libraries(ap510dl_template PRIVATE nsx_cmsis_nn)
target_compile_definitions(nsx_cmsis_nn PUBLIC ARM_MATH_AUTOVECTORIZE)

# heliaAOT-generated model module (deterministic C compiled from
# models/audio_cmd_int8.tflite; regenerate with `make model-aot`).
# The generated CMakeLists.txt links ${NSX_BOARD_FLAGS_TARGET} and
# nsx::cmsis_nn itself; we only inject the platform override header
# (AOT_PRINTF -> printf) and tame generated-code warnings.
set(NSX_BOARD_FLAGS_TARGET ap510_board_flags)
set(AUDIO_CMD_AOT_ATTRIBUTES_HEADER
    "${CMAKE_CURRENT_LIST_DIR}/config/aot_platform_override.h")
add_subdirectory(
    "${CMAKE_CURRENT_LIST_DIR}/modules/audio_cmd_aot"
    "${CMAKE_CURRENT_BINARY_DIR}/_nsx/audio_cmd_aot")
target_link_libraries(ap510dl_template PRIVATE nsx::audio_cmd_aot)
target_compile_features(audio_cmd_aot PRIVATE c_std_11)
# Generated code (and headers) legitimately lack trailing newlines and use
# unused callback parameters. PUBLIC so consumers compiling against the
# module's headers stay warning-clean.
target_compile_options(audio_cmd_aot PUBLIC
    -Wno-newline-eof
    -Wno-unused-parameter
)

# CMSIS-DSP (vendored ns-cmsis-dsp module; every function group is compiled
# and unused functions are dropped by --gc-sections).
set(NSX_BOARD_FLAGS_TARGET ap510_board_flags)
add_subdirectory(
    "${CMAKE_CURRENT_LIST_DIR}/modules/ns-cmsis-dsp/nsx"
    "${CMAKE_CURRENT_BINARY_DIR}/_nsx/nsx_cmsis_dsp")
target_include_directories(ap510dl_template PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/modules/ns-cmsis-dsp/Include")
target_link_libraries(ap510dl_template PRIVATE nsx::cmsis_dsp)

# Standard libraries (must appear after all archives)
target_link_libraries(ap510dl_template PRIVATE
    m c gcc nosys stdc++
)

# ---------------------------------------------------------------------------
# Post-build: generate .bin and print size
# ---------------------------------------------------------------------------
find_program(CMAKE_OBJCOPY arm-none-eabi-objcopy)
find_program(CMAKE_SIZE arm-none-eabi-size)
if(CMAKE_OBJCOPY)
    add_custom_command(TARGET ap510dl_template POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -Obinary
            $<TARGET_FILE:ap510dl_template>
            $<TARGET_FILE_DIR:ap510dl_template>/ap510dl_template.bin
        COMMENT "Generating ap510dl_template.bin")
endif()
if(CMAKE_SIZE)
    add_custom_command(TARGET ap510dl_template POST_BUILD
        COMMAND ${CMAKE_SIZE} $<TARGET_FILE:ap510dl_template>
        COMMENT "Printing image size")
endif()
# Map file
target_link_options(ap510dl_template PRIVATE
    -Wl,-Map,$<TARGET_FILE_DIR:ap510dl_template>/ap510dl_template.map
)
