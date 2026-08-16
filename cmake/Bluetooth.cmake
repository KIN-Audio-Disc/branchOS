# miniBLE BLE host + Apollo510L RPMsg transport — SDK 5.2.0 native.
#
# The BLE host is fixed: miniBLE (ports/miniBLE/). The legacy vendored
# WSF/ble-host was removed in P3 (2026-08-16, docs/BLE_MIGRATION.md);
# everything below serves the miniBLE image and its shared transport
# (am_devices_510L_radio.c + OpenAMP static vrings).

set(AP510_BLE_SDK_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../vendor/ambiq-sdk-5.2.0")
set(AP510_BLE_OPENAMP_ROOT "${AP510_BLE_SDK_ROOT}/third_party/open-amp")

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

# ---- miniBLE host stack (ports/miniBLE/) --------------------------------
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
# compile/link-only exploration components, BLE_MIGRATION.md §1.2).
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
