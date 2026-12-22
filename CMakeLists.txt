# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026, Ambiq
cmake_minimum_required(VERSION 3.24)

# Host-only entry point: `cmake --preset host-debug` builds the host unit tests
# with the native compiler and never touches the ARM toolchain or the NSX
# module registry. Everything below the guard is the firmware application.
if(AP510_HOST_TESTS)
    project(branchos_host_tests LANGUAGES C)
    enable_testing()
    add_subdirectory(tests/host)
    return()
endif()

# The platform's version authority: tools/verify-versions.mjs reads this project()
# and derives versions.json; no second template version is typed anywhere.
project(branchos VERSION 0.1.0 LANGUAGES C CXX ASM)

set(NSX_BOARD "apollo510dL_evb" CACHE STRING "Target board")
# Integration stage 1: miniBLE, the bond store, the CDC line protocol and the
# RTIC-scheduled UI/audio/KDP image are ONE target. The old AP510_ENABLE_BLE
# switch (and its bare-metal fallback image) is gone; `make build-ble` is now an
# alias that builds and checks this same image.
option(AP510_ENABLE_NEMAGFX "Build the Apollo510 NemaGFX GPU backend" ON)
option(AP510_ENABLE_WASM "Build the WAMR creative-code runtime" ON)
option(AP510_ENABLE_USB_AUDIO "Build the TinyUSB UAC2/vendor transport (experimental)" OFF)
option(AP510_ENABLE_USB_MSC
    "Build USB mass storage: the littlefs partition as a drive a host can address (src/usb_msc.c)"
    OFF)
option(AP510_ENABLE_LEAFOS "Link the leafOS core (forced ON by AP510_UI_SOURCE=leafos)" OFF)
option(AP510_PRESERVE_BLE_FLASH
    "Keep the existing BLE controller/storage region outside the application image" ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL
    "Export commands for clangd and static-analysis tools" FORCE)

# ── owned codec C ABI (ADR 0005: one Rust archive per binary) ───────────────
# The codec engines are kin-lib's owned lib-id3/lib-jpeg/lib-mp3 crates. They
# compile INTO rust/rtic's staticlib (path deps in rust/rtic/Cargo.toml), so the
# image still links exactly ONE Rust archive (`libap510_rtic.a`); this sibling
# checkout supplies the C headers and the crate sources. The pin is CI's
# checkout of kin-lib (70306ed605794a612a6bb119c669acf997da970a). Fail closed.
set(KINLIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../kin-lib" CACHE PATH
    "kin-lib checkout providing the owned lib-* C ABI and crates")
if(NOT EXISTS "${KINLIB_DIR}/Cargo.toml")
    message(FATAL_ERROR
        "kin-lib checkout not found at '${KINLIB_DIR}'. The image's owned codec "
        "engines (lib-id3/lib-jpeg/lib-mp3, ADR 0005) are path dependencies of "
        "rust/rtic: clone kin-lib at 70306ed605794a612a6bb119c669acf997da970a "
        "beside this repo (../kin-lib) or pass -DKINLIB_DIR=<path>.")
endif()
foreach(_kinlib_header lib-id3/include/lib_id3.h lib-jpeg/include/lib_jpeg.h lib-mp3/include/lib_mp3.h)
    if(NOT EXISTS "${KINLIB_DIR}/crates/${_kinlib_header}")
        message(FATAL_ERROR "kin-lib checkout at '${KINLIB_DIR}' lacks crates/${_kinlib_header}")
    endif()
endforeach()

# The DSP engine's ONE backend (docs/DSP_ENGINE.md §Sequence 2). A single
# validated cache string, so neither "none" nor "both" is representable;
# an unknown value fails here rather than silently falling back.
set(BRANCHOS_DSP_BACKEND "cmsis" CACHE STRING
    "DSP engine backend: 'cmsis' (default) or 'noctilio'")
set_property(CACHE BRANCHOS_DSP_BACKEND PROPERTY STRINGS cmsis noctilio)
if(NOT BRANCHOS_DSP_BACKEND STREQUAL "cmsis" AND
   NOT BRANCHOS_DSP_BACKEND STREQUAL "noctilio")
    message(FATAL_ERROR
        "BRANCHOS_DSP_BACKEND='${BRANCHOS_DSP_BACKEND}' is not a DSP backend. "
        "Valid values: cmsis, noctilio.")
endif()

# WHICH UI THE RUNTIME DRIVES. This is the layer seam's build switch
# (src/ui_source.h), and it is a cache STRING rather than a pair of booleans so
# "neither" and "both" are unrepresentable:
#
#   as     (DEFAULT) src/ui_source_as.c — the pinned v4 creative guest draws
#                     through the leafOS doors into the ONE leafOS core at
#                     30 Hz; the core is the only renderer. Folds
#                     AP510_ENABLE_LEAFOS and AP510_ENABLE_WASM ON (see below).
#   legacy            src/ui_source_legacy.c — the legacy WASM sketch runtime,
#                     no leafOS core linked at all. Still buildable.
#   leafos            src/ui_source_leafos.c — the pinned leafOS core ticks the
#                     frame. Folds AP510_ENABLE_LEAFOS ON (see below). Still
#                     buildable.
set(AP510_UI_SOURCE "as" CACHE STRING
    "UI layer that produces the frame: 'as' (the v4 guest draws into one leafOS core), 'legacy' (WASM sketch runtime) or 'leafos' (native leafOS core)")
set_property(CACHE AP510_UI_SOURCE PROPERTY STRINGS as legacy leafos)
if(NOT AP510_UI_SOURCE STREQUAL "as" AND NOT AP510_UI_SOURCE STREQUAL "legacy"
   AND NOT AP510_UI_SOURCE STREQUAL "leafos")
    message(FATAL_ERROR
        "AP510_UI_SOURCE='${AP510_UI_SOURCE}' is not a UI source. Valid values: as, legacy, leafos.")
endif()
# A leafOS-backed UI is the leafOS core in the image by definition, so the UI
# choice folds the step-5 option ON here rather than asking for it twice. The
# reverse is NOT true and is deliberately left alone: AP510_ENABLE_LEAFOS=ON with
# the legacy UI keeps working exactly as it did (one arena, one tick, one frame
# hash from main.c) — that is the measurement build.
if((AP510_UI_SOURCE STREQUAL "as" OR AP510_UI_SOURCE STREQUAL "leafos")
   AND NOT AP510_ENABLE_LEAFOS)
    set(AP510_ENABLE_LEAFOS ON CACHE BOOL
        "Link the leafOS core (forced ON by the leafOS-backed UI source)" FORCE)
    message(STATUS "AP510_UI_SOURCE=${AP510_UI_SOURCE}: AP510_ENABLE_LEAFOS forced ON")
