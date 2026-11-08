cmake_minimum_required(VERSION 3.24)
project(ap510dl_host_tests LANGUAGES C)

include(CTest)

option(ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ENABLE_COVERAGE "Enable gcov-compatible coverage instrumentation" OFF)

get_filename_component(PROJECT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

add_executable(test_cmsis_nn_result
    "${PROJECT_ROOT}/src/cmsis_nn_result.c"
    "${PROJECT_ROOT}/tests/test_cmsis_nn_result.c"
)
target_include_directories(test_cmsis_nn_result PRIVATE "${PROJECT_ROOT}/src")
add_executable(test_bond_store_format
    "${PROJECT_ROOT}/src/bond_store_format.c"
    "${PROJECT_ROOT}/tests/test_bond_store_format.c"
)
target_include_directories(test_bond_store_format PRIVATE "${PROJECT_ROOT}/src")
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
# The conformance fixture is a byte-for-byte copy of the kin-engines vector, so
# the test needs its path at compile time (CTest runs from the build dir).
target_compile_definitions(test_kdp_encoder PRIVATE
    KDP_VECTOR_PATH="${PROJECT_ROOT}/tests/vectors/kdp_v2_core.hex")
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
    "${PROJECT_ROOT}/src/aic3204_i2c.c"
    "${PROJECT_ROOT}/src/audio_service.c"
    "${PROJECT_ROOT}/src/native_mailbox.c"
    "${PROJECT_ROOT}/tests/host/test_i2s_ring.c"
)
target_include_directories(test_i2s_ring PRIVATE "${PROJECT_ROOT}/src")

add_executable(test_catalog_mount
    "${PROJECT_ROOT}/src/catalog_mount.c"
    "${PROJECT_ROOT}/tests/host/test_catalog_mount.c"
)
target_include_directories(test_catalog_mount PRIVATE "${PROJECT_ROOT}/src")
if(AP510_PICA_INCLUDE_DIR)
    target_include_directories(test_catalog_mount PRIVATE
        "${AP510_PICA_INCLUDE_DIR}")
endif()
# The seeded pack is committed DATA (pica's shipped 16-release image), not
# toolchain output: the test needs its path at compile time because CTest runs
# from the build directory. The audio pack is the same kind of committed DATA —
# a verbatim copy of pica's current pack, which is the one that declares audio
# asset ids — and it is a SECOND fixture, never a replacement: the two exercise
# different branches (docs/CATALOG.md §1).
target_compile_definitions(test_catalog_mount PRIVATE
    CATALOG_SEED_PACK_PATH="${PROJECT_ROOT}/tests/host/fixtures/catalog.seed.pack"
    CATALOG_AUDIO_PACK_PATH="${PROJECT_ROOT}/tests/host/fixtures/catalog.audio.pack"
)

set(CORDIO_WSF_ROOT
    "${PROJECT_ROOT}/modules/nsx-ambiq-sdk/modules/nsx-cordio/sdk/third_party/cordio/wsf")
add_executable(test_wsf_timer
    "${PROJECT_ROOT}/ports/cordio/wsf_timer.c"
    "${PROJECT_ROOT}/tests/test_wsf_timer.c"
    "${CORDIO_WSF_ROOT}/sources/port/freertos/wsf_queue.c"
)
target_include_directories(test_wsf_timer PRIVATE
    "${PROJECT_ROOT}/tests/host/stubs"
    "${CORDIO_WSF_ROOT}/include"
    "${CORDIO_WSF_ROOT}/sources/port/freertos"
)
add_executable(test_wsf_os
    "${PROJECT_ROOT}/ports/cordio/wsf_os.c"
    "${PROJECT_ROOT}/tests/test_wsf_os.c"
)
target_include_directories(test_wsf_os PRIVATE
    "${PROJECT_ROOT}/tests/host/stubs"
    "${CORDIO_WSF_ROOT}/include"
    "${CORDIO_WSF_ROOT}/sources"
    "${CORDIO_WSF_ROOT}/sources/port/freertos"
)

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

