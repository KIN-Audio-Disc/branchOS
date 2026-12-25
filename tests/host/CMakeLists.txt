cmake_minimum_required(VERSION 3.24)
project(branchos_host_tests LANGUAGES C)

# Export compile_commands.json so clangd (VS Code and the pi `lsp` tool)
# can diagnose test sources with the exact host flags (-Wall -Wextra
# -Wpedantic -Werror), not the firmware cross-compile DB.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)

option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ENABLE_COVERAGE "Enable gcov-compatible coverage instrumentation" OFF)

get_filename_component(PROJECT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

# ── owned codec C ABI (ADR 0005: one Rust archive per binary) ───────────────
# The codec engines are kin-lib's owned lib-* crates, reached through the one
# C-ABI staticlib facade `libkincapi.a` built from the sibling kin-lib checkout.
# The pin is the CI checkout in .github/workflows/ci.yml
# (kin-lib 70306ed605794a612a6bb119c669acf997da970a). Fail closed: a missing
# kin-lib checkout or cargo stops configure rather than falling back to a
# vendored codec.
set(KINLIB_DIR "${PROJECT_ROOT}/../kin-lib" CACHE PATH
    "kin-lib checkout providing the owned lib-* C ABI (lib-capi facade)")
if(NOT EXISTS "${KINLIB_DIR}/Cargo.toml")
    message(FATAL_ERROR
        "kin-lib checkout not found at '${KINLIB_DIR}'. The host codec tests link the owned "
        "lib-id3/lib-jpeg/lib-mp3 C ABI (ADR 0005): clone kin-lib at "
        "70306ed605794a612a6bb119c669acf997da970a beside this repo (../kin-lib) or pass "
        "-DKINLIB_DIR=<path>.")
endif()
foreach(_kinlib_header lib-id3/include/lib_id3.h lib-jpeg/include/lib_jpeg.h lib-mp3/include/lib_mp3.h)
    if(NOT EXISTS "${KINLIB_DIR}/crates/${_kinlib_header}")
        message(FATAL_ERROR "kin-lib checkout at '${KINLIB_DIR}' lacks crates/${_kinlib_header}")
    endif()
endforeach()
find_program(KINLIB_CARGO NAMES cargo REQUIRED)
set(KINLIB_KINCAPI_ARCHIVE "${KINLIB_DIR}/build/cargo/release/libkincapi.a"
    CACHE FILEPATH "libkincapi.a archive built by kin-lib's lib-capi crate")
# Always invoke cargo: the archive is a build product, so a stale or differently
# featured archive cannot silently satisfy the link. The default feature set is
# the one host-consumable facade (a std-backed staticlib links standalone into a
# C host executable; the device profile has no std and is compiled into the RTIC
# archive instead — no second archive exists on either side).
add_custom_target(kinlib_capi_facade
    COMMAND "${KINLIB_CARGO}" build --locked --release -p lib-capi
    WORKING_DIRECTORY "${KINLIB_DIR}"
    BYPRODUCTS "${KINLIB_KINCAPI_ARCHIVE}"
    COMMENT "kin-lib: build the one libkincapi.a C ABI facade"
    VERBATIM)
add_library(kincapi STATIC IMPORTED GLOBAL)
set_target_properties(kincapi PROPERTIES IMPORTED_LOCATION "${KINLIB_KINCAPI_ARCHIVE}")
add_dependencies(kincapi kinlib_capi_facade)
add_library(kinlib_codec_headers INTERFACE)
target_include_directories(kinlib_codec_headers INTERFACE
    "${KINLIB_DIR}/crates/lib-id3/include"
    "${KINLIB_DIR}/crates/lib-jpeg/include"
    "${KINLIB_DIR}/crates/lib-mp3/include"
)
# The facade archive is std-backed on the host (it links standalone into a C
# executable); these are the system libraries a Rust std staticlib expects.
find_package(Threads REQUIRED)
add_library(kinlib_codec_libs INTERFACE)
target_link_libraries(kinlib_codec_libs INTERFACE
    kincapi
    Threads::Threads
    ${CMAKE_DL_LIBS}
    m
)

# The pinned generated writer. Every host target that links src/kdp_encoder.c
# links this once, so the encoder cannot fall back to a private byte writer.
add_library(kdp_generated_wire OBJECT
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/src/ops_wire.c"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/ops/generated/ops_emit.c"
)
target_include_directories(kdp_generated_wire PUBLIC
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/include"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/ops/generated"
)

# Vendored host-neutral engines. The target host is the adapter boundary:
# no radio/HAL code enters either engine, and no state enters the adapters.
add_library(minible_engine STATIC
    "${PROJECT_ROOT}/third_party/kin-engines/minible/src/minible_abi.c"
    "${PROJECT_ROOT}/third_party/kin-engines/minible/src/minible_lifecycle.c"
    "${PROJECT_ROOT}/third_party/kin-engines/minible/src/minible_hci.c"
    "${PROJECT_ROOT}/third_party/kin-engines/minible/src/minible_att.c"
    "${PROJECT_ROOT}/third_party/kin-engines/minible/src/minible_bond.c"
    "${PROJECT_ROOT}/third_party/kin-engines/minible/src/minible_recovery.c"
)
target_include_directories(minible_engine PUBLIC
    "${PROJECT_ROOT}/third_party/kin-engines/minible/include"
    "${PROJECT_ROOT}/third_party/kin-engines/minible"
)
add_subdirectory("${PROJECT_ROOT}/ports/miniuwb" "${CMAKE_CURRENT_BINARY_DIR}/ports-miniuwb")

add_executable(test_cmsis_nn_result
    "${PROJECT_ROOT}/src/cmsis_nn_result.c"
    "${PROJECT_ROOT}/tests/test_cmsis_nn_result.c"
)
target_include_directories(test_cmsis_nn_result PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_cmsis_dsp_smoke
    "${PROJECT_ROOT}/src/cmsis_dsp_smoke.c"
    "${PROJECT_ROOT}/tests/test_cmsis_dsp_smoke.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/FilteringFunctions/arm_fir_f32.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/FilteringFunctions/arm_fir_init_f32.c"
)
target_include_directories(test_cmsis_dsp_smoke PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Include"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/../PrivateInclude"
    # arm_math_types.h includes cmsis_compiler.h on non-Apple compilers
    # (Linux CI gcc); macOS clang takes the __APPLE_CC__ branch and never
    # needs it. Without this include the Linux host build fails.
    "${PROJECT_ROOT}/vendor/ambiq-sdk-5.2.0/CMSIS/ARM/Include"
)
target_compile_definitions(test_cmsis_dsp_smoke PRIVATE ARM_MATH_LOOPUNROLL)
set_source_files_properties(
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/FilteringFunctions/arm_fir_f32.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/FilteringFunctions/arm_fir_init_f32.c"
    PROPERTIES COMPILE_OPTIONS "-Wno-newline-eof"
)
# Gain parity harness (docs/DSP_ENGINE.md §Sequence 1): the SAME deterministic
# interleaved stereo input goes through the image's CMSIS arm_scale_f32, the
# noctilio primitive on the scalar backend, a local scalar reference, and
# the phase-2 facade (the second call path audio_player.c now uses).
# Vendored sources are compiled verbatim; the scalar backend's #included
# dsp_kernels.c needs noctilio/src on the path.
add_executable(test_dsp_parity
    "${PROJECT_ROOT}/tests/test_dsp_parity.c"
    "${PROJECT_ROOT}/src/dsp_engine.c"
    "${PROJECT_ROOT}/third_party/kin-engines/noctilio/src/dsp/gain.c"
    "${PROJECT_ROOT}/third_party/kin-engines/noctilio/src/platform/scalar/dsp_backend.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_scale_f32.c"
)
target_include_directories(test_dsp_parity PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/third_party/kin-engines/noctilio/include"
    "${PROJECT_ROOT}/third_party/kin-engines/noctilio/src"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Include"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/PrivateInclude"
    # arm_math_types.h includes cmsis_compiler.h on non-Apple compilers.
    "${PROJECT_ROOT}/vendor/ambiq-sdk-5.2.0/CMSIS/ARM/Include"
)
target_compile_definitions(test_dsp_parity PRIVATE
    ARM_MATH_LOOPUNROLL
    NOCTILIO_SIMD_scalar=1
    BRANCHOS_DSP_BACKEND_CMSIS=1
)
set_source_files_properties(
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_scale_f32.c"
    PROPERTIES COMPILE_OPTIONS "-Wno-newline-eof"
)
# Noctilio's determinism rule (noctilio/CMakeLists.txt:120): no FMA in any
# of the three paths, so bit equality is the parity contract.
target_compile_options(test_dsp_parity PRIVATE -ffp-contract=off)
target_link_libraries(test_dsp_parity PRIVATE m)
# CMSIS meter seam: the same facade TU and meter TU are built twice — once
# with the pinned CMSIS-DSP dot/scale sources (MVE on Cortex-M55), once with
# the explicit scalar fallback (DSP_ENGINE_METER_FORCE_SCALAR). Both run the
# same test against an independent scalar reference in tests/test_dsp_meter.c.
add_executable(test_dsp_meter_cmsis
    "${PROJECT_ROOT}/src/dsp_engine.c"
    "${PROJECT_ROOT}/src/dsp_meter.c"
    "${PROJECT_ROOT}/tests/test_dsp_meter.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_scale_f32.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_dot_prod_f32.c"
)
target_include_directories(test_dsp_meter_cmsis PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Include"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/PrivateInclude"
    "${PROJECT_ROOT}/vendor/ambiq-sdk-5.2.0/CMSIS/ARM/Include"
)
target_compile_definitions(test_dsp_meter_cmsis PRIVATE BRANCHOS_DSP_BACKEND_CMSIS=1)
# Vendored CMSIS bytes stay untouched: its private header lacks a final newline.
set_source_files_properties(
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_scale_f32.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_dot_prod_f32.c"
    PROPERTIES COMPILE_OPTIONS "-Wno-newline-eof"
)
target_link_libraries(test_dsp_meter_cmsis PRIVATE m)
add_executable(test_dsp_meter_scalar
    "${PROJECT_ROOT}/src/dsp_engine.c"
    "${PROJECT_ROOT}/src/dsp_meter.c"
    "${PROJECT_ROOT}/tests/test_dsp_meter.c"
)
target_include_directories(test_dsp_meter_scalar PRIVATE "${PROJECT_ROOT}/src")
# With no image backend selected, the facade's scalar fallback supplies gain
# too; the image's cmsis/noctilio choice is made by BRANCHOS_DSP_BACKEND.
target_compile_definitions(test_dsp_meter_scalar PRIVATE DSP_ENGINE_METER_FORCE_SCALAR=1)
target_link_libraries(test_dsp_meter_scalar PRIVATE m)
# Gain -> meter sequence with literal golden values, using the same facade
# TUs and pinned CMSIS sources as the image source list.
add_executable(test_dsp_meter_gain
    "${PROJECT_ROOT}/src/dsp_engine.c"
    "${PROJECT_ROOT}/src/dsp_meter.c"
    "${PROJECT_ROOT}/tests/test_dsp_meter_gain.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_scale_f32.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_dot_prod_f32.c"
)
target_include_directories(test_dsp_meter_gain PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Include"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/PrivateInclude"
    "${PROJECT_ROOT}/vendor/ambiq-sdk-5.2.0/CMSIS/ARM/Include"
)
target_compile_definitions(test_dsp_meter_gain PRIVATE BRANCHOS_DSP_BACKEND_CMSIS=1)
set_source_files_properties(
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_scale_f32.c"
    "${PROJECT_ROOT}/modules/ns-cmsis-dsp/Source/BasicMathFunctions/arm_dot_prod_f32.c"
    PROPERTIES COMPILE_OPTIONS "-Wno-newline-eof"
)
target_link_libraries(test_dsp_meter_gain PRIVATE m)
# RTT transport + debug console (docs/DEBUG_TOOLING.md): NO_BLOCK_SKIP /
# NO_BLOCK_TRIM up-ring semantics, wrap-around WrOff/RdOff,
# SEGGER_RTT_Read down-channel consumption, and rtt_console_poll command
# framing. segger_rtt.c is HAL-free (segger_rtt.h + string.h/stdio.h only),
# so it compiles for the host unchanged.
add_executable(test_rtt_ring
    "${PROJECT_ROOT}/src/segger_rtt.c"
    "${PROJECT_ROOT}/tests/test_rtt_ring.c"
)
target_include_directories(test_rtt_ring PRIVATE "${PROJECT_ROOT}/src")
# RTT up-ring unblock (the full-ring silent-drop failure): NO_BLOCK_TRIM
# overwrite-oldest write semantics, the control-block layout the J-Link and
# tools/devtools.py read, and the drain + RdOff=WrOff sync that revives a
# wedged SKIP-mode ring (the rtt_log fix mechanism).
add_executable(test_rtt_unblock
    "${PROJECT_ROOT}/src/segger_rtt.c"
    "${PROJECT_ROOT}/tests/test_rtt_unblock.c"
)
target_include_directories(test_rtt_unblock PRIVATE "${PROJECT_ROOT}/src")
# Panic-dump pure logic (docs/PANIC_DUMP_SPEC.md §7): ring-walk under the
# NO_BLOCK_TRIM discipline, record format + CRC commit, seq stamping, reason
# mapping, replay banner. PANIC_DUMP_HOST_TEST excludes the eMMC/RTT target
# glue from panic_dump.c so it compiles host-clean with -Werror.
add_executable(test_panic_dump
    "${PROJECT_ROOT}/src/panic_dump.c"
    "${PROJECT_ROOT}/tests/test_panic_dump.c"
)
target_include_directories(test_panic_dump PRIVATE "${PROJECT_ROOT}/src")
target_compile_definitions(test_panic_dump PRIVATE PANIC_DUMP_HOST_TEST=1)
add_executable(test_panic_replay
    "${PROJECT_ROOT}/src/panic_dump.c"
    "${PROJECT_ROOT}/tests/test_panic_replay.c"
)
target_include_directories(test_panic_replay PRIVATE "${PROJECT_ROOT}/src")
target_compile_definitions(test_panic_replay PRIVATE PANIC_DUMP_HOST_TEST=1)
add_executable(test_bond_store_format
    "${PROJECT_ROOT}/src/bond_store_format.c"
    "${PROJECT_ROOT}/tests/test_bond_store_format.c"
)
target_include_directories(test_bond_store_format PRIVATE "${PROJECT_ROOT}/src")
# Host-neutral bond-store core (docs/BLE_MIGRATION.md §3 P2 item 4): the
# record capture/get_ltk/CCC-update logic plus the byte-compat golden that
# pins the frozen MRAM on-disk record layout. Links the same slot framing as
# the firmware (bond_store_format.c).
add_executable(test_bond_store_host
    "${PROJECT_ROOT}/src/bond_store_core.c"
    "${PROJECT_ROOT}/src/bond_store_format.c"
    "${PROJECT_ROOT}/tests/test_bond_store_host.c"
)
target_include_directories(test_bond_store_host PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_native_mailbox
    "${PROJECT_ROOT}/src/native_mailbox.c"
    "${PROJECT_ROOT}/tests/test_native_mailbox.c"
)
target_include_directories(test_native_mailbox PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_library_manager
    "${PROJECT_ROOT}/src/library_manager.c"
    "${PROJECT_ROOT}/tests/test_library_manager.c"
)
target_include_directories(test_library_manager PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_kdp_encoder
    "${PROJECT_ROOT}/src/kdp_encoder.c"
    "${PROJECT_ROOT}/tests/test_kdp_encoder.c"
)
target_include_directories(test_kdp_encoder PRIVATE "${PROJECT_ROOT}/src")
# Both conformance fixtures are copies of the kin-engines vectors (proven against
# the pin by tools/check_generated.py), so the test needs their paths at compile
# time (CTest runs from the build dir).
target_compile_definitions(test_kdp_encoder PRIVATE
    KDP_VECTOR_PATH="${PROJECT_ROOT}/tests/vectors/kdp_v8_core.hex"
    KDP_SCENE_VECTOR_PATH="${PROJECT_ROOT}/tests/vectors/kdp_v8_scene.hex")
add_executable(test_kdp_transport
    "${PROJECT_ROOT}/src/kdp_transport.c"
    "${PROJECT_ROOT}/tests/test_kdp_transport.c"
)
target_include_directories(test_kdp_transport PRIVATE "${PROJECT_ROOT}/src")

# pica's reader contract is consumed, never vendored or edited. When the
# submodule is on disk its header is put on the include path so
# src/catalog_mount.h can cross-check every mirrored wire constant at compile
# time; without it the mount builds against its own mirrored constants and
# nothing else changes.
set(AP510_PICA_INCLUDE_DIR "" CACHE PATH
    "Directory holding pica/pica.h (kin-engines/pica/include)")
if(NOT AP510_PICA_INCLUDE_DIR)
    foreach(_pica_candidate
            "${PROJECT_ROOT}/modules/pica/include"
            "${PROJECT_ROOT}/../kin-engines/pica/include")
        if(EXISTS "${_pica_candidate}/pica/pica.h")
            set(AP510_PICA_INCLUDE_DIR "${_pica_candidate}")
            break()
        endif()
    endforeach()
endif()
if(AP510_PICA_INCLUDE_DIR)
    message(STATUS
        "catalog_mount: cross-checking pica wire constants from ${AP510_PICA_INCLUDE_DIR}")
else()
    message(STATUS
        "catalog_mount: pica header not found; using the mirrored wire constants")
endif()

add_executable(test_aic3204_regs
    "${PROJECT_ROOT}/src/aic3204_i2c.c"
    "${PROJECT_ROOT}/tests/host/test_aic3204_regs.c"
)
target_include_directories(test_aic3204_regs PRIVATE "${PROJECT_ROOT}/src")

# The ring test also proves the audio_service binder and its readiness rule, so
# it links the mailbox and the service alongside the I2S driver.
add_executable(test_i2s_ring
    "${PROJECT_ROOT}/src/i2s_out.c"
    # The same owned binding TU as the image, compiled without
    # AP510_AUDIO_BOARD_NATIVE so its HAL half is absent; the boot install
    # helper is exercised here with the recording fakes below.
    "${PROJECT_ROOT}/src/audio_board_bindings.c"
    "${PROJECT_ROOT}/src/aic3204_i2c.c"
    # audio_service's output init applies the EQ authority through the codec
    # vtable, so these four travel with it here as they do in the image.
    "${PROJECT_ROOT}/src/aic3204_dsp.c"
    "${PROJECT_ROOT}/src/aic3204_peq.c"
    "${PROJECT_ROOT}/src/audio_dsp.c"
    "${PROJECT_ROOT}/src/audio_eq.c"
    "${PROJECT_ROOT}/src/audio_service.c"
    "${PROJECT_ROOT}/src/native_mailbox.c"
    "${PROJECT_ROOT}/tests/host/stubs/aic3204_dac_stub.c"
    "${PROJECT_ROOT}/tests/host/test_i2s_ring.c"
)
target_include_directories(test_i2s_ring PRIVATE "${PROJECT_ROOT}/src")
target_link_libraries(test_i2s_ring PRIVATE m)

add_executable(test_catalog_mount
    "${PROJECT_ROOT}/src/catalog_mount.c"
    "${PROJECT_ROOT}/tests/host/test_catalog_mount.c"
)
target_include_directories(test_catalog_mount PRIVATE "${PROJECT_ROOT}/src")
if(AP510_PICA_INCLUDE_DIR)
    target_include_directories(test_catalog_mount PRIVATE
        "${AP510_PICA_INCLUDE_DIR}")
endif()
# Both packs are committed DATA, not toolchain output: the test needs their
# paths at compile time because CTest runs from the build directory. The seed
# pack is a verbatim copy of pica 3.0.0's shipped wire-v3 pack (single 12-byte
# AUDIO frame, ten non-zero audio ids); the none pack is the pre-provisioning
# refusal branch in v3 form (explicit NONE AUDIO frame + core audio_asset 0).
# The two exercise different branches (docs/CATALOG.md §1).
target_compile_definitions(test_catalog_mount PRIVATE
    CATALOG_SEED_PACK_PATH="${PROJECT_ROOT}/tests/host/fixtures/catalog.seed.pack"
    CATALOG_NONE_PACK_PATH="${PROJECT_ROOT}/tests/host/fixtures/catalog.none.pack"
)

add_executable(test_kin_input
    "${PROJECT_ROOT}/src/kin_input.c"
    "${PROJECT_ROOT}/tests/test_kin_input.c"
)
target_include_directories(test_kin_input PRIVATE "${PROJECT_ROOT}/src")
# Adapter-boundary test: the host-owned translation layer and the pinned
# engine, including the second-CONNECT_IND regression. Recovery detectors and
# bond projection are engine-owned and tested here through the translation.
# The transport poll accessors are folded into this SAME executable (no new
# CTest row): src/system_tasks.c is linked as the image source, with counting
# fakes for its dependency calls and the real src/usb_cdc.c drained through a
# fake one-FIFO TinyUSB device. usb_cdc_task is renamed only in this target's
# copy of that source so the count wrapper can wrap the real implementation.
add_executable(test_ble_mini_engine_adapter
    "${PROJECT_ROOT}/tests/host/test_ble_mini_engine_adapter.c"
    "${PROJECT_ROOT}/src/system_tasks.c"
    "${PROJECT_ROOT}/src/psram_pasr.c"
    "${PROJECT_ROOT}/src/usb_cdc.c"
    "${PROJECT_ROOT}/tests/host/stubs/system_task_poll_stubs.c"
)
set_source_files_properties(
    "${PROJECT_ROOT}/src/usb_cdc.c"
    PROPERTIES COMPILE_DEFINITIONS usb_cdc_task=real_usb_cdc_task
)
target_link_libraries(test_ble_mini_engine_adapter PRIVATE minible_engine)
target_include_directories(test_ble_mini_engine_adapter PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/ports/miniBLE"
    "${PROJECT_ROOT}/rust/rtic/include"
    "${PROJECT_ROOT}/tests/host/stubs"
    "${PROJECT_ROOT}/vendor/nsx-ambiq-sdk/modules/nsx-core/includes-api"
    "${PROJECT_ROOT}/third_party/littlefs"
)
# SR1120 fake-SPI framing (docs/SR1120.md): the same driver source a board
# would bind through an injected SPI interface, driven here by a transaction
# fake. No hardware, RF, FIFO-depth, throughput or ranging claims are tested.
add_executable(test_sr1120_fake_spi
    "${PROJECT_ROOT}/src/sr1120.c"
    "${PROJECT_ROOT}/tests/host/fakes/sr1120_spi_fake.c"
    "${PROJECT_ROOT}/tests/host/test_sr1120_fake_spi.c"
)
target_link_libraries(test_sr1120_fake_spi PRIVATE miniuwb_engine)
target_include_directories(test_sr1120_fake_spi PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/tests/host/fakes"
)
# miniUWB host adapter: an SR1120-side event goes through the driver's POD
# translation and the port adapter into the engine, whose event/range is then
# checked. No SPI or hardware is involved.
add_executable(test_miniuwb_adapter
    "${PROJECT_ROOT}/src/sr1120.c"
    "${PROJECT_ROOT}/tests/host/test_miniuwb_adapter.c"
)
target_link_libraries(test_miniuwb_adapter PRIVATE miniuwb_adapter)
target_include_directories(test_miniuwb_adapter PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/ports/miniuwb"
)
# kin-streetpass/1 portable engine (../kin-wireless/streetpass) behind the
# transport-neutral branchOS adapter. No RF/HIL: PaWr entry points return
# PAWR_TRANSPORT_UNSUPPORTED (2); the live Phase 1 transport is transport=3
# (offline_file). Two honest host rows: adapter boundary and offline file path.
set(_STREETPASS_ADAPTER_ROOT "${PROJECT_ROOT}")
include("${PROJECT_ROOT}/cmake/StreetpassAdapter.cmake")
add_executable(test_streetpass_adapter
    "${PROJECT_ROOT}/tests/host/test_streetpass_adapter.c"
)
target_link_libraries(test_streetpass_adapter PRIVATE streetpass_adapter)
target_include_directories(test_streetpass_adapter PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_streetpass_offline_file
    "${PROJECT_ROOT}/tests/host/test_streetpass_offline_file.c"
)
target_link_libraries(test_streetpass_offline_file PRIVATE streetpass_adapter)
target_include_directories(test_streetpass_offline_file PRIVATE "${PROJECT_ROOT}/src")
# StreetPass PAwR transport core (src/streetpass_pawr.c): fake miniBLE ops
# assert the HCI-facing call sequence; full Avatar reassembly on transport=1.
add_executable(test_streetpass_pawr
    "${PROJECT_ROOT}/tests/host/test_streetpass_pawr.c"
)
target_link_libraries(test_streetpass_pawr PRIVATE streetpass_adapter)
target_include_directories(test_streetpass_pawr PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/ports/miniBLE"
)
# Consumer-owned arachnid RTT syntax: the same sink source the image uses,
# driven by an injected write callback and the pinned library's ring.
add_executable(test_arachnid_sink
    "${PROJECT_ROOT}/src/arachnid_sink.c"
    "${PROJECT_ROOT}/third_party/kin-engines/arachnid/src/log.c"
    "${PROJECT_ROOT}/tests/host/fakes/arachnid_rtt_fake.c"
    "${PROJECT_ROOT}/tests/host/test_arachnid_sink.c"
)
target_include_directories(test_arachnid_sink PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/tests/host/fakes"
    "${PROJECT_ROOT}/third_party/kin-engines/arachnid/include"
)
# Arachnid Speak device state language: header, state/verb lines and the
# RTT query responder, proven host-side through an injected writer.
add_executable(test_arachnid_speak
    "${PROJECT_ROOT}/src/arachnid_speak.c"
    "${PROJECT_ROOT}/tests/host/test_arachnid_speak.c"
)
target_include_directories(test_arachnid_speak PRIVATE "${PROJECT_ROOT}/src")

# Vendored arachnid regression protocol: compile and RUN the upstream
# log-ring proof from the pinned tree itself (wrap-preempt and u32-wrap), so
# a re-vendor that drops or weakens it fails this host gate, not only the pin
# byte check. A missing protocol file or marker fails configure loudly.
set(ARACHNID_REGRESSION_ROOT
    "${PROJECT_ROOT}/third_party/kin-engines/arachnid")
foreach(_arachnid_required
        "${ARACHNID_REGRESSION_ROOT}/CMakeLists.txt"
        "${ARACHNID_REGRESSION_ROOT}/src/log.c"
        "${ARACHNID_REGRESSION_ROOT}/tests/test_log.c")
    if(NOT EXISTS "${_arachnid_required}")
        message(FATAL_ERROR
            "vendored arachnid regression protocol missing: ${_arachnid_required}")
    endif()
endforeach()
file(READ "${ARACHNID_REGRESSION_ROOT}/tests/test_log.c" _arachnid_protocol)
foreach(_arachnid_marker "wrap-preempt:" "u32-wrap:")
    string(FIND "${_arachnid_protocol}" "${_arachnid_marker}" _arachnid_marker_at)
    if(_arachnid_marker_at EQUAL -1)
        message(FATAL_ERROR
            "vendored arachnid regression protocol lacks ${_arachnid_marker}")
    endif()
endforeach()
file(STRINGS "${ARACHNID_REGRESSION_ROOT}/CMakeLists.txt" _arachnid_project_line
     REGEX "^project\\(arachnid VERSION [0-9]+\\.[0-9]+\\.[0-9]+")
if(NOT _arachnid_project_line)
    message(FATAL_ERROR
        "cannot read the pinned arachnid project version from ${ARACHNID_REGRESSION_ROOT}/CMakeLists.txt")
endif()
string(REGEX REPLACE
    "^project\\(arachnid VERSION ([0-9]+\\.[0-9]+\\.[0-9]+).*" "\\1"
    _arachnid_project_version "${_arachnid_project_line}")
add_executable(test_vendored_arachnid_log
    "${ARACHNID_REGRESSION_ROOT}/src/log.c"
    "${ARACHNID_REGRESSION_ROOT}/tests/test_log.c"
)
target_include_directories(test_vendored_arachnid_log PRIVATE
    "${ARACHNID_REGRESSION_ROOT}/include"
)
target_compile_definitions(test_vendored_arachnid_log PRIVATE
    ARACHNID_ENABLED=1
    ARACHNID_TEST_PROJECT_VERSION="${_arachnid_project_version}"
)
# ID3 conformance through the owned lib-id3 C ABI (include/lib_id3.h):
# lib_id3_parse + lib_id3_tags_t over a reader callback, linked from the one
# kin-lib facade archive. src/id3.c is gone (ADR 0005).
add_executable(test_id3
    "${PROJECT_ROOT}/tests/test_id3.c"
)
target_include_directories(test_id3 PRIVATE "${PROJECT_ROOT}/src")
target_link_libraries(test_id3 PRIVATE kinlib_codec_libs kinlib_codec_headers)

# test_kin_catalog_format was retired with the KINCAT dialect it tested
# (src/kin_catalog_format.c + tools/catalog_format.py). The catalogue wire this
# repository reads is pica v3, covered by test_catalog_mount against two real
# images; nothing regenerates a KINCAT header any more.
add_executable(test_miniBLE
    "${PROJECT_ROOT}/ports/miniBLE/hci_mini.c"
    "${PROJECT_ROOT}/ports/miniBLE/gatt_mini.c"
    "${PROJECT_ROOT}/ports/miniBLE/le_audio_services.c"
    "${PROJECT_ROOT}/ports/miniBLE/smp_mini.c"
    "${PROJECT_ROOT}/ports/miniBLE/conn_mini.c"
    "${PROJECT_ROOT}/ports/miniBLE/mini_cig.c"
    "${PROJECT_ROOT}/ports/miniBLE/mini_iso.c"
    "${PROJECT_ROOT}/ports/miniBLE/lc3.c"
    "${PROJECT_ROOT}/ports/miniBLE/l2cap_classic.c"
    "${PROJECT_ROOT}/ports/miniBLE/sdp_client.c"
    "${PROJECT_ROOT}/ports/miniBLE/avdtp.c"
    "${PROJECT_ROOT}/ports/miniBLE/avrcp_target.c"
    "${PROJECT_ROOT}/ports/miniBLE/sbc.c"
    "${PROJECT_ROOT}/ports/miniBLE/a2dp_sink.c"
    "${PROJECT_ROOT}/ports/miniBLE/miniBLE.c"
    # miniBLE.c now reaches into the app KDP layer: the MTU-change path calls
    # kdp_stream_set_mtu() and the P1 drain-under-test is ble_mini_kdp.c, so
    # the whole stream producer/consumer chain links in (the lock is stubbed
    # below — the suite is single-threaded and links neither a legacy scheduler
    # nor pthreads). kdp_uplink.c + kin_input.c supply the …1004 uplink write
    # path (miniBLE.c's uplink_write handler mirrors the Cordio write_uplink:
    # kdp_uplink_message_length + kdp_uplink_apply into the input pipeline),
    # which the uplink dispatch tests drive over the mock radio.
    "${PROJECT_ROOT}/src/kdp_stream.c"
    "${PROJECT_ROOT}/src/kdp_encoder.c"
    "${PROJECT_ROOT}/src/kdp_transport.c"
    "${PROJECT_ROOT}/src/kdp_uplink.c"
    "${PROJECT_ROOT}/src/kin_input.c"
    "${PROJECT_ROOT}/src/ble_mini_kdp.c"
    "${PROJECT_ROOT}/tests/host/stubs/kdp_lock_stub.c"
    "${PROJECT_ROOT}/tests/host/stubs/radio_mini_mock.c"
    "${PROJECT_ROOT}/tests/test_miniBLE.c"
)
target_include_directories(test_miniBLE PRIVATE
    "${PROJECT_ROOT}/ports/miniBLE"
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/tests/host/stubs"
)
target_compile_definitions(test_miniBLE PRIVATE MINI_BLE_HOST_TEST=1)

set(AOT_MODULE_DIR "${PROJECT_ROOT}/modules/audio_cmd_aot")
set(CMSIS_NN_DIR "${PROJECT_ROOT}/vendor/ns-cmsis-nn")
add_executable(test_audio_cmd_aot
    "${PROJECT_ROOT}/tests/test_audio_cmd_aot.c"
    "${PROJECT_ROOT}/src/audio_cmd_aot_smoke.c"
    "${AOT_MODULE_DIR}/src/aot_constants.c"
    "${AOT_MODULE_DIR}/src/aot_context.c"
    "${AOT_MODULE_DIR}/src/aot_fully_connected_0.c"
    "${AOT_MODULE_DIR}/src/aot_fully_connected_1.c"
    "${AOT_MODULE_DIR}/src/aot_model.c"
    "${AOT_MODULE_DIR}/src/aot_softmax_2.c"
    "${AOT_MODULE_DIR}/src/aot_tensors.c"
    "${AOT_MODULE_DIR}/src/aot_test_case.c"
    "${CMSIS_NN_DIR}/Source/FullyConnectedFunctions/arm_fully_connected_s8.c"
    "${CMSIS_NN_DIR}/Source/NNSupportFunctions/arm_nn_vec_mat_mult_t_s8.c"
    "${CMSIS_NN_DIR}/Source/NNSupportFunctions/arm_nntables.c"
    "${CMSIS_NN_DIR}/Source/SoftmaxFunctions/arm_softmax_s8.c"
    "${CMSIS_NN_DIR}/Source/SoftmaxFunctions/arm_nn_softmax_common_s8.c"
)
target_include_directories(test_audio_cmd_aot PRIVATE
    "${PROJECT_ROOT}/src"
    "${AOT_MODULE_DIR}/includes-api"
    "${CMSIS_NN_DIR}/Include"
)
# Generated module sources do not include stdio.h themselves; the
# preincluded override header (same one the firmware uses via the
# AUDIO_CMD_AOT_ATTRIBUTES_HEADER hook) provides AOT_PRINTF -> printf.
target_compile_options(test_audio_cmd_aot PRIVATE
    -include "${PROJECT_ROOT}/config/aot_platform_override.h"
)

# Gyrfalcon layers 0-2 (docs/GYRFALCON.md): core (16.16 fixed point, pixel
# types, arena, colour conversion), software rasteriser (frozen KDP pixel
# semantics), and the KDP-mirroring primitive/state op surface. Pure C,
# host-testable; the raster goldens are hand-computed from the fixture
# semantics of the committed golden PPMs.
add_executable(test_gyrfalcon_core
    "${PROJECT_ROOT}/src/gyrfalcon_core.c"
    "${PROJECT_ROOT}/tests/test_gyrfalcon_core.c"
)
target_include_directories(test_gyrfalcon_core PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_gyrfalcon_raster
    "${PROJECT_ROOT}/src/gyrfalcon_core.c"
    "${PROJECT_ROOT}/src/gyrfalcon_raster.c"
    "${PROJECT_ROOT}/tests/test_gyrfalcon_raster.c"
)
target_include_directories(test_gyrfalcon_raster PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_gyrfalcon_prim
    "${PROJECT_ROOT}/src/gyrfalcon_core.c"
    "${PROJECT_ROOT}/src/gyrfalcon_raster.c"
    "${PROJECT_ROOT}/src/gyrfalcon_prim.c"
    "${PROJECT_ROOT}/tests/test_gyrfalcon_prim.c"
)
target_include_directories(test_gyrfalcon_prim PRIVATE "${PROJECT_ROOT}/src")

# Gyrfalcon layer 3 (compositor): the 240x240 inscribed-circle round mask and
# frame assembly, plus golden-PPM replay of fixture frames through gfx_prim +
# the compositor (docs/GYRFALCON.md section 3 / section 8 P2). The fixture
# goldens live under tests/fixtures/kdp_v4/golden/ and are committed DATA; GFX_FIXTURES_DIR is absolute so ctest works from
# any working directory.
add_executable(test_gyrfalcon_compositor
    "${PROJECT_ROOT}/src/gyrfalcon_core.c"
    "${PROJECT_ROOT}/src/gyrfalcon_raster.c"
    "${PROJECT_ROOT}/src/gyrfalcon_prim.c"
    "${PROJECT_ROOT}/src/gyrfalcon_compositor.c"
    "${PROJECT_ROOT}/tests/test_gyrfalcon_compositor.c"
)
target_include_directories(test_gyrfalcon_compositor PRIVATE "${PROJECT_ROOT}/src")
target_compile_definitions(test_gyrfalcon_compositor PRIVATE
    GFX_FIXTURES_DIR="${PROJECT_ROOT}/tests/fixtures/kdp_v4/golden"
)

# BLE / LE Audio conformance: HCI ISO golden frames + LE Audio GATT service
# layout, both fixture-driven (tests/fixtures/). Pure host test — no radio.
add_executable(test_ble_gatt
    "${PROJECT_ROOT}/tests/test_ble_gatt.c"
)
target_include_directories(test_ble_gatt PRIVATE
    "${PROJECT_ROOT}/tests"
)

# Audio pipeline host tests: tape-start effect, EQ preset system, and the
# audio_service wiring + PEQ/DJM coefficient builders. All pure C, no HAL.
add_executable(test_tape_start
    "${PROJECT_ROOT}/src/tape_start.c"
    "${PROJECT_ROOT}/tests/test_tape_start.c"
)
target_include_directories(test_tape_start PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_audio_dsp
    "${PROJECT_ROOT}/src/audio_dsp.c"
    "${PROJECT_ROOT}/src/aic3204_dsp.c"
    "${PROJECT_ROOT}/src/aic3204_peq.c"
    "${PROJECT_ROOT}/tests/host/stubs/aic3204_dac_stub.c"
    "${PROJECT_ROOT}/tests/test_audio_dsp.c"
)
target_include_directories(test_audio_dsp PRIVATE "${PROJECT_ROOT}/src")
# aic3204_peq.c / aic3204_djm_eq.c use libm (pow/sin/cos/log10/lround).
target_link_libraries(test_audio_dsp PRIVATE m)

# Preset -> AIC3204 register frames, replayed through a recording fake I2C.
# audio_service is linked too: one test must show the live path calls the
# bridge while the AUDA1777 binding stays registered.
add_executable(test_audio_eq_wiring
    "${PROJECT_ROOT}/src/audio_eq.c"
    "${PROJECT_ROOT}/src/audio_dsp.c"
    "${PROJECT_ROOT}/src/aic3204_dsp.c"
    "${PROJECT_ROOT}/src/aic3204_peq.c"
    "${PROJECT_ROOT}/src/audio_service.c"
    "${PROJECT_ROOT}/src/aic3204_i2c.c"
    "${PROJECT_ROOT}/src/i2s_out.c"
    "${PROJECT_ROOT}/src/native_mailbox.c"
    "${PROJECT_ROOT}/tests/host/stubs/aic3204_dac_stub.c"
    "${PROJECT_ROOT}/tests/host/test_audio_eq_wiring.c"
)
target_include_directories(test_audio_eq_wiring PRIVATE "${PROJECT_ROOT}/src")
target_link_libraries(test_audio_eq_wiring PRIVATE m)
add_executable(test_audio_pipeline
    "${PROJECT_ROOT}/src/audio_service.c"
    # audio_service.c is this line's (the AUDIO port's): its built-in output
    # backend calls the I2S ring and the codec's I2C vtable, so both come along.
    "${PROJECT_ROOT}/src/i2s_out.c"
    "${PROJECT_ROOT}/src/aic3204_i2c.c"
    "${PROJECT_ROOT}/src/aic3204_dsp.c"
    "${PROJECT_ROOT}/src/aic3204_peq.c"
    "${PROJECT_ROOT}/src/audio_dsp.c"
    "${PROJECT_ROOT}/src/audio_eq.c"
    "${PROJECT_ROOT}/src/aic3204_djm_eq.c"
    "${PROJECT_ROOT}/src/native_mailbox.c"
    "${PROJECT_ROOT}/tests/host/stubs/aic3204_dac_stub.c"
    "${PROJECT_ROOT}/tests/test_audio_pipeline.c"
)
target_include_directories(test_audio_pipeline PRIVATE "${PROJECT_ROOT}/src")
target_link_libraries(test_audio_pipeline PRIVATE m)

# Audio player decode→write path: MP3 decode (the owned lib-mp3 C ABI in
# src/audio_player.c, resolved from libkincapi.a), stereo/mono output, volume
# ramp, seek reopen+discard, and codec backend write contract. Pure C on the
# host with stub arm_math/ff headers; no scheduler header is needed.
# Integration 4: AP510_AUDIO_PLAYER_HOST_DUAL compiles BOTH the image's
# littlefs/asset-store source and the original FatFs source into this one
# executable, so the same CTest row proves the real image path and the legacy
# path without adding a row or changing non-image builds. The fake is the same
# host_littlefs (real littlefs, RAM block device) the asset-store test uses.
add_executable(test_audio_player
    "${PROJECT_ROOT}/src/audio_player.c"
    "${PROJECT_ROOT}/src/asset_store.c"
    # audio_player.c now reaches gain through the facade, so the same
    # facade TU (CMSIS backend, as in the image default) must link here.
    "${PROJECT_ROOT}/src/dsp_engine.c"
    # The device call site feeds this TU; scalar fallback keeps the host
    # path free of CMSIS sources while the image uses the pinned primitives.
    "${PROJECT_ROOT}/src/dsp_meter.c"
    "${PROJECT_ROOT}/tests/test_audio_player.c"
)
target_include_directories(test_audio_player PRIVATE
    "${PROJECT_ROOT}/tests/host/stubs"
    "${PROJECT_ROOT}/src"
)
target_compile_definitions(test_audio_player PRIVATE
    AP510_AUDIO_PLAYER_IMAGE=1
    AP510_AUDIO_PLAYER_HOST_DUAL=1
    BRANCHOS_DSP_BACKEND_CMSIS=1
    DSP_ENGINE_METER_FORCE_SCALAR=1
)
target_link_libraries(test_audio_player PRIVATE host_littlefs kinlib_codec_libs kinlib_codec_headers)

# KDP stream cross-task race: producer + consumer threads hammering the same
# stream/transport under the pthread lock implementation. KDP_LOCK_PTHREAD must
# apply to the whole target so every TU agrees on kdp_lock_t layout.
add_executable(test_kdp_race
    "${PROJECT_ROOT}/src/kdp_encoder.c"
    "${PROJECT_ROOT}/src/kdp_stream.c"
    "${PROJECT_ROOT}/src/kdp_transport.c"
    "${PROJECT_ROOT}/src/kdp_lock.c"
    "${PROJECT_ROOT}/tests/test_kdp_race.c"
)
target_include_directories(test_kdp_race PRIVATE "${PROJECT_ROOT}/src")
target_compile_definitions(test_kdp_race PRIVATE KDP_LOCK_PTHREAD=1)
find_package(Threads REQUIRED)
target_link_libraries(test_kdp_race PRIVATE Threads::Threads)

# KDP checkpoint priority: a live frame must never supersede an in-flight
# CHECKPOINT (regression for the never-syncs live-mirror blocker).
add_executable(test_kdp_checkpoint_priority
    "${PROJECT_ROOT}/src/kdp_encoder.c"
    "${PROJECT_ROOT}/src/kdp_stream.c"
    "${PROJECT_ROOT}/src/kdp_transport.c"
    "${PROJECT_ROOT}/src/kdp_lock.c"
    "${PROJECT_ROOT}/tests/test_kdp_checkpoint_priority.c"
)
target_include_directories(test_kdp_checkpoint_priority PRIVATE "${PROJECT_ROOT}/src")
target_compile_definitions(test_kdp_checkpoint_priority PRIVATE KDP_LOCK_PTHREAD=1)
find_package(Threads REQUIRED)
target_link_libraries(test_kdp_checkpoint_priority PRIVATE Threads::Threads)

# The other half of the checkpoint-priority rule: a frame nobody is draining
# must not block the stream forever (tests/test_kdp_drain_stall.c).
add_executable(test_kdp_drain_stall
    "${PROJECT_ROOT}/src/kdp_encoder.c"
    "${PROJECT_ROOT}/src/kdp_stream.c"
    "${PROJECT_ROOT}/src/kdp_transport.c"
    "${PROJECT_ROOT}/src/kdp_lock.c"
    "${PROJECT_ROOT}/tests/test_kdp_drain_stall.c"
)
target_include_directories(test_kdp_drain_stall PRIVATE "${PROJECT_ROOT}/src")
target_compile_definitions(test_kdp_drain_stall PRIVATE KDP_LOCK_PTHREAD=1)
target_link_libraries(test_kdp_drain_stall PRIVATE Threads::Threads)

# KDP device media: baked glyph store (kin_font), RGB565/RGB565A image decode
# (kdp_images), and the RES_DECLARE/CHUNK/COMMIT resource sender + LOD policy
# (kdp_resource_sender). Pure C, host-testable.
add_executable(test_kin_font
    "${PROJECT_ROOT}/src/kin_font.c"
    "${PROJECT_ROOT}/tests/test_kin_font.c"
)
target_include_directories(test_kin_font PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_blit_decode
    "${PROJECT_ROOT}/src/kdp_images.c"
    "${PROJECT_ROOT}/src/kdp_encoder.c"
    "${PROJECT_ROOT}/tests/test_blit_decode.c"
)
target_include_directories(test_blit_decode PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_kdp_resource_sender
    "${PROJECT_ROOT}/src/kdp_resource_sender.c"
    "${PROJECT_ROOT}/src/kdp_encoder.c"
    "${PROJECT_ROOT}/tests/test_kdp_resource_sender.c"
)
target_include_directories(test_kdp_resource_sender PRIVATE "${PROJECT_ROOT}/src")
# KDP client resource handling: kdp_client.c is freestanding C11 (no
# raylib, no heap) and carries the RES_DECLARE/CHUNK/COMMIT/EVICT resource
# pipeline with the CRC-32 commit barrier and BLIT rendering of committed
# RGB565/RGB565A LODs (docs/KDP.md section 3.2 / 3.3). The host test needs
# the client + decoder TUs; the v1 kin_mirror.c resource path is gone.
add_executable(test_kdp_client_resource
    "${PROJECT_ROOT}/desktop/kdp_client.c"
    "${PROJECT_ROOT}/desktop/kdp_decoder.c"
    "${PROJECT_ROOT}/tests/test_kdp_client_resource.c"
)
target_include_directories(test_kdp_client_resource PRIVATE
    "${PROJECT_ROOT}/desktop"
)

# KDP end-to-end: the device's own encoder/transport/checkpoint scheduler
# driven into the mirror client's reassembly and stale gate, for long enough
# to cross the uint8_t frame_seq wrap. The seam no single-sided test covered —
# and where the live mirror kept stalling at "presented 246".
add_executable(test_kdp_device_to_client
    "${PROJECT_ROOT}/src/kdp_encoder.c"
    "${PROJECT_ROOT}/src/kdp_stream.c"
    "${PROJECT_ROOT}/src/kdp_transport.c"
    "${PROJECT_ROOT}/src/kdp_lock.c"
    # kdp_uplink + kin_input supply the device's INPUT_DESC, so the test can
    # assert both ends agree on encoder resolution rather than hardcoding it.
    "${PROJECT_ROOT}/src/kdp_uplink.c"
    "${PROJECT_ROOT}/src/kin_input.c"
    "${PROJECT_ROOT}/desktop/kdp_client.c"
    "${PROJECT_ROOT}/desktop/kdp_decoder.c"
    "${PROJECT_ROOT}/tests/test_kdp_device_to_client.c"
)
target_include_directories(test_kdp_device_to_client PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/desktop"
)
target_compile_definitions(test_kdp_device_to_client PRIVATE KDP_LOCK_PTHREAD=1)
find_package(Threads REQUIRED)
target_link_libraries(test_kdp_device_to_client PRIVATE Threads::Threads)

# Music-player UI core: the cover-art placeholder loader (kdp_image_store +
# a display_service stub). The track list and the player state machine used to
# be here; they were retired with src/track_list.c + src/kin_catalog.h, because
# both subjects are the pre-port UI layer that reads the KINCAT store
# (src/track_list.h:31 included src/kin_catalog_format.h) and cannot build once
# the dialect is gone. `config/optional-sources.json` names
# src/player_state.c and src/coverflow_ui.c with that reason; they are the next
# thing to port or delete, and they are not testable until then.
# Cover art decodes through the owned lib-jpeg C ABI (ADR 0005). The fixture
# is a real baseline cover from the pinned kin-audio tree.
add_executable(test_cover_art
    "${PROJECT_ROOT}/src/cover_art.c"
    "${PROJECT_ROOT}/src/kdp_images.c"
    "${PROJECT_ROOT}/tests/host/stubs/display_service_stub.c"
    "${PROJECT_ROOT}/tests/test_cover_art.c"
)
target_include_directories(test_cover_art PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/tests/host/stubs"
)
target_compile_definitions(test_cover_art PRIVATE
    COVER_ART_JPEG_FIXTURE="${PROJECT_ROOT}/third_party/kin-audio/pica/fixtures/cover-ingest/valid-sample.jpg"
)
target_link_libraries(test_cover_art PRIVATE kinlib_codec_libs kinlib_codec_headers)

# JPEG encode → decode roundtrip through the owned lib-jpeg C ABI: baseline
# 4:2:0 encode, libjpeg-exact decode, RGB8 + caller-owned scratch paths, and
# the large progressive cover the bounded fallback refuses.
add_executable(test_jpeg_roundtrip
    "${PROJECT_ROOT}/tests/test_jpeg_roundtrip.c"
)
target_include_directories(test_jpeg_roundtrip PRIVATE "${PROJECT_ROOT}/src")
target_compile_definitions(test_jpeg_roundtrip PRIVATE
    JPEG_PROGRESSIVE_COVER="${PROJECT_ROOT}/third_party/kin-audio/pica/fixtures/cover/dummy.jpg"
)
target_link_libraries(test_jpeg_roundtrip PRIVATE kinlib_codec_libs kinlib_codec_headers)

# Heaven M1 foundations (docs/HEAVEN.md + docs/TRACK_TRANSITIONS.md +
# docs/BEAT_SYNC_ENGINE.md): mixtape storage format + store, the trim and
# cross-track transition engines, and the beat-sync analysis core. All pure
# C, host-testable without hardware.
add_executable(test_mixtape_format
    "${PROJECT_ROOT}/src/mixtape_format.c"
    "${PROJECT_ROOT}/tests/test_mixtape_format.c"
)
target_include_directories(test_mixtape_format PRIVATE "${PROJECT_ROOT}/src")

add_executable(test_mixtape_store
    "${PROJECT_ROOT}/src/mixtape_format.c"
    "${PROJECT_ROOT}/src/mixtape_store.c"
    "${PROJECT_ROOT}/tests/test_mixtape_store.c"
)
target_include_directories(test_mixtape_store PRIVATE "${PROJECT_ROOT}/src")

add_executable(test_trim_engine
    "${PROJECT_ROOT}/src/trim_engine.c"
    "${PROJECT_ROOT}/tests/test_trim_engine.c"
)
target_include_directories(test_trim_engine PRIVATE "${PROJECT_ROOT}/src")

add_executable(test_transition_engine
    "${PROJECT_ROOT}/src/transition_engine.c"
    "${PROJECT_ROOT}/tests/test_transition_engine.c"
)
target_include_directories(test_transition_engine PRIVATE "${PROJECT_ROOT}/src")
target_link_libraries(test_transition_engine PRIVATE m)

add_executable(test_beat_sync
    "${PROJECT_ROOT}/src/beat_sync.c"
    "${PROJECT_ROOT}/tests/test_beat_sync.c"
)
target_include_directories(test_beat_sync PRIVATE "${PROJECT_ROOT}/src")
target_link_libraries(test_beat_sync PRIVATE m)

add_executable(test_mixtape_sequencer
    "${PROJECT_ROOT}/src/mixtape_format.c"
    "${PROJECT_ROOT}/src/mixtape_store.c"
    "${PROJECT_ROOT}/src/mixtape_sequencer.c"
    "${PROJECT_ROOT}/src/transition_engine.c"
    "${PROJECT_ROOT}/tests/test_mixtape_sequencer.c"
)
target_include_directories(test_mixtape_sequencer PRIVATE "${PROJECT_ROOT}/src")
target_link_libraries(test_mixtape_sequencer PRIVATE m)

# CDC MIXTAPE-* command layer (HEAVEN.md §8.1): drives cdc_protocol through
# the usb_cdc rx-callback seam against the mixtape store's in-memory fake.
add_executable(test_cdc_mixtape
    "${PROJECT_ROOT}/src/cdc_protocol.c"
    "${PROJECT_ROOT}/src/mixtape_format.c"
    "${PROJECT_ROOT}/src/mixtape_store.c"
    "${PROJECT_ROOT}/src/mixtape_sequencer.c"
    "${PROJECT_ROOT}/src/transition_engine.c"
    "${PROJECT_ROOT}/tests/host/stubs/cdc_mixtape_stubs.c"
    "${PROJECT_ROOT}/tests/test_cdc_mixtape.c"
)
target_include_directories(test_cdc_mixtape PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/tests/host/stubs"
)
target_link_libraries(test_cdc_mixtape PRIVATE m)

# CDC line protocol core (docs/CDC_PROTOCOL.md, audit F-08): the INFO
# reply header bytes and the STORAGE/STATUS reply shapes. The PUT/GET field
# grammar cases that used to live here were retired with the KINCAT catalog
# commands (PUT/DEL/LIST/GET/TRACKS/COUNT/SCAN); the MIXTAPE-* layer is covered
# by test_cdc_mixtape. Same seam + stub set as test_cdc_mixtape.
add_executable(test_cdc_protocol
    "${PROJECT_ROOT}/src/cdc_protocol.c"
    "${PROJECT_ROOT}/src/mixtape_format.c"
    "${PROJECT_ROOT}/src/mixtape_store.c"
    "${PROJECT_ROOT}/src/mixtape_sequencer.c"
    "${PROJECT_ROOT}/src/transition_engine.c"
    "${PROJECT_ROOT}/tests/host/stubs/cdc_mixtape_stubs.c"
    "${PROJECT_ROOT}/tests/test_cdc_protocol.c"
)
target_include_directories(test_cdc_protocol PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/tests/host/stubs"
)
target_link_libraries(test_cdc_protocol PRIVATE m)

# littlefs (third_party/littlefs, upstream v2.9.3) plus the storage layer that
# drives it. LFS_NO_MALLOC is the property under test, not a build preference:
# every buffer littlefs would allocate is a static in src/storage_lfs.c, so
# lfs.c and storage_lfs.c must be compiled with the same configuration. The
# vendored sources are compiled as they shipped — no extra warning flags, since
# a change to make them "clean" would be a change to the vendored copy.
#
# cache_size is derived from the device's page (src/storage_lfs.h,
# kin_lfs_cache_size_for), so the four page-sized statics are sized by the
# largest page the build can serve. 4096 is the ULP NAND page: the default here
# is what the firmware gets. A host-only build that only ever mounts the
# 256-byte-page fake can set AP510_LFS_MAX_PAGE_SIZE=256 and pay 1,312 B of
# statics instead of 16,672 B; a device that states a bigger page than this is
# then refused at mount with KIN_LFS_ERR_GEOMETRY, and the geometry test reports
# the 4 KB case as skipped rather than passing it vacuously.
set(AP510_LFS_MAX_PAGE_SIZE "4096" CACHE STRING
    "Largest device page size (bytes) the static littlefs caches are sized for")
set(AP510_LITTLEFS_DIR "${PROJECT_ROOT}/third_party/littlefs")
add_library(host_littlefs STATIC
    "${AP510_LITTLEFS_DIR}/lfs.c"
    "${AP510_LITTLEFS_DIR}/lfs_util.c"
    "${PROJECT_ROOT}/src/storage_lfs.c"
)
target_include_directories(host_littlefs PUBLIC
    "${AP510_LITTLEFS_DIR}"
    "${PROJECT_ROOT}/src"
)
target_compile_definitions(host_littlefs PUBLIC
    LFS_NO_MALLOC=1
    LFS_NO_DEBUG=1
    LFS_NO_WARN=1
    LFS_NO_ERROR=1
    KIN_LFS_MAX_PAGE_SIZE=${AP510_LFS_MAX_PAGE_SIZE}
)
add_executable(test_storage_lfs
    "${PROJECT_ROOT}/tests/host/test_storage_lfs.c"
)
target_link_libraries(test_storage_lfs PRIVATE host_littlefs)
add_executable(test_storage_powercut
    "${PROJECT_ROOT}/tests/host/test_storage_powercut.c"
)
target_link_libraries(test_storage_powercut PRIVATE host_littlefs)
# The geometry the product media has, not just the host fake's: a 4 KB page on
# a 128 KB block, mounted, written, remounted and read back.
add_executable(test_storage_nand_geometry
    "${PROJECT_ROOT}/tests/host/test_storage_nand_geometry.c"
)
target_link_libraries(test_storage_nand_geometry PRIVATE host_littlefs)

# The asset store (src/asset_store.c): id -> audio/<sha256>.<ext> (ADR 0007
# §2 ext set: mp3/wav/flac/aac/opus/ogg/m4a) through the manifest and the
# littlefs stream primitive. It is compiled here rather than
# into host_littlefs because the firmware binary does not carry it yet on the
# host side; the ARM target does (CMakeLists.txt, branchos).
add_executable(test_asset_store
    "${PROJECT_ROOT}/src/asset_store.c"
    "${PROJECT_ROOT}/src/catalog_mount.c"
    "${PROJECT_ROOT}/tests/host/test_asset_store.c"
)
target_link_libraries(test_asset_store PRIVATE host_littlefs)
# Part B of the asset test starts where a device starts: it mounts the
# audio-carrying seed fixture, reads a record's 12-byte v3 AUDIO frame and takes
# the asset id from the pack, then asks the store to resolve that id. That is
# why the mount is linked here and why the fixture path is baked in — the id
# under test is the catalogue's own, not one the test invented.
target_include_directories(test_asset_store PRIVATE "${PROJECT_ROOT}/src")
if(AP510_PICA_INCLUDE_DIR)
    target_include_directories(test_asset_store PRIVATE
        "${AP510_PICA_INCLUDE_DIR}")
endif()
target_compile_definitions(test_asset_store PRIVATE
    CATALOG_SEED_PACK_PATH="${PROJECT_ROOT}/tests/host/fixtures/catalog.seed.pack"
)

# The port contract (docs/PORTS.md): every entry point the document names, in
# the six port headers, pinned at compile time (_Generic, so a rename or a
# changed argument list fails this build), with one call per port so a removed
# DEFINITION is an undefined symbol here rather than a document that lies later.
# The seam vtables the document calls "the whole hardware boundary" are pinned
# by member type and by sizeof. Behaviour is proved by the per-port tests the
# document names (storage_lfs, catalog_mount, asset_store, i2s_ring,
# aic3204_regs, miniBLE) — this target only keeps the names and seams honest.
#
# ble_mini_host is header-only on purpose: src/ble_mini_host.c is HAL-bound and
# its bond store writes fixed MRAM addresses, so it has no host test yet
# (docs/PORTS.md §8.1). Linking it here would prove the stubs, not the port.
add_executable(test_port_contract
    "${PROJECT_ROOT}/src/catalog_mount.c"
    "${PROJECT_ROOT}/src/asset_store.c"
    "${PROJECT_ROOT}/src/i2s_out.c"
    "${PROJECT_ROOT}/src/native_mailbox.c"
    "${PROJECT_ROOT}/src/aic3204_i2c.c"
    "${PROJECT_ROOT}/tests/host/test_port_contract.c"
)
target_link_libraries(test_port_contract PRIVATE host_littlefs)
target_include_directories(test_port_contract PRIVATE "${PROJECT_ROOT}/src")
if(AP510_PICA_INCLUDE_DIR)
    target_include_directories(test_port_contract PRIVATE
        "${AP510_PICA_INCLUDE_DIR}")
endif()

# The eMMC binding (src/storage_emmc.c) and the boot sequence that hangs off
# it. The medium is a stub installed through kin_emmc_block_api_t, because a
# workstation has no SDIO host; catalog_mount is linked in because the boot
# path mounts a real pack through it.
#
# KIN_EMMC_PARTITION_FIRST_BLOCK=8 is deliberate: it makes the partition offset
# a build-level fact the test can assert on, so "address 0 of the vtable is
# medium block 8" is proved by the medium's first 8 blocks being untouched
# after a format, rather than by reading the code.
#
# usb_medium.c is here because src/storage_emmc.c registers its boot state with
# it (kin_storage_boot -> usb_medium_live_set), which is what the USB
# medium-ownership handshake reads. Without it the host test fails to LINK, not
# to pass: the two symbols are the registration, not a behaviour the test can
# stub out without also removing the check that boot hands the medium on.
add_executable(test_storage_emmc
    "${PROJECT_ROOT}/src/storage_emmc.c"
    "${PROJECT_ROOT}/src/usb_medium.c"
    "${PROJECT_ROOT}/src/catalog_mount.c"
    "${PROJECT_ROOT}/tests/host/test_storage_emmc.c"
)
target_link_libraries(test_storage_emmc PRIVATE host_littlefs)
target_compile_definitions(test_storage_emmc PRIVATE
    KIN_EMMC_PARTITION_FIRST_BLOCK=8
    # The seeded pack is committed DATA (pica's shipped image), and CTest runs
    # from the build directory, so the path is baked in at compile time.
    CATALOG_SEED_PACK_PATH="${PROJECT_ROOT}/tests/host/fixtures/catalog.seed.pack"
)

foreach(_target IN ITEMS
    test_kdp_encoder
    test_miniBLE
    test_kdp_race
    test_kdp_checkpoint_priority
    test_kdp_drain_stall
    test_blit_decode
    test_kdp_resource_sender
    test_kdp_device_to_client
)
    target_link_libraries(${_target} PRIVATE kdp_generated_wire)
endforeach()

# Power instrumentation host stub: every hook site must compile with all
# markers compiled out, with no RTT or timing dependency.
add_executable(test_power_probe_stub
    "${PROJECT_ROOT}/tests/host/test_power_probe_stub.c"
)
target_include_directories(test_power_probe_stub PRIVATE "${PROJECT_ROOT}/src")

# The device host's one audio_player_seek consumer of the leafOS motion_state
# generation/target pair (ids 48/49), driven through the pinned record table.
add_executable(test_device_seek_sink
    "${PROJECT_ROOT}/src/device_seek_sink.c"
    "${PROJECT_ROOT}/tests/test_device_seek_sink.c"
)
target_include_directories(test_device_seek_sink PRIVATE "${PROJECT_ROOT}/src")

# PSRAM PASR two-state edge machine. The host shims under
# tests/host/fakes/power_probe put deterministic timing and an RTT capture
# ahead of the src/ headers, so the FIRMWARE-mode marker path and the guarded
# WFI hook are tested without a DWT, RTT ring or board.
add_executable(test_psram_pasr
    "${PROJECT_ROOT}/src/psram_pasr.c"
    "${PROJECT_ROOT}/tests/test_psram_pasr.c"
)
target_include_directories(test_psram_pasr PRIVATE
    "${PROJECT_ROOT}/tests/host/fakes/power_probe"
    "${PROJECT_ROOT}/src"
)
target_compile_definitions(test_psram_pasr PRIVATE
    AP510_POWER_PROBE_FIRMWARE=1
    AP510_POWER_PROBE_WFI_SITE=1
)
# src/power_probe.h's quoted includes resolve to src/ first from psram_pasr.c,
# so force-include the shims in BOTH translation units of this target.
target_compile_options(test_psram_pasr PRIVATE
    -include power_probe_host_shim.h
)

# There is no hand-maintained HOST_TEST_TARGETS list any more: the set of
# test executables is discovered from the target graph at the end of this file
# and checked against the ctest registrations. A target added here is flagged
# and registered, or configure fails.
function(kin_host_target_flags target)
    target_compile_features(${target} PRIVATE c_std_11)
    target_compile_options(${target} PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
    )
    if(ENABLE_SANITIZERS)
        if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
            message(FATAL_ERROR "Sanitizers require Clang or GCC")
        endif()
        target_compile_options(${target} PRIVATE
            -fno-omit-frame-pointer
            -fsanitize=address,undefined
        )
        target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
    if(ENABLE_COVERAGE)
        if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
            message(FATAL_ERROR "Coverage requires Clang or GCC")
        endif()
        target_compile_options(${target} PRIVATE -O0 -g --coverage)
        target_link_options(${target} PRIVATE --coverage)
    endif()
endfunction()

# ── ctest is THE host-test manifest (audit F-10) ─────────────────────────────
# Every test registered below carries exactly one category label — audio, ble,
# kdp or core — plus an optional "slow" modifier label. tests/run_suite.sh
# derives its C-test set from `ctest --show-only=json-v1` and hard-fails if
# any registered test lacks a category label or carries an unknown label, so a
# test added here can never silently vanish from `make test-suite`, and full
# mode runs the same test set as `make test-c`. Label scheme:
#   audio|ble|kdp|core  — category; run_suite.sh --audio/--ble/--kdp/--core
#                         filter on it, full mode runs every category.
#   slow                — optional modifier; excluded by `make test-suite
#                         SUITE_ARGS=--quick` (ctest -LE slow).
function(kin_host_test name exe labels)
    if(NOT TARGET "${exe}")
        message(FATAL_ERROR "kin_host_test(${name}): ${exe} is not a CMake target")
    endif()
    add_test(NAME "${name}" COMMAND "${exe}")
    set_tests_properties("${name}" PROPERTIES LABELS "${labels}")
    set_property(GLOBAL APPEND PROPERTY AP510_REGISTERED_TEST_EXES "${exe}")
endfunction()

# WASM resource-LOD descriptor ABI: the host struct (wasm_engine_abi.h)
# must stay layout-identical to the guest header (platform/wasm/player_api.h)
# and to the byte-wise reader's offsets — _Static_asserts in the test.
add_executable(test_wasm_abi
    "${PROJECT_ROOT}/tests/test_wasm_abi.c"
)
target_include_directories(test_wasm_abi PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/platform"
)
# The guest header is copied verbatim from the pinned wasm ABI and carries
# clang import attributes plus clang diagnostic pragmas. GCC warns about both
# under -Werror even though the layout assertions are compiler-independent.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(test_wasm_abi PRIVATE -Wno-unknown-pragmas -Wno-attributes)
endif()
kin_host_test(wasm_abi test_wasm_abi core)
kin_host_test(cmsis_nn_result test_cmsis_nn_result core)
kin_host_test(cmsis_dsp_smoke test_cmsis_dsp_smoke audio)
kin_host_test(dsp-gain-parity test_dsp_parity audio)
kin_host_test(dsp_meter_cmsis test_dsp_meter_cmsis audio)
kin_host_test(dsp_meter_scalar test_dsp_meter_scalar audio)
kin_host_test(dsp_meter_gain test_dsp_meter_gain audio)
kin_host_test(rtt_ring test_rtt_ring core)
kin_host_test(rtt_unblock test_rtt_unblock core)
kin_host_test(bond_store_format test_bond_store_format core)
kin_host_test(bond_store_host test_bond_store_host core)
kin_host_test(sr1120_fake_spi test_sr1120_fake_spi core)
kin_host_test(miniuwb_adapter test_miniuwb_adapter core)
kin_host_test(streetpass_adapter test_streetpass_adapter ble)
kin_host_test(streetpass_offline_file test_streetpass_offline_file ble)
kin_host_test(streetpass_pawr test_streetpass_pawr ble)
kin_host_test(arachnid_sink test_arachnid_sink core)
kin_host_test(arachnid_speak test_arachnid_speak core)
kin_host_test(vendored_arachnid_log test_vendored_arachnid_log core)
kin_host_test(native_mailbox test_native_mailbox core)
kin_host_test(library_manager test_library_manager core)
kin_host_test(kdp_encoder test_kdp_encoder kdp)
kin_host_test(kdp_transport test_kdp_transport kdp)
kin_host_test(kin_input test_kin_input core)
kin_host_test(ble_mini_engine_adapter test_ble_mini_engine_adapter ble)
kin_host_test(id3 test_id3 core)
kin_host_test(audio_cmd_aot test_audio_cmd_aot audio)
kin_host_test(gyrfalcon_core test_gyrfalcon_core kdp)
kin_host_test(gyrfalcon_raster test_gyrfalcon_raster kdp)
kin_host_test(gyrfalcon_prim test_gyrfalcon_prim kdp)
kin_host_test(gyrfalcon_compositor test_gyrfalcon_compositor kdp)
kin_host_test(miniBLE test_miniBLE "ble;slow")
kin_host_test(ble_gatt test_ble_gatt ble)
kin_host_test(tape_start test_tape_start audio)
kin_host_test(audio_dsp test_audio_dsp audio)
kin_host_test(audio_pipeline test_audio_pipeline audio)
kin_host_test(audio_player test_audio_player audio)
kin_host_test(kdp_race test_kdp_race kdp)
kin_host_test(kdp_checkpoint_priority test_kdp_checkpoint_priority kdp)
kin_host_test(kdp_drain_stall test_kdp_drain_stall kdp)
kin_host_test(kin_font test_kin_font kdp)
kin_host_test(blit_decode test_blit_decode kdp)
kin_host_test(kdp_resource_sender test_kdp_resource_sender kdp)
kin_host_test(kdp_client_resource test_kdp_client_resource kdp)
kin_host_test(kdp_device_to_client test_kdp_device_to_client kdp)
kin_host_test(panic_dump test_panic_dump core)
kin_host_test(panic_replay test_panic_replay core)
kin_host_test(cover_art test_cover_art core)
kin_host_test(jpeg_roundtrip test_jpeg_roundtrip core)
kin_host_test(mixtape_format test_mixtape_format core)
kin_host_test(mixtape_store test_mixtape_store core)
kin_host_test(trim_engine test_trim_engine core)
kin_host_test(transition_engine test_transition_engine core)
kin_host_test(beat_sync test_beat_sync core)
kin_host_test(mixtape_sequencer test_mixtape_sequencer core)
kin_host_test(cdc_mixtape test_cdc_mixtape core)
kin_host_test(cdc_protocol test_cdc_protocol core)

# The platform half of the template: the storage stack (the ART STORE port),
# the audio port and the pica catalog reader. These are this line's tests,
# registered through the same labelled helper so that
# tests/run_suite.sh's "every registered test carries a category label" rule
# holds for them too.
kin_host_test(aic3204_regs test_aic3204_regs audio)
kin_host_test(audio_eq_wiring test_audio_eq_wiring audio)
kin_host_test(i2s_ring test_i2s_ring audio)
kin_host_test(catalog_mount test_catalog_mount core)
kin_host_test(storage_lfs test_storage_lfs core)
# The exhaustive power-cut sweep is split by GEOMETRY, not by sample: one
# binary, two CTest rows, each sweeping every program and every erase of its
# own geometry. The two rows use disjoint build-dir summary files; the
# storage_powercut_union row below proves the partition is complete.
add_test(NAME storage_powercut_p256
    COMMAND test_storage_powercut 0
        --summary-file=${CMAKE_CURRENT_BINARY_DIR}/storage_powercut-p256.summary)
set_tests_properties(storage_powercut_p256 PROPERTIES LABELS core)
add_test(NAME storage_powercut_p4k
    COMMAND test_storage_powercut 1
        --summary-file=${CMAKE_CURRENT_BINARY_DIR}/storage_powercut-p4k.summary)
set_tests_properties(storage_powercut_p4k PROPERTIES LABELS core)
set_property(GLOBAL APPEND PROPERTY AP510_REGISTERED_TEST_EXES test_storage_powercut)
kin_host_test(storage_nand_geometry test_storage_nand_geometry core)
kin_host_test(storage_emmc test_storage_emmc core)
kin_host_test(asset_store test_asset_store core)
kin_host_test(port_contract test_port_contract core)

# Power instrumentation: the host stub above compiles every marker out, and
# this Python gate runs the parser/math/schema suite.
kin_host_test(power_probe_stub test_power_probe_stub core)
kin_host_test(device_seek_sink test_device_seek_sink audio)
kin_host_test(psram_pasr test_psram_pasr core)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

# Fast union proof: re-derives the complete cut-point set from the binary's
# --counts mode and checks the two rows' emitted summaries against it. DEPENDS
# makes CTest wait for BOTH sweep rows; it does not re-run either sweep.
add_test(NAME storage_powercut_union
    COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_ROOT}/tests/host/check_powercut_partition.py"
        "$<TARGET_FILE:test_storage_powercut>"
        "${CMAKE_CURRENT_BINARY_DIR}/storage_powercut-p256.summary"
        "${CMAKE_CURRENT_BINARY_DIR}/storage_powercut-p4k.summary")