endif()
# The AS UI source instantiates WAMR (the guest); an image with WAMR disabled
# cannot silently fall back to a renderer it did not ask for.
if(AP510_UI_SOURCE STREQUAL "as" AND NOT AP510_ENABLE_WASM)
    set(AP510_ENABLE_WASM ON CACHE BOOL
        "Build the WAMR creative-code runtime (forced ON by AP510_UI_SOURCE=as)" FORCE)
    message(STATUS "AP510_UI_SOURCE=as: AP510_ENABLE_WASM forced ON")
endif()

# ---- storage layout: THE ONE GEOMETRY SOURCE (src/storage_emmc.h) ----
#
# Four numbers describe the storage this firmware owns: the medium's block size,
# littlefs' block size, the partition's first medium block and the partition's
# size in bytes. They live in src/storage_emmc.h and NOWHERE ELSE. This block
# does three things with them and nothing more:
#
#   1. reads the header's constants and derives the cache defaults FROM them,
#      failing the configure if the header stops stating one in the documented
#      form — so "the header owns the number" is a check, not a comment. A
#      second copy of any of the four numbers does not exist in this file;
#      the cache entries are initialised from the parsed values, never
#      restated.
#   2. turns the two layout knobs into compile definitions, so a build that says
#      -DAP510_EMMC_PARTITION_BYTES=... is exactly the build that mounts it;
#   3. writes <build>/emmc_geometry.json, which rust/tools provision-emmc reads.
#      That file is why the littlefs image the host writes, the partition the
#      firmware mounts and the LUN a USB host sees cannot disagree: they are the
#      same four resolved numbers, emitted once.
#
# Why the default partition is 64 MiB and not the old 4 MiB: the pinned
# ten-asset catalogue is 56,683,742 B of audio and its image is 58,413,056 B
# (docs/ASSETS.md §4), which a 4 MiB partition answered with
# KIN_ASSET_ERR_NOENT on a card that looked provisioned.
file(READ "${CMAKE_CURRENT_LIST_DIR}/src/storage_emmc.h" _ap510_storage_h)

# `#define KIN_EMMC_X ((uint32_t)NNNu)` — the form every geometry constant in
# the header is written in, so a change of style there fails this configure
# loudly instead of silently losing the number.
function(_ap510_geometry_constant name out)
    string(REGEX MATCH "define[ \t]+${name}[ \t]+\\(\\(uint32_t\\)([0-9]+)u*\\)"
        _match "${_ap510_storage_h}")
    if(NOT _match)
        message(FATAL_ERROR
            "src/storage_emmc.h no longer states ${name} as '((uint32_t)NNNu)'. "
            "It is the ONE geometry source this build, the LUN and "
            "rust/tools provision-emmc agree on; fix the header, not this parse.")
    endif()
    set(${out} "${CMAKE_MATCH_1}" PARENT_SCOPE)
endfunction()

_ap510_geometry_constant(KIN_EMMC_MEDIUM_BLOCK_BYTES _ap510_medium_block_bytes)
_ap510_geometry_constant(KIN_EMMC_LFS_BLOCK_BYTES _ap510_lfs_block_bytes)
_ap510_geometry_constant(KIN_EMMC_PARTITION_FIRST_BLOCK _ap510_first_block_default)
_ap510_geometry_constant(KIN_EMMC_PARTITION_BYTES _ap510_partition_bytes_default)

set(AP510_EMMC_PARTITION_BYTES "${_ap510_partition_bytes_default}" CACHE STRING
    "Bytes of the medium the filesystem and the MSC LUN own (src/storage_emmc.h: KIN_EMMC_PARTITION_BYTES)")
set(AP510_EMMC_PARTITION_FIRST_BLOCK "${_ap510_first_block_default}" CACHE STRING
    "Medium block offset 0 of the filesystem/LUN maps to (src/storage_emmc.h: KIN_EMMC_PARTITION_FIRST_BLOCK)")

foreach(_ap510_geometry_var
        AP510_EMMC_PARTITION_BYTES AP510_EMMC_PARTITION_FIRST_BLOCK)
    if(NOT "${${_ap510_geometry_var}}" MATCHES "^[0-9]+$")
        message(FATAL_ERROR
            "${_ap510_geometry_var}='${${_ap510_geometry_var}}' is not a byte/block count.")
    endif()
endforeach()

# A partition that is not a whole number of littlefs blocks is refused HERE,
# not rounded away at runtime: the image the host writes and the partition the
# firmware mounts have to be the same size, and a silent round-down is how they
# come apart.
math(EXPR _ap510_partition_blocks
    "${AP510_EMMC_PARTITION_BYTES} / ${_ap510_lfs_block_bytes}")
math(EXPR _ap510_partition_remainder
    "${AP510_EMMC_PARTITION_BYTES} % ${_ap510_lfs_block_bytes}")
if(NOT _ap510_partition_remainder EQUAL 0)
    message(FATAL_ERROR
        "AP510_EMMC_PARTITION_BYTES=${AP510_EMMC_PARTITION_BYTES} is not a whole number of "
        "${_ap510_lfs_block_bytes}-byte littlefs blocks (remainder ${_ap510_partition_remainder}). "
        "The provisioner writes an image of exactly this size and the firmware mounts exactly "
        "this many blocks; pick a multiple of ${_ap510_lfs_block_bytes}.")
endif()
if(_ap510_partition_blocks LESS 4)
    message(FATAL_ERROR
        "AP510_EMMC_PARTITION_BYTES=${AP510_EMMC_PARTITION_BYTES} is smaller than the four "
        "littlefs blocks a metadata pair and a file need.")
endif()

math(EXPR _ap510_partition_offset_bytes
    "${AP510_EMMC_PARTITION_FIRST_BLOCK} * ${_ap510_medium_block_bytes}")