# The asset store (src/asset_store.c): id -> audio/<sha256>.mp3 through the
# manifest and the littlefs stream primitive. It is compiled here rather than
# into host_littlefs because the firmware binary does not carry it yet on the
# host side; the ARM target does (CMakeLists.txt, ap510dl_template).
add_executable(test_asset_store
    "${PROJECT_ROOT}/src/asset_store.c"
    "${PROJECT_ROOT}/src/catalog_mount.c"
    "${PROJECT_ROOT}/tests/host/test_asset_store.c"
)
target_link_libraries(test_asset_store PRIVATE host_littlefs)
# Part B of the asset test starts where a device starts: it mounts the
# audio-carrying fixture, reads a record's AUDIO frame and takes the asset id
# from the pack, then asks the store to resolve that id. That is why the mount
# is linked here and why the fixture path is baked in — the id under test is the
# catalogue's own, not one the test invented.
target_include_directories(test_asset_store PRIVATE "${PROJECT_ROOT}/src")
if(AP510_PICA_INCLUDE_DIR)
    target_include_directories(test_asset_store PRIVATE
        "${AP510_PICA_INCLUDE_DIR}")
endif()
target_compile_definitions(test_asset_store PRIVATE
    CATALOG_AUDIO_PACK_PATH="${PROJECT_ROOT}/tests/host/fixtures/catalog.audio.pack"
)

# The eMMC binding (src/storage_emmc.c) and the boot sequence that hangs off
# it. The medium is a stub installed through kin_emmc_block_api_t, because a
# workstation has no SDIO host; catalog_mount is linked in because the boot
# path mounts a real pack through it.
#
# KIN_EMMC_PARTITION_FIRST_BLOCK=8 is deliberate: it makes the partition offset
# a build-level fact the test can assert on, so "address 0 of the vtable is
# medium block 8" is proved by the medium's first 8 blocks being untouched
# after a format, rather than by reading the code.
add_executable(test_storage_emmc
    "${PROJECT_ROOT}/src/storage_emmc.c"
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

set(HOST_TEST_TARGETS
    test_cmsis_nn_result
    test_bond_store_format
    test_native_mailbox
    test_library_manager
    test_kdp_encoder
    test_kdp_transport
    test_aic3204_regs
    test_i2s_ring
    test_catalog_mount
    test_wsf_timer
    test_wsf_os
    test_storage_lfs
    test_storage_powercut
    test_storage_nand_geometry
    test_storage_emmc
    test_asset_store
)
foreach(_target IN LISTS HOST_TEST_TARGETS)
    target_compile_features(${_target} PRIVATE c_std_11)
    target_compile_options(${_target} PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
    )
endforeach()

if(ENABLE_SANITIZERS)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        foreach(_target IN LISTS HOST_TEST_TARGETS)
            target_compile_options(${_target} PRIVATE
                -fno-omit-frame-pointer
                -fsanitize=address,undefined
            )
            target_link_options(${_target} PRIVATE -fsanitize=address,undefined)
        endforeach()
    else()
        message(FATAL_ERROR "Sanitizers require Clang or GCC")
    endif()
endif()

if(ENABLE_COVERAGE)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        foreach(_target IN LISTS HOST_TEST_TARGETS)
            target_compile_options(${_target} PRIVATE -O0 -g --coverage)
            target_link_options(${_target} PRIVATE --coverage)
        endforeach()
    else()
        message(FATAL_ERROR "Coverage requires Clang or GCC")
    endif()
endif()

add_test(NAME cmsis_nn_result COMMAND test_cmsis_nn_result)
add_test(NAME bond_store_format COMMAND test_bond_store_format)
add_test(NAME native_mailbox COMMAND test_native_mailbox)
add_test(NAME library_manager COMMAND test_library_manager)
add_test(NAME kdp_encoder COMMAND test_kdp_encoder)
add_test(NAME kdp_transport COMMAND test_kdp_transport)
add_test(NAME aic3204_regs COMMAND test_aic3204_regs)
add_test(NAME i2s_ring COMMAND test_i2s_ring)
add_test(NAME catalog_mount COMMAND test_catalog_mount)
add_test(NAME wsf_timer COMMAND test_wsf_timer)
add_test(NAME wsf_os COMMAND test_wsf_os)
add_test(NAME storage_lfs COMMAND test_storage_lfs)
add_test(NAME storage_powercut COMMAND test_storage_powercut)
add_test(NAME storage_nand_geometry COMMAND test_storage_nand_geometry)
add_test(NAME storage_emmc COMMAND test_storage_emmc)
add_test(NAME asset_store COMMAND test_asset_store)