set_tests_properties(storage_powercut_union PROPERTIES
    LABELS core
    DEPENDS "storage_powercut_p256;storage_powercut_p4k")

add_test(NAME power_report
    COMMAND "${Python3_EXECUTABLE}" -m unittest discover -s "${PROJECT_ROOT}/tests" -p "test_power_report.py" -v)
set_tests_properties(power_report PROPERTIES LABELS core WORKING_DIRECTORY "${PROJECT_ROOT}")

# KDP -> Nema mapping conformance (docs/GPU_ENGINE.md): exact active op-name
# set from the vendored KDP table, every claimed Nema symbol declared in its
# listed vendored header, and a pinned canonical hash. No GPU calls, no
# renderer code and no pixel golden — byte-exactness needs an owner capture.
add_test(NAME nema-mapping
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_ROOT}/tools/check_nema_mapping.py")
set_tests_properties(nema-mapping PROPERTIES LABELS kdp WORKING_DIRECTORY "${PROJECT_ROOT}")

# ── The AS creative-template device lane ──────────────────────────────────
# Isolated: WAMR's runtime_lib.cmake appends -std=gnu99 to directory flags.
# The site integration view filters out WAMR's .in files and the vendored
# leafOS tree, so only a full checkout registers this gate. In a view the
# configure continues to the pre-existing, declared Cordio gap.
if(EXISTS "${PROJECT_ROOT}/third_party/wamr/core/version.h.in" AND
   EXISTS "${PROJECT_ROOT}/third_party/leafos/dist/leafos-creative.wasm" AND
   EXISTS "${PROJECT_ROOT}/third_party/leafos/dist/leafos-core.wasm")
  add_subdirectory(wamr "${CMAKE_CURRENT_BINARY_DIR}/wamr-host")