file(WRITE "${CMAKE_BINARY_DIR}/emmc_geometry.json"
"{
  \"_comment\": [
    \"The storage geometry this build mounts, emitted by CMakeLists.txt from src/storage_emmc.h.\",
    \"rust/tools provision-emmc reads this file; it must never restate these numbers.\",
    \"partition_bytes is the littlefs image size AND the MSC LUN size AND the partition the firmware mounts.\"
  ],
  \"medium_block_bytes\": ${_ap510_medium_block_bytes},
  \"lfs_block_bytes\": ${_ap510_lfs_block_bytes},
  \"partition_first_block\": ${AP510_EMMC_PARTITION_FIRST_BLOCK},
  \"partition_bytes\": ${AP510_EMMC_PARTITION_BYTES},
  \"partition_lfs_blocks\": ${_ap510_partition_blocks},
  \"partition_offset_bytes\": ${_ap510_partition_offset_bytes},
  \"options\": {
    \"AP510_EMMC_PARTITION_BYTES\": \"${AP510_EMMC_PARTITION_BYTES}\",
    \"AP510_EMMC_PARTITION_FIRST_BLOCK\": \"${AP510_EMMC_PARTITION_FIRST_BLOCK}\"
  },
  \"capacity_is_measured\": false,
  \"capacity_note\": \"nsx-emmc v0.0.1 does not parse the card's CSD/EXT-CSD and reports block_count 0, so the partition is this build option, not a measurement of the fitted card\"
}
")
message(STATUS
    "storage geometry: partition ${AP510_EMMC_PARTITION_BYTES} B at medium block "
    "${AP510_EMMC_PARTITION_FIRST_BLOCK} (page ${_ap510_medium_block_bytes}, block "
    "${_ap510_lfs_block_bytes}, ${_ap510_partition_blocks} littlefs blocks) -> "
    "${CMAKE_BINARY_DIR}/emmc_geometry.json")

# ---- littlefs on a block device (docs/STORAGE.md) ----
#
# Vendored verbatim as third_party/littlefs (upstream v2.9.3, BSD-3-Clause).
# LFS_NO_MALLOC is not a preference here: this template has no heap to give a
# filesystem, so every cache littlefs would allocate is a static buffer in
# src/storage_lfs.c. The block device arrives from the caller as a
# kin_blockdev_io_t; src/storage_emmc.c binds that vtable to the board's eMMC
# through the NSX nsx-emmc module (docs/BOOT.md), and main.c mounts the image
# and the catalog at boot.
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

# nsx-emmc is declared in nsx.yml (so the module is vendored, locked and
# visible to `nsx sync`) but it is NOT added as a module subdirectory: its own
# CMakeLists.txt hard-refuses this board --
#
#   "nsx-emmc does not yet have a confirmed eMMC-populated board mapping for
#    NSX_AMBIQ_BOARD_NAME='apollo510dL_evb'"
#
# -- which is a statement about the module's board table, not about this board:
# the Apollo510D Lite BSP in the same SDK ships am_bsp_emmc_power_on(),
# am_bsp_sdio_pins_enable() and the g_AM_BSP_GPIO_SDIO0_* pin configs, and
# libam_hal.a ships am_hal_card_* for this part. So the module's two source
# files are compiled as the app library below, at the app boundary, in the same
# spirit as the STACK_SIZE override further down: registry content is not
# modified, and a generated file is corrected where it is consumed. Drop the
# list(REMOVE_ITEM) below once the module's board table lists apollo510dL_evb.
list(REMOVE_ITEM NSX_APP_MODULES nsx-emmc)

# There is no BLE/UI mutual exclusion: the UI source, the creative runtime and
# miniBLE are all compiled into the same scheduled image. AP510_UI_SOURCE still
# chooses WHICH UI source (as/legacy/leafos), not whether transports exist.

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
# TCM is fixed at 0x20000000..0x2003C000. The v8 leafOS bridge carries two
# 8 KiB capture/scratch arenas there; integration 1 adds the transport's IPC,
# KDP-stream and engine state. Neither fits beside the UI/WAMR arenas in TCM,
# so those specific objects' ZERO-INITIALISED bss goes into the existing
# SHARED_SRAM .sram_bss window. No vendored source byte or attribute is changed
# and no new memory model is invented: startup_gcc.c zeroes
# _ssram_bss.._esram_bss exactly as it zeroes TCM .bss.
set(_ap510_sram_bss_files
    "*libleafos_core.a*"
    "*libminiBLE.a*"
    "*libap510_ble_transport.a*"
    "*ble_mini_host.c.obj"
    "*ble_mini_kdp.c.obj"
    "*kdp_stream.c.obj"
    "*kdp_uplink.c.obj"
    "*bond_store.c.obj"
    "*bond_store_core.c.obj"
    "*bond_store_format.c.obj"
    # Integration 2: the one 5 KiB I2S playback ring belongs in the existing
    # SHARED_SRAM window, not the fixed 240 KiB TCM beside the UI/WAMR arenas.
    "*audio_board_bindings.c.obj"
    # Integration 3: the decode buffers and the caller-owned lib-mp3 instance
    # (16 KiB static bss) join the same owned SHARED_SRAM window. This is the
    # existing linker-script rewrite (no source attribute or vendored byte
    # change); TCM stays within budget.
    "*audio_player.c.obj"
)
# The vendored source above is compiled with the SDK's public include paths.
# Source-scoped includes keep the module SDK's headers first for every other
# firmware source; no vendored byte and no global include order is changed.
set(_ap510_vendor_hal_includes
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/ambiq-sdk-5.2.0/CMSIS/AmbiqMicro/Include"
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/ambiq-sdk-5.2.0/devices"
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/ambiq-sdk-5.2.0/mcu/apollo510L"
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal"
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/mcu"
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/ambiq-sdk-5.2.0/utils"
)
set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_i2s.c"
    PROPERTIES INCLUDE_DIRECTORIES "${_ap510_vendor_hal_includes}"
)
set(_ap510_sram_bss_exclude_files ${_ap510_sram_bss_files})
list(TRANSFORM _ap510_sram_bss_exclude_files REPLACE "\\.a\\*$" ".a")
string(REPLACE ";" " " _ap510_sram_bss_excludes "${_ap510_sram_bss_exclude_files}")
set(_ap510_sram_bss_includes "")
foreach(_ap510_sram_bss_file IN LISTS _ap510_sram_bss_files)
    # An archive member is named `libX.a(member.obj)` to ld: the trailing `*`
    # above matches the member part; the `(...)` below selects its sections.
    if(_ap510_sram_bss_file MATCHES "\\.a\\*$")
        # GNU ld names an archive member `libX.a(member.obj)`; `:` is the
        # documented separator for an archive-member wildcard in a linker
        # script input-section pattern.
        string(APPEND _ap510_sram_bss_includes
            "        ${_ap510_sram_bss_file}:*(.bss)\n        ${_ap510_sram_bss_file}:*(.bss*)\n")
    else()
        string(APPEND _ap510_sram_bss_includes
            "        ${_ap510_sram_bss_file}(.bss)\n        ${_ap510_sram_bss_file}(.bss*)\n")
    endif()
