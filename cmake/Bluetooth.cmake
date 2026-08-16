# Cordio BLE host and Apollo510L RPMsg transport — SDK 5.2.0 native.
#
# AP510_BLE_HOST selects the host stack (CMakeLists.txt option, default "miniBLE"):
#   miniBLE  -> the standalone miniBLE host (ports/miniBLE/). The transport
#               (am_devices_510L_radio.c + OpenAMP static vrings) is shared;
#               only the host stack differs. The default here, in Makefile
#               (BLE_HOST ?= miniBLE) and in CMakeLists.txt must agree — the
#               agreement is pinned by tests/test_arachnid.py
#               (BleHostDefaultAgreementTests).
#   cordio   -> the vendored Cordio WSF/ble-host + Ambiq OpenAMP transport
#               (ap510_ble_stack, exactly as before — docs/BLE_MIGRATION.md)
#
# The SDK/OpenAMP source lists below are shared by both hosts.
set(AP510_BLE_CORDIO_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../vendor/cordio/cordio")
set(AP510_BLE_UECC_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../vendor/uecc/uecc")
set(AP510_BLE_WRAPPER_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../vendor/nsx-ambiq-sdk/modules/nsx-ble")
set(AP510_BLE_SDK_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../vendor/ambiq-sdk-5.2.0")
set(AP510_BLE_OPENAMP_ROOT "${AP510_BLE_SDK_ROOT}/third_party/open-amp")

function(ap510_ble_glob out_var)
    set(_sources "")
    foreach(_dir IN LISTS ARGN)
        file(GLOB _found CONFIGURE_DEPENDS "${_dir}/*.c")
        list(APPEND _sources ${_found})
    endforeach()
    set(${out_var} ${_sources} PARENT_SCOPE)
endfunction()

ap510_ble_glob(AP510_BLE_CORDIO_SOURCES
    "${AP510_BLE_CORDIO_ROOT}/wsf/sources/util"
    "${AP510_BLE_CORDIO_ROOT}/wsf/sources/port/freertos"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/att"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/cfg"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/dm"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/hci"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/l2c"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/smp"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/sec/common"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/sec/uecc"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/hci/ambiq"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/apps/app"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/apps/app/common"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/profiles/gatt"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/services"
)
list(REMOVE_ITEM AP510_BLE_CORDIO_SOURCES
    "${AP510_BLE_CORDIO_ROOT}/wsf/sources/port/freertos/wsf_os.c"
    "${AP510_BLE_CORDIO_ROOT}/wsf/sources/port/freertos/wsf_timer.c"
)

set(AP510_BLE_OPENAMP_SOURCES
    "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/ipc_service.c"
    "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/backends/ipc_rpmsg_static_vrings.c"
    "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/lib/ipc_rpmsg.c"
    "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/lib/ipc_static_vrings.c"
    "${AP510_BLE_OPENAMP_ROOT}/lib/rpmsg/rpmsg.c"
    "${AP510_BLE_OPENAMP_ROOT}/lib/rpmsg/rpmsg_virtio.c"
    "${AP510_BLE_OPENAMP_ROOT}/lib/utils/utilities.c"
    "${AP510_BLE_OPENAMP_ROOT}/lib/virtio/virtio.c"
    "${AP510_BLE_OPENAMP_ROOT}/lib/virtio/virtqueue.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/device.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/dma.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/init.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/io.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/log.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/shmem.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/softirq.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/version.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/system/freertos/freertos_device.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/system/freertos/freertos_init.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/system/freertos/freertos_io.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/system/freertos/freertos_shmem.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/system/freertos/apollo510L/sys.c"
)

set(AP510_BLE_LOCAL_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/../ports/cordio/wsf_os.c"
    "${CMAKE_CURRENT_LIST_DIR}/../ports/cordio/wsf_timer.c"
    "${CMAKE_CURRENT_LIST_DIR}/../ports/cordio/wsf_platform_freertos.c"
    "${CMAKE_CURRENT_LIST_DIR}/../ports/cordio/ap510_ble_compat.c"
)
set(AP510_BLE_VENDOR_SOURCES
    ${AP510_BLE_CORDIO_SOURCES}
    ${AP510_BLE_OPENAMP_SOURCES}
    "${AP510_BLE_UECC_ROOT}/uECC.c"
    "${AP510_BLE_UECC_ROOT}/uECC_ll.c"
    "${AP510_BLE_SDK_ROOT}/devices/am_devices_510L_radio.c"
    "${AP510_BLE_SDK_ROOT}/third_party/cordio/ble-host/sources/hci/ambiq/510L_radio/hci_drv_510L_radio.c"
    "${AP510_BLE_SDK_ROOT}/third_party/cordio/ble-host/sources/hci/ambiq/510L_radio/hci_vs_510L_radio.c"
    "${AP510_BLE_WRAPPER_ROOT}/src/ns_ble.c"
)
if(NOT AP510_BLE_HOST STREQUAL "miniBLE")
add_library(ap510_ble_stack STATIC
    ${AP510_BLE_LOCAL_SOURCES}
    ${AP510_BLE_VENDOR_SOURCES}
)

target_include_directories(ap510_ble_stack PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/../ports/cordio"
    "${CMAKE_CURRENT_LIST_DIR}/../vendor/nsx-ambiq-sdk/modules/nsx-core/includes-api"
    "${AP510_BLE_SDK_ROOT}/CMSIS/ARM/Include"
    "${AP510_BLE_SDK_ROOT}/devices"
    "${AP510_BLE_SDK_ROOT}/third_party/cordio/ble-host/sources/hci/ambiq/510L_radio"
    "${AP510_BLE_CORDIO_ROOT}/wsf/include"
    "${AP510_BLE_CORDIO_ROOT}/wsf/sources"
    "${AP510_BLE_CORDIO_ROOT}/wsf/sources/util"
    "${AP510_BLE_CORDIO_ROOT}/wsf/sources/port/freertos"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/include"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/att"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/cfg"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/dm"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/hci"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/l2c"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/stack/smp"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/sec/common"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/hci/ambiq"
    "${AP510_BLE_CORDIO_ROOT}/ble-host/sources/hci/ambiq/510L_radio"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/include/app"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/apps"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/apps/app"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/profiles/include"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/profiles"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/profiles/gatt"
    "${AP510_BLE_CORDIO_ROOT}/ble-profiles/sources/services"
    "${AP510_BLE_UECC_ROOT}"
    "${AP510_BLE_WRAPPER_ROOT}/includes-api"
    "${AP510_BLE_OPENAMP_ROOT}"
    "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/backends"
    "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/include/ipc"
    "${AP510_BLE_OPENAMP_ROOT}/lib/include"
    "${AP510_BLE_OPENAMP_ROOT}/lib/include/internal"
    "${AP510_BLE_OPENAMP_ROOT}/lib/include/openamp"
    "${AP510_BLE_OPENAMP_ROOT}/lib/rpmsg"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/system/freertos/apollo510L"
)

target_link_libraries(ap510_ble_stack PUBLIC
    ap510::board_flags
    ap510::hal
    ap510::bsp
    ap510::freertos
)
target_compile_definitions(ap510_ble_stack PUBLIC NSX_BLE NSX_CORDIO)
target_compile_definitions(ap510_ble_stack PRIVATE
    VIRTIO_USE_DCACHE
    SEC_ECC_CFG=SEC_ECC_CFG_UECC
    WSF_MAX_HANDLERS=12
)
target_compile_options(ap510_ble_stack PRIVATE -Wall -Wextra -Wpedantic -Werror)
set_source_files_properties(
    ${AP510_BLE_VENDOR_SOURCES}
    PROPERTIES COMPILE_OPTIONS "-w"
)
set_source_files_properties(
    "${AP510_BLE_UECC_ROOT}/uECC.c"
    "${AP510_BLE_UECC_ROOT}/uECC_ll.c"
    PROPERTIES COMPILE_OPTIONS "-w;-fomit-frame-pointer"
)
set_source_files_properties(
    "${AP510_BLE_WRAPPER_ROOT}/src/ns_ble.c"
    PROPERTIES COMPILE_DEFINITIONS
        "HciVscSetRfPowerLevelEx=ap510_ble_tx_power_compat"  # pragma: allowlist secret
    COMPILE_OPTIONS
        "-w;-include;${CMAKE_CURRENT_LIST_DIR}/../ports/cordio/nsx_ble_compat.h"
)

else()
    # ---- miniBLE host stack (ports/miniBLE/) -------------------------------
    # The miniBLE CMakeLists defines a `miniBLE` STATIC library (radio_mini.c
    # included unconditionally — the transport adapter over the Ambiq radio
    # driver). Inherit the SoC compile flags for the Cortex-M55 ABI and keep
    # host-test warning parity.
    add_subdirectory(
        "${CMAKE_CURRENT_LIST_DIR}/../ports/miniBLE"
        "${CMAKE_CURRENT_BINARY_DIR}/miniBLE")
    target_link_libraries(miniBLE PUBLIC ap510::board_flags ap510::hal)
    target_compile_options(miniBLE PRIVATE -Wall -Wextra -Wpedantic -Werror)
    # GCC -O3 object-size analysis false positives on VLA-backed memcpy in
    # the pre-existing BR/EDR sources (sdp_client.c / l2cap_classic.c —
    # compile/link-only components, BLE_MIGRATION.md §1.2).
    target_compile_options(miniBLE PRIVATE -Wno-array-bounds -Wno-stringop-overflow)

    # ---- transport: Ambiq radio driver + OpenAMP static vrings -------------
    # radio_mini.c adapts miniBLE onto am_devices_510L_radio.c (proven init:
    # RSS bootup, CM4 wakeup, SHM-config handshake, IPCINIT wait) + the OpenAMP
    # ipc_service/rpmsg/static-vring stack. The rpmsg layer is retained for
    # now because am_devices_510L_radio.c's data path is written against it;
    # dropping rpmsg is a post-P0 optimization (rewrite its data path onto
    # ipc_static_vrings.c directly).
    add_library(ap510_ble_transport_mini STATIC
        ${AP510_BLE_OPENAMP_SOURCES}
        "${AP510_BLE_SDK_ROOT}/devices/am_devices_510L_radio.c"
    )
    target_include_directories(ap510_ble_transport_mini PUBLIC
        "${AP510_BLE_OPENAMP_ROOT}"
        "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/backends"
        "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/include/ipc"
        "${AP510_BLE_OPENAMP_ROOT}/lib/include"
        "${AP510_BLE_OPENAMP_ROOT}/lib/include/internal"
        "${AP510_BLE_OPENAMP_ROOT}/lib/include/openamp"
        "${AP510_BLE_OPENAMP_ROOT}/lib/rpmsg"
        "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/system/freertos/apollo510L"
    )
    target_link_libraries(ap510_ble_transport_mini PUBLIC
        ap510::board_flags ap510::hal ap510::bsp ap510::freertos
    )
    target_compile_definitions(ap510_ble_transport_mini PRIVATE VIRTIO_USE_DCACHE)
    set_source_files_properties(
        ${AP510_BLE_OPENAMP_SOURCES}
        "${AP510_BLE_SDK_ROOT}/devices/am_devices_510L_radio.c"
        PROPERTIES COMPILE_OPTIONS "-w"
    )

    target_link_libraries(miniBLE PUBLIC ap510_ble_transport_mini)
endif()