# The pinned gyrfalcon colour writer (quantiser + frame hash) that closes the
# host's frame bracket natively over the core wasm's own work plane and fb.
# Same six vendored TUs the firmware's gyrfalcon_color library compiles; no
# leafOS C translation unit is compiled any more (the C-free cutover).
add_library(gyrfalcon_color_host STATIC
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/src/ccanvas.c"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/src/rgb222.c"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/src/hash.c"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/src/csupport.c"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/src/xform.c"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/src/bam.c"
)
target_include_directories(gyrfalcon_color_host PUBLIC
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/include"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/ops/generated"
    "${PROJECT_ROOT}/third_party/kin-engines/sepia/include"
)
target_compile_options(gyrfalcon_color_host PRIVATE -w)

# The pure-WAMR host: the pinned leafOS CORE wasm (zero imports) and the pinned
# creative GUEST wasm (abi 524374, 40 imports), both instantiated in WAMR with
# the guest's `leafos` doors bridged to the core's exports and the seven host
# helpers implemented in src/creative_guest.c. This is the default UI's path
# (src/ui_source_as.c), so this gate proves the shipping contract — the pinned
# bytes, the refused-door scan, the exact 34 leafos / 6 albatross import split,
# the abi handshake, the 60/30 tick order, the closed frame bracket, the 21-
# field state_host lane and the 2/2 fixed guest memory.
add_executable(test_creative_guest
    "${PROJECT_ROOT}/src/creative_guest.c"
    "${PROJECT_ROOT}/src/device_seek_sink.c"
    "${PROJECT_ROOT}/src/generated/leafos_symbols.c"
    "${PROJECT_ROOT}/src/generated/albatross_symbols.c"
    "${PROJECT_ROOT}/tests/test_creative_guest.c"
)
target_include_directories(test_creative_guest PRIVATE
    "${PROJECT_ROOT}/src"
    "${PROJECT_ROOT}/third_party/leafos/include"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/include"
    "${PROJECT_ROOT}/third_party/kin-engines/gyrfalcon/ops/generated"
)
target_link_libraries(test_creative_guest PRIVATE gyrfalcon_color_host host_wamr m)
kin_host_test(creative_guest test_creative_guest kdp)
else()
  message(STATUS "creative guest host gate needs full vendored WAMR/leafOS trees; not registered in a filtered view")