endforeach()
if(_ap510_linker_name STREQUAL "ap510l_ble_reserved.ld")
    string(REPLACE
        "        *(.bss)\n        *(.bss*)\n        *(COMMON)\n"
        "        EXCLUDE_FILE(${_ap510_sram_bss_excludes}) *(.bss)\n        EXCLUDE_FILE(${_ap510_sram_bss_excludes}) *(.bss*)\n        EXCLUDE_FILE(${_ap510_sram_bss_excludes}) *(COMMON)\n"
        _ap510_linker_contents "${_ap510_linker_contents}")
    string(REPLACE
        "        *(.sram_bss*)\n"
        "        *(.sram_bss*)\n${_ap510_sram_bss_includes}"
        _ap510_linker_contents "${_ap510_linker_contents}")
endif()
unset(_ap510_sram_bss_files)
unset(_ap510_sram_bss_excludes)
unset(_ap510_sram_bss_includes)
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

# The nsx-emmc sources, compiled at the application boundary (see the comment
# above the list(REMOVE_ITEM)). The target is named for what it is rather than
# `nsx_emmc` so it cannot be confused with the module's own target, and it
# depends on the module's declared requirements: nsx::interrupt for the SDIO
# line, nsx::soc_hal/nsx::core/nsx::board_flags as the module's CMakeLists
# declares. The include directory is the module's includes-api, which is what
# src/storage_emmc.c includes.
if(NOT DEFINED NSX_APP_MODULE_DIR_nsx_emmc)
    set(NSX_APP_MODULE_DIR_nsx_emmc "modules/nsx-ambiq-sdk/modules/nsx-emmc")
endif()
set(AP510_EMMC_DIR "${CMAKE_CURRENT_LIST_DIR}/${NSX_APP_MODULE_DIR_nsx_emmc}")
add_library(ap510_emmc STATIC
    "${AP510_EMMC_DIR}/src/nsx_emmc.c"
    "${AP510_EMMC_DIR}/src/apollo5/nsx_emmc.c"
)
target_include_directories(ap510_emmc PUBLIC "${AP510_EMMC_DIR}/includes-api")
target_link_libraries(ap510_emmc PUBLIC
    nsx::board_flags
    nsx::soc_hal
    nsx::core
    nsx::interrupt
)

# ---- USB device: TinyUSB, now part of the ONE image ----
#
# The config is src/usb/tusb_config.h (CFG_TUD_MSC=1, CFG_TUD_CDC=1,
# src/usb/tusb_config.h:55-56) and the board descriptors are
# src/usb/usb_descriptors.c (one composite MSC + CDC-ACM configuration). The
# stack is therefore always compiled: CDC is the transport src/cdc_protocol.c
# speaks through src/usb_cdc.c. AP510_ENABLE_USB_MSC now only decides whether
# the MSC LUN is offered to a host; it no longer decides whether USB exists.
#
# AP510_ENABLE_USB_AUDIO remains the hard-failing UAC2 stub in cmake/TinyUSB.cmake:
# two USB stacks in one image is not a configuration this tree can build.
set(AP510_TINYUSB_DIR "${CMAKE_CURRENT_LIST_DIR}/third_party/tinyusb")

add_library(ap510_tinyusb STATIC
    "${AP510_TINYUSB_DIR}/source/src/tusb.c"
    "${AP510_TINYUSB_DIR}/source/src/common/tusb_fifo.c"
    "${AP510_TINYUSB_DIR}/source/src/device/usbd.c"
    "${AP510_TINYUSB_DIR}/source/src/device/usbd_control.c"
    "${AP510_TINYUSB_DIR}/source/src/class/msc/msc_device.c"
    "${AP510_TINYUSB_DIR}/source/src/class/cdc/cdc_device.c"
    "${AP510_TINYUSB_DIR}/ambiq_port/apollo5/dcd_apollo5.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/usb/usb_descriptors.c"
)
# src/usb FIRST: it holds this board's tusb_config.h, which is what TinyUSB's
# tusb_option.h #includes. Put the vendored tree first and the AmbiqSuite
# default config would be used instead, silently losing CFG_TUD_MSC.
target_include_directories(ap510_tinyusb PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/src/usb"
    "${AP510_TINYUSB_DIR}/source/src"
    "${AP510_TINYUSB_DIR}/ambiq_port/apollo5"
)
target_link_libraries(ap510_tinyusb PUBLIC
    nsx::board_flags
    nsx::core
    nsx::soc_hal
    nsx::ambiq_hal
    nsx::ambiq_bsp
)
# Step 5b: the DCD's strong `am_usb_isr` is not edited. Rename it in the
# BUILT archive only, so the owned wrapper in src/usb_msc.c can call the
# original handler as `am_usb_isr_dcd` while GNU ld --wrap redirects the
# vector to `__wrap_am_usb_isr`. Vendored source bytes stay untouched.
find_program(AP510_OBJCOPY arm-none-eabi-objcopy REQUIRED)
add_custom_command(TARGET ap510_tinyusb POST_BUILD
    COMMAND "${AP510_OBJCOPY}" --redefine-sym am_usb_isr=am_usb_isr_dcd
        "$<TARGET_FILE:ap510_tinyusb>"
    COMMENT "Renaming the vendored DCD ISR for the RTIC USB wrap"
    VERBATIM
)
# The vendored DCD declares a typedef for documentation and never uses it;
# the image builds -Werror. Silence THAT warning for THAT file rather than
# weakening the image's flags or editing third_party/ (which is pinned).
set_source_files_properties("${AP510_TINYUSB_DIR}/ambiq_port/apollo5/dcd_apollo5.c"
    PROPERTIES COMPILE_OPTIONS "-Wno-unused-local-typedefs")

# ap510_littlefs used to be linked and never referenced, so its objects were
# never pulled out of the archive and its lack of the board's CPU/FPU flags
# never mattered. src/storage_emmc.c references it now, and the linker refuses
# the mix ("uses VFP register arguments ... does not", "ARM v8.1-M.mainline vs
# ARM v4T"). The library is declared above, before the board flags target
# exists, so the flags are attached here.
target_link_libraries(ap510_littlefs PUBLIC nsx::board_flags)

