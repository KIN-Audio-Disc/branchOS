# The one image's miniBLE transport: generic OpenAMP/RPMsg/virtio/libmetal
# sources plus the Apollo510L radio driver, now owned in this repository under
# ports/miniBLE/transport. No sparse snapshot, no patch chain, no Cordio WSF,
# uECC, ns_ble.c, legacy scheduler system port, NSX_CORDIO or WSF define is
# part of this target. Third-party copyright and SPDX headers are preserved in
# every copied source; see ports/miniBLE/transport/NOTICE.md.
set(AP510_BLE_TRANSPORT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../ports/miniBLE/transport")
set(AP510_BLE_OPENAMP_ROOT "${AP510_BLE_TRANSPORT_ROOT}/open-amp")
set(AP510_BLE_LIBMETAL_SHIM "${CMAKE_CURRENT_LIST_DIR}/../ports/miniBLE/libmetal_baremetal")

if(NOT EXISTS "${AP510_BLE_TRANSPORT_ROOT}/radio/am_devices_510L_radio.h")
    message(FATAL_ERROR "Apollo510L BLE transport sources are missing under ports/miniBLE/transport")
endif()
if(NOT EXISTS "${AP510_BLE_LIBMETAL_SHIM}/libmetal/lib/sys.h")
    message(FATAL_ERROR "Bare-metal libmetal shadow headers are missing under ports/miniBLE/")
endif()

set(AP510_BLE_TRANSPORT_GENERIC_SOURCES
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
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/irq.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/log.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/shmem.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/softirq.c"
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib/version.c"
    "${AP510_BLE_TRANSPORT_ROOT}/radio/am_devices_510L_radio.c"
)

add_library(ap510_ble_transport STATIC
    ${AP510_BLE_TRANSPORT_GENERIC_SOURCES}
    "${CMAKE_CURRENT_LIST_DIR}/../ports/miniBLE/libmetal_baremetal.c"
)

# The shim root is FIRST: libmetal/lib/... includes resolve to repo-owned
# bare-metal headers before the transport tree. The transport's libmetal/lib is
# still needed for non-system helpers (atomic.h, compiler.h, metal_list.h,
# utilities.h, errno.h, config.h).
target_include_directories(ap510_ble_transport BEFORE PUBLIC
    "${AP510_BLE_LIBMETAL_SHIM}"
    "${AP510_BLE_LIBMETAL_SHIM}/libmetal/lib"
    "${CMAKE_CURRENT_LIST_DIR}/../vendor/ambiq-sdk-5.2.0/CMSIS/ARM/Include"
    "${AP510_BLE_TRANSPORT_ROOT}/radio"
    "${AP510_BLE_OPENAMP_ROOT}"
    "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/backends"
    "${AP510_BLE_OPENAMP_ROOT}/apps/ipc_service/include/ipc"
    "${AP510_BLE_OPENAMP_ROOT}/lib/include"
    "${AP510_BLE_OPENAMP_ROOT}/lib/include/internal"
    "${AP510_BLE_OPENAMP_ROOT}/lib/include/openamp"
    "${AP510_BLE_OPENAMP_ROOT}/lib/rpmsg"
)
# The transport's libmetal/lib is an -idirafter fallback for short helper
# includes (metal_list.h, errno.h, config.h) but must NOT shadow newlib's
# <time.h> for the radio driver. The shadow dir above wins for every system
# header name.

target_link_libraries(ap510_ble_transport PUBLIC
    nsx::board_flags
    nsx::ambiq_hal
    nsx::ambiq_bsp
    nsx::runtime_core
)

target_compile_definitions(ap510_ble_transport PUBLIC NSX_BLE)
target_compile_definitions(ap510_ble_transport PRIVATE VIRTIO_USE_DCACHE)
# The A870/A871 SHM-config handshake is always sent before the endpoint bind:
# Ambiq Zephyr's validated Apollo510dL pairing uses the five-word request
# {0xA870, 3, shm_addr, shm_size, 704} on vendor channel 2. With the unchanged
# installed BTDM v1.4.0 image this reaches stage=6 ready and advertising;
# the earlier failure was the skipped/short host handshake, not the controller.
# Do not reintroduce the static-SHM shortcut or raise the 500 ms wait.

# Force the repo-owned prelude into vendored sources: their quoted includes
# would otherwise find the transport headers (and their legacy scheduler tails)
# first.
target_compile_options(ap510_ble_transport PRIVATE
    -include
    "${AP510_BLE_LIBMETAL_SHIM}/libmetal/lib/sys.h"
    -idirafter
    "${AP510_BLE_OPENAMP_ROOT}/libmetal/lib"
    -Wall -Wextra -Wpedantic -Werror
)
set_source_files_properties(${AP510_BLE_TRANSPORT_GENERIC_SOURCES}
    PROPERTIES COMPILE_OPTIONS "-w"
)