endif()

# ── target <-> registration parity ──────────────────────────────────────────
# The two lists that used to drift were HOST_TEST_TARGETS (which got compile
# flags) and the kin_host_test() calls (which got ctest rows). There is now one
# derived authority: every `test_*` executable declared in THIS directory. Each
# gets the shared flags, then it must appear exactly once as a ctest command.
# Explicit exceptions: `power_report` and `nema-mapping` are Python rows with
# no C target; `kdp_generated_wire` / `host_littlefs` are support libraries, not test rows;
# WAMR/leafOS add their own targets in subdirectories, outside this directory.
get_property(_kin_dir_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
set(_kin_test_targets "")
foreach(_target IN LISTS _kin_dir_targets)
    if(_target MATCHES "^test_")
        list(APPEND _kin_test_targets "${_target}")
    endif()
endforeach()
list(REMOVE_DUPLICATES _kin_test_targets)
list(SORT _kin_test_targets)

foreach(_target IN LISTS _kin_test_targets)
    kin_host_target_flags("${_target}")
endforeach()
# heliaAOT-generated code legitimately lacks trailing newlines and uses unused
# callback parameters. Applied AFTER the -Wall/-Werror loop: clang re-enables
# -Wnewline-eof when -Wall/-Wpedantic follow the suppression.
target_compile_options(test_audio_cmd_aot PRIVATE
    -Wno-newline-eof
    -Wno-unused-parameter
)
# On the host the cycle-counter probe code compiles out entirely (no
# DWT/PMU/SysTick), leaving the probe helpers unused.
set_source_files_properties(
    "${AOT_MODULE_DIR}/src/aot_test_case.c"
    PROPERTIES COMPILE_OPTIONS "-Wno-unused-function"
)

get_property(_kin_registered GLOBAL PROPERTY AP510_REGISTERED_TEST_EXES)
list(REMOVE_DUPLICATES _kin_registered)
list(SORT _kin_registered)
if(NOT "${_kin_test_targets}" STREQUAL "${_kin_registered}")
    message(FATAL_ERROR
        "host-test target/registration mismatch:\n"
        "  targets:     ${_kin_test_targets}\n"
        "  registered:  ${_kin_registered}")
endif()
list(LENGTH _kin_test_targets _kin_target_count)
get_property(_kin_tests DIRECTORY PROPERTY TESTS)
list(LENGTH _kin_tests _kin_test_count)
message(STATUS
    "host-test parity: ${_kin_target_count} test executables, ${_kin_test_count} ctest rows "
    "(power_report and nema-mapping are the Python rows with no target)")
# CI provisions the full tree, so the creative-guest row and the vendored
# miniBLE/miniUWB rows are present. A missing gitignored module must fail the
# configure above, not quietly drop a row from this count.
# 75 registered rows: the two new genuine rows are streetpass_pawr and
# arachnid_speak; no existing row was dropped or skipped.
if(DEFINED ENV{CI} AND NOT "$ENV{CI}" STREQUAL "" AND NOT _kin_test_count EQUAL 75)
    message(FATAL_ERROR
        "CI host suite expected 75 ctest rows, found ${_kin_test_count}; "
        "a conditional test was dropped")
endif()