# The pinned miniBLE engine owns the connection slots, bond projection and
# recovery detectors. The target host only supplies events/actions, the
# clock and the HCI/MRAM/KDP effects. Defined unconditionally so its board
# flags can be attached once below, next to the miniUWB port's targets.
add_library(minible_engine STATIC
    third_party/kin-engines/minible/src/minible_abi.c
    third_party/kin-engines/minible/src/minible_lifecycle.c
    third_party/kin-engines/minible/src/minible_hci.c
    third_party/kin-engines/minible/src/minible_att.c
    third_party/kin-engines/minible/src/minible_bond.c
    third_party/kin-engines/minible/src/minible_recovery.c
)
target_include_directories(minible_engine PUBLIC
    third_party/kin-engines/minible/include
    third_party/kin-engines/minible
)

# Thin radio adapter over the pinned miniUWB engine. No SR1120 board binding
# exists yet, so this library is consumed by the host/HIL adapter tests rather
# than pulled into an image by --gc-sections.
add_subdirectory(ports/miniuwb)

# The pinned engine TUs are compiled outside the image target, so they need
# the same CPU/FPU flags explicitly: the linker refuses a ARMv4T/no-VFP mix.
# The host test build defines the same target names without nsx::board_flags,
# hence the TARGET guard here rather than in the port CMakeLists.
foreach(_engine_target IN ITEMS minible_engine miniuwb_adapter miniuwb_engine)
    if(TARGET ${_engine_target})
        target_link_libraries(${_engine_target} PUBLIC nsx::board_flags)
    endif()
endforeach()

# Integration stage 1: the radio transport, the GPU and the WASM runtime are
# all part of the one image. No image selects transports INSTEAD of the UI.
add_subdirectory(ports/miniBLE)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/Bluetooth.cmake)
# miniBLE's radio adapter includes the Apollo510L driver header, which in
# turn includes libmetal headers. The transport's PUBLIC include path
# puts the repo-owned bare-metal shadows first for those sources too.
target_link_libraries(miniBLE PUBLIC ap510_ble_transport)
# miniBLE.c single-sources the BLE identity via "../src/ble_ids.h";
# the app's src/ include directory makes that path resolve as it does
# in the host test build (tests/host/CMakeLists.txt).
target_include_directories(miniBLE PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src")

if(AP510_ENABLE_NEMAGFX)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/NemaGFX.cmake)
endif()

if(AP510_ENABLE_WASM)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/WAMR.cmake)
endif()

if(AP510_ENABLE_USB_AUDIO)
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

add_executable(branchos
    # catalog_mount lives in the image, not only in the host test: without this the
    # template passes test_catalog_mount while linking NO catalog code at all
    # (verified: 'nm branchos | grep catalog_mount' returned 0 symbols).
    # It is referenced for real now: src/storage_emmc.c calls kin_catalog_mount
    # from the boot path, so --gc-sections keeps it (docs/BOOT.md §4).
    # asset_store is the audio side of the same boot path: storage_boot() in
    # src/main.c binds it, verifies the manifest and resolves one asset, which
    # is what keeps the family in the image (config/image-symbols.json).
    # Integration 4: system_tasks.c hands that boot-bound store to the
    # decoder before player init, so playback reads littlefs through the same
    # manifest and one-page buffer; no FAT driver or second mount is added.
    src/arachnid_sink.c
    src/arachnid_sink_rtt.c
    third_party/kin-engines/arachnid/src/log.c
    third_party/kin-engines/gyrfalcon/src/ops_wire.c
    third_party/kin-engines/gyrfalcon/ops/generated/ops_emit.c
    src/asset_store.c
    src/catalog_mount.c
    src/cmsis_nn_result.c
    src/cmsis_nn_smoke.c
    src/main.c
    # Console: SEGGER RTT (docs/CONSOLIDATION-2026-11-09.md). debug_init() in
    # src/debug.c registers debug_stdio_callback with am_util_stdio_printf_init,
    # so printf() -> am_util_stdio_vprintf -> SEGGER_RTT_Write(0, ...). This
    # replaces nsx_itm_printf_enable()/am_hal_itm_print (SWO/ITM), which is why
    # src/main.c no longer calls it. src/stdio_itm.c stays because it is the
    # printf() override, not a transport: this link wraps newlib's _write_r with
    # an inert stub (modules/nsx-ambiq-sdk/modules/nsx-core/src/nsx_retarget.c:25,
    # via -Wl,--wrap=_write_r in the board flags), so dropping the override would
    # compile fine and boot silent. Its name and header comment are stale; the
    # shim moves into debug.c when stdio_itm.c is retired.
    src/debug.c
    src/segger_rtt.c
    src/stdio_itm.c
    src/storage_emmc.c
    # The one storage geometry the filesystem, the USB LUN and
    # rust/tools provision-emmc share, plus the ownership handshake that keeps a
    # host and the filesystem off the medium at the same time
    # (src/usb_medium.h). Always compiled: without AP510_ENABLE_USB_MSC the
    # handshake is inert and the geometry accessors still answer for the live
    # binding.
    src/usb_medium.c
)

# The geometry, from the cache options validated above — so the image mounts
# exactly the numbers <build>/emmc_geometry.json states. A build that starts
# from a stale cache directory still gets the numbers it was configured with.
target_compile_definitions(branchos PRIVATE
    KIN_EMMC_PARTITION_BYTES=${AP510_EMMC_PARTITION_BYTES}
    KIN_EMMC_PARTITION_FIRST_BLOCK=${AP510_EMMC_PARTITION_FIRST_BLOCK}
    # The image mounts littlefs, not FAT: src/audio_player.c streams the
    # owned lib-mp3 C ABI from the boot-bound /audio.index store instead of
    # inventing a second filesystem view. Non-image builds keep the original
    # FatFs client.
    AP510_AUDIO_PLAYER_IMAGE=1
)

# ONE source list: the transports are features of this image, not an alternate
# application. miniBLE, the MRAM bond journal, KDP uplink and the scheduled
# UI/audio services compile into the same executable. There is exactly one KDP
# lock owner: src/kdp_lock.c below owns init/acquire/release; no second
# implementation remains in the tree to collide with it at link time.
target_sources(branchos PRIVATE
    src/ble_mini_host.c
    src/ble_mini_kdp.c
    # Integration 2: the single Apollo510L vtable owner for I2S/DMA and
    # IOM/I2C. Its boot call is what keeps i2s_out_init and aic3204_i2c_init
    # (and the EQ registers behind the codec vtable) in the linked image.
    src/audio_board_bindings.c
    # The vendored Ambiq I2S driver is compiled here — unchanged bytes — from
    # the public SDK tree. libam_hal.a does not supply this source in the
    # image; the symbol check proves the HAL is live after --gc-sections.
    vendor/ambiq-sdk-5.2.0/mcu/apollo510L/hal/am_hal_i2s.c
    src/bond_store.c
    src/bond_store_core.c
    src/bond_store_format.c
    src/kdp_uplink.c
    src/aic3204_i2c.c
    # The EQ authority and its one register bridge are sources of the live
    # image target: output_init() applies the chosen preset between cold
    # start and I2S start. Until a device I2C HAL binds that backend,
    # --gc-sections can still drop these functions from the final ELF.
    # aic3204.c stays a separate owner-gated hardware driver.
    src/aic3204_dsp.c
    src/aic3204_peq.c
    src/audio_dsp.c
    src/audio_eq.c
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
    # The service layer: the four service inits and the `native` /
    # `library` tasks, which creative_runtime_start() used to do itself
    # (src/system_tasks.h) — the same work, in the same order, in one place.
    # The `library` task also runs the USB medium-ownership handshake
    # (usb_medium_service).
    src/system_tasks.c
    src/wasm_engine.c
    # The cross-task KDP lock, USB CDC transport and line protocol.
    src/kdp_lock.c
    src/kdp_resource_sender.c
    src/kdp_images.c
    src/kin_font.c
    # CDC: the unchanged line protocol over the TinyUSB CDC class
    # (src/usb/tusb_config.h:56, CFG_TUD_CDC=1) through src/usb_cdc.c, with
    # an owned backend adapter for the subsystems that have no board binding
    # yet. No protocol bytes and no vendored source were changed.
    src/usb_cdc.c
    src/cdc_protocol.c
    src/cdc_firmware_adapter.c
    # Integration 3/4: the ONE owner of the audio_player_* API in the image.
    # Its bounded lib-mp3 decode/dispatch (lib_mp3_* from the RTIC staticlib)
    # is called by the native RTIC task through src/system_tasks.c; CDC calls
    # the same owner and defines none of these symbols. In the image its source
    # is the boot-bound asset store (integration 4); the gain primitive goes
    # through the engine facade below, whose backend is chosen at build time
    # (no vendor/module byte edit).
    src/audio_player.c
)

# Phase 2: exactly one gain backend behind the facade. Both branches compile
# the facade itself; only the chosen backend's kernel source enters the image.
# The meter TUs and the CMSIS dot product are backend-independent: the meter
# observes the same post-gain block and uses the pinned in-repo CMSIS dot
# source on device (no vendored byte edit, no spectrogram/codec dependency).
# These sources and include paths are added after the branchos target exists;
# no image ABI symbol list and no vendored source is changed here.
target_sources(branchos PRIVATE
    src/dsp_engine.c
    src/dsp_meter.c
    modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_dot_prod_f32.c
)
if(BRANCHOS_DSP_BACKEND STREQUAL "cmsis")
    target_sources(branchos PRIVATE
        modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_scale_f32.c
    )
    target_compile_definitions(branchos PRIVATE BRANCHOS_DSP_BACKEND_CMSIS=1)
else()
    target_sources(branchos PRIVATE
        third_party/kin-engines/noctilio/src/dsp/gain.c
        third_party/kin-engines/noctilio/src/platform/scalar/dsp_backend.c
    )
    target_include_directories(branchos PRIVATE
        third_party/kin-engines/noctilio/include
        third_party/kin-engines/noctilio/src
    )
    target_compile_definitions(branchos PRIVATE BRANCHOS_DSP_BACKEND_NOCTILIO=1)
endif()

# The UI layer, behind src/ui_source.h: exactly one implementation is
# compiled. `legacy` must not link leafos_core and `leafos` must not compile
# the sketch source, so the choice is made here rather than with an #ifdef.
if(AP510_UI_SOURCE STREQUAL "as")
    target_sources(branchos PRIVATE
        src/ui_source_as.c
        # The v4 creative GUEST (leafos 2b46d7d) and its generated door
        # tables: it draws through DOORS into an adopted core. The UI source
        # above calls creative_guest_init()/creative_guest_tick(), which is
        # what keeps these objects in the image past --gc-sections.
        src/creative_guest.c
        src/generated/leafos_symbols.c
        src/generated/albatross_symbols.c
        # The device's input authority (src/kin_input.h): this source drains
        # its encoder position and press latch into lk_event records.
        src/kin_input.c
    )
    # The arena, the guest and the WAMR pool sit in Shared SRAM instead of
    # DTCM; the host build leaves the macro undefined and uses .bss.
    target_compile_definitions(branchos PRIVATE AP510_AS_UI_FIRMWARE=1)
elseif(AP510_UI_SOURCE STREQUAL "leafos")
    target_sources(branchos PRIVATE
        src/ui_source_leafos.c
        src/kin_input.c
    )
else()
    target_sources(branchos PRIVATE src/ui_source_legacy.c)
endif()

# Ambiq's prebuilt HAL archive contains a weak _sbrk stub that returns ENOSYS
# as a pointer. Since the HAL precedes nsx::system in this application's link
# order, it can satisfy newlib before the bounded NSX implementation is
# extracted from its archive. Compile that implementation directly into the
# executable. It is the named heap authority: nsx-core's bounded _sbrk
# (modules/nsx-ambiq-sdk/modules/nsx-core/src/sbrk.c) honours __HeapBase /
# __HeapLimit from the Apollo510L linker script. The same real TCM heap is the
# authority for libmetal allocation and src/nema_custom_malloc.h. No scheduler
# heap is linked.
if(NOT CMAKE_C_COMPILER_ID MATCHES "ARMClang|ArmClang")
    target_sources(branchos PRIVATE
        modules/nsx-ambiq-sdk/modules/nsx-core/src/sbrk.c
    )
endif()

# ── RTIC hardware-task foundation (steps 1-7 + integration 1) ────────────────────────────────
# The Rust half is a static archive with no allocator and is linked into the
# ONE image. Every cadence belongs to an RTIC hardware task: SysTick, STimer
# compare0 and the two ISR pends (IRQ 92 native, IRQ 95 USB). Integration 1
# folds the transports into this image instead of keeping a bare-metal twin.
find_program(RTIC_CARGO cargo REQUIRED)
    find_program(RTIC_OBJCOPY arm-none-eabi-objcopy REQUIRED)
    set(RTIC_TARGET_DIR "${CMAKE_BINARY_DIR}/rtic-target")
    set(RTIC_ARCHIVE
        "${RTIC_TARGET_DIR}/thumbv8m.main-none-eabihf/release/libap510_rtic.a")
    set(RTIC_RENAMED_ARCHIVE "${RTIC_TARGET_DIR}/libap510_rtic_cmain.a")

    # RTIC 2 always emits a `#[no_mangle] main`. Step 3 keeps C `main()` as
    # the boot entry, so rename the inert RTIC entry in the archive rather
    # than changing the C boot path or allowing duplicate symbols. The
    # NVIC-bound handlers (am_software0_isr, am_stimer_cmpr0_isr,
    # am_software3_isr) and the generated SysTick handler are left untouched.
    add_custom_command(
        OUTPUT "${RTIC_RENAMED_ARCHIVE}"
        COMMAND ${CMAKE_COMMAND} -E env "CARGO_TARGET_DIR=${RTIC_TARGET_DIR}"
            "${RTIC_CARGO}" build --locked --release
            --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/rust/rtic/Cargo.toml"
            --target thumbv8m.main-none-eabihf
        COMMAND "${RTIC_OBJCOPY}" --redefine-sym main=__rtic_generated_main
            "${RTIC_ARCHIVE}" "${RTIC_RENAMED_ARCHIVE}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/rtic/Cargo.toml"
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/rtic/Cargo.lock"
            "${CMAKE_CURRENT_SOURCE_DIR}/.cargo/config.toml"
            "${CMAKE_CURRENT_SOURCE_DIR}/rust-toolchain.toml"
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/rtic/src/lib.rs"
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/rtic/src/ffi.rs"
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/rtic/src/tasks.rs"
            "${CMAKE_CURRENT_SOURCE_DIR}/rust/rtic/src/panic.rs"
            "${KINLIB_DIR}/Cargo.toml"
            "${KINLIB_DIR}/Cargo.lock"
        COMMENT "Building the RTIC 2 hardware-task bridge with the owned codec C ABI (one Rust archive)"
        VERBATIM
    )
    add_custom_target(ap510_rtic_archive DEPENDS "${RTIC_RENAMED_ARCHIVE}")
    add_library(ap510_rtic STATIC IMPORTED GLOBAL)
    set_target_properties(ap510_rtic PROPERTIES
        IMPORTED_LOCATION "${RTIC_RENAMED_ARCHIVE}")
    add_dependencies(ap510_rtic ap510_rtic_archive)
    target_link_libraries(branchos PRIVATE ap510_rtic)
    # Force the strong Rust handlers and the declared step-5b ABI into the
    # image so --gc-sections cannot silently lose a vector target or a call-in.
    # The vendor startup's weak aliases
    # (vendor/startup/startup_gcc.c:96,96ff,141-144,327-330) are overridden by
    # these strong definitions. SysTick is a core exception: --wrap plus
    # --defsym makes the vector resolve to our owned C wrapper, which calls
    # RTIC's `SysTick`. The redirects remain necessary without a scheduler:
    # the startup still declares a weak SysTick_Handler alias and the TinyUSB
    # DCD still defines am_usb_isr (both wrappers are owned C, no RTOS port).
    target_link_options(branchos PRIVATE
        # The manifest name for the vendored Ambiq I2S HAL is the owned anchor
        # in src/audio_board_bindings.c; force it past --gc-sections along
        # with the rest of the live audio path.
        "-Wl,-u,am_hal_i2s"
        "-Wl,-u,i2s_out_init"
        "-Wl,-u,aic3204_i2c_init"
        "-Wl,-u,am_software0_isr"
        "-Wl,-u,am_stimer_cmpr0_isr"
        "-Wl,-u,am_software3_isr"
        "-Wl,-u,SysTick"
        "-Wl,-u,__wrap_SysTick_Handler"
        "-Wl,--wrap=SysTick_Handler"
        "-Wl,--defsym=SysTick_Handler=__wrap_SysTick_Handler"
        "-Wl,-u,ap510_rtic_native_mailbox"
        "-Wl,-u,ap510_rtic_post_event"
        "-Wl,-u,ui_source_tick"
        "-Wl,-u,usb_medium_service"
        "-Wl,-u,system_tasks_ble_housekeeping"
        "-Wl,-u,system_tasks_usb_poll"
        # Integration 3: the bounded decode loop and its one C call target
        # must survive --gc-sections with the native IRQ 92 hand-off.
        "-Wl,-u,system_tasks_audio_decode"
        "-Wl,-u,audio_player_task"
        "-Wl,-u,ble_mini_host_poll"
        "-Wl,-u,cdc_protocol_init"
        # One lock owner, all three entry points forced into the map so the
        # build-ble alias can count them and fail on a second implementation.
        "-Wl,-u,kdp_lock_init"
        # ADR 0005: the owned codec C ABI objects live in the one RTIC staticlib
        # (kin-lib's lib-id3/lib-jpeg/lib-mp3 rlibs, extern-crate'd in
        # rust/rtic/src/lib.rs). --gc-sections must not drop them before the C
        # consumers (src/audio_player.c and the lib-jpeg callers) resolve.
        "-Wl,-u,lib_id3_parse"
        "-Wl,-u,lib_jpeg_info"
        "-Wl,-u,lib_jpeg_decode"
        "-Wl,-u,lib_jpeg_encode"
        "-Wl,-u,lib_mp3_open"
        "-Wl,-u,lib_mp3_read"
        "-Wl,-u,lib_mp3_get_info"
        "-Wl,-u,lib_mp3_close"
    )

target_include_directories(branchos PRIVATE
    src
    rust/rtic/include
    "${KINLIB_DIR}/crates/lib-id3/include"
    "${KINLIB_DIR}/crates/lib-jpeg/include"
    "${KINLIB_DIR}/crates/lib-mp3/include"
    modules/ns-cmsis-dsp/Include
    modules/ns-cmsis-dsp/PrivateInclude
    third_party/kin-engines/arachnid/include
    third_party/kin-engines/gyrfalcon/include
    third_party/kin-engines/gyrfalcon/ops/generated
)

target_link_libraries(branchos PRIVATE
    ap510_littlefs
    ap510_emmc
    nsx::board_apollo510dL_evb
    nsx::runtime_core
    nsx::cmsis_nn
    "${NSX_BSP_LIB}"
    "${NSX_HAL_LIB}"
)

# One image: storage, radio, GPU, WAMR, USB and the RTIC bridge are all linked
# here. Storage comes up before the radio and the runtime (docs/BOOT.md §2).
target_compile_definitions(branchos PRIVATE AP510_STORAGE_EMMC_DEVICE=1)
# Integration 2: select the native HAL half of src/audio_board_bindings.c.
# Host suites compile the same TU without this define and inject fakes.
target_compile_definitions(branchos PRIVATE AP510_AUDIO_BOARD_NATIVE=1)

target_link_libraries(branchos PRIVATE miniBLE minible_engine ap510_ble_transport)
# Panic capture has no owner task to drain it in the one scheduled image, so
# panic_dump.h's compile-out stubs are explicit.
target_compile_definitions(branchos PRIVATE AP510_ENABLE_PANIC_DUMP=0)

if(AP510_ENABLE_NEMAGFX)
    target_link_libraries(branchos PRIVATE ap510_nemagfx)
    target_compile_definitions(branchos PRIVATE AP510_ENABLE_NEMAGFX=1)
endif()

if(AP510_ENABLE_WASM)
    target_link_libraries(branchos PRIVATE ap510_wamr)
    target_compile_definitions(branchos PRIVATE AP510_ENABLE_WASM=1)
endif()

if(AP510_ENABLE_USB_AUDIO)
    target_compile_definitions(branchos PRIVATE AP510_ENABLE_USB_AUDIO=1)
endif()

# The TinyUSB stack and the ISR wrapper are in the one image: CDC is always
# enumerated (src/usb/tusb_config.h:55-56), and the RTIC USB hardware task is
# its only poller. AP510_ENABLE_USB_MSC only decides whether the LUN is offered.
target_sources(branchos PRIVATE src/usb_msc.c)
target_link_libraries(branchos PRIVATE ap510_tinyusb)
if(AP510_ENABLE_USB_MSC)
    target_compile_definitions(branchos PRIVATE AP510_ENABLE_USB_MSC=1)
endif()
# GNU ld rewrite: the vector's `am_usb_isr` reaches __wrap_am_usb_isr,
# which calls __real_am_usb_isr (the objcopy-renamed DCD handler) and then
# pends IRQ 95. Verified with the pinned ARM GCC toolchain.
target_link_options(branchos PRIVATE
    "-Wl,--wrap=am_usb_isr"
    "-Wl,--defsym=am_usb_isr=__wrap_am_usb_isr"
    "-Wl,-u,__wrap_am_usb_isr"
)

target_compile_options(branchos PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Werror
    -fstack-usage
    -fno-builtin-printf
)

# ── leafOS (step 5 of docs/ECOSYSTEM.md §8, in the site tree) ──────────────
# The core is vendored at third_party/leafos and pinned by third_party/PINS.json,
# and it add_subdirectory's its six engines out of the sibling pinned kin-engines
# tree (the same one this repository vendors), so the pin is named ONCE.
#
# Default OFF, and that is the point of the option: the shipping image keeps the
# creative runtime until leafOS paints a panel, and this build only answers the
# question that can cancel the port — whether a 307,712 B caller-owned arena fits
# beside audio, BLE and the current runtime. `make size` reports both sides.
if(AP510_ENABLE_LEAFOS)
    set(LEAFOS_KIN_ENGINES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/kin-engines"
        CACHE PATH "kin-engines checkout the vendored leafos pins" FORCE)
    # The vendored copy is the pinned one and is never edited (docs/PINS.md).
    # Overridable so a probe can build an UNRELEASED leafos checkout without
    # touching the pin, which is the only way to measure a fix before the
    # release procedure that moves the pin has run.
    set(LEAFOS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/leafos"
        CACHE PATH "leafOS source tree (default: the pinned vendored copy)")
    set(LEAFOS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(LEAFOS_HOST_TOOLS OFF CACHE BOOL "" FORCE)
    # The arch flags (-mthumb -mcpu -mfloat-abi -mfpu) are NOT global here: the
    # NSX layer applies them per target through the nsx::board_flags INTERFACE
    # target, so a fresh add_subdirectory inherits none of them and every leafOS
    # object comes out ARM v4T / soft-float. The link then says so twice
    # ("uses VFP register arguments, ... does not", "conflicting CPU
    # architectures ARM v8.1-M.mainline vs ARM v4T").
    #
    # The options are copied out of that target rather than linked to it:
    # link_libraries() makes each engine PRIVATE-link an unexported target, and
    # the engines' own install(EXPORT ...) then refuses to generate. Compile
    # flags are all this subtree needs, and reading them from the same object
    # keeps it from drifting from the image it is linked into.
    get_target_property(_nsx_board_copts nsx::board_flags INTERFACE_COMPILE_OPTIONS)
    if(_nsx_board_copts)
        add_compile_options(${_nsx_board_copts})
    endif()
    add_subdirectory("${LEAFOS_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/leafos-build")
    target_link_libraries(branchos PRIVATE leafos_core)
    # bbcde32 added a NATIVE leafOS test helper of the same name. The device
    # door is src/creative_guest.c's copy into WAMR guest memory, so rename the
    # vendored native helper at compile time rather than patch its bytes.
    target_compile_definitions(leafos_core PRIVATE
        lk_wasm_state_read_lane=leafos_native_state_read_lane)
    target_compile_definitions(branchos PRIVATE AP510_ENABLE_LEAFOS=1)
endif()

nsx_finalize_app(branchos)

# Generate real Intel HEX bytes from the one `branchos` image; no legacy
# artifact-name aliases are emitted.
if(NSX_FROMELF OR CMAKE_OBJCOPY)
    if(NSX_TOOLCHAIN_FAMILY STREQUAL "armclang" AND NSX_FROMELF)
        add_custom_command(TARGET branchos POST_BUILD
            COMMAND ${NSX_FROMELF} --ihex --output
                $<TARGET_FILE_DIR:branchos>/branchos.hex $<TARGET_FILE:branchos>
            COMMENT "Generating branchos.hex")
    else()
        add_custom_command(TARGET branchos POST_BUILD
            COMMAND ${CMAKE_OBJCOPY} -Oihex $<TARGET_FILE:branchos>
                $<TARGET_FILE_DIR:branchos>/branchos.hex
            COMMENT "Generating branchos.hex")
    endif()
endif()
