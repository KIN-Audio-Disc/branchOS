# Bare-metal Cordio BLE host and Apollo510L RPMsg transport.
set(AP510_BLE_CORDIO_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../modules/nsx-ambiq-sdk/modules/nsx-cordio/sdk/third_party/cordio")
set(AP510_BLE_UECC_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../modules/nsx-ambiq-sdk/modules/nsx-cordio/sdk/third_party/uecc")
set(AP510_BLE_WRAPPER_ROOT
    "${CMAKE_CURRENT_LIST_DIR}/../modules/nsx-ambiq-sdk/modules/nsx-ble")
set(AP510_BLE_AMBIQ_SNAPSHOT
    "${CMAKE_CURRENT_LIST_DIR}/../modules/neuralspot-ble-sdk/extern/AmbiqSuite/test3")
set(AP510_BLE_OPENAMP_ROOT "${AP510_BLE_AMBIQ_SNAPSHOT}/third_party/open-amp")

if(NOT EXISTS "${AP510_BLE_AMBIQ_SNAPSHOT}/devices/am_devices_510L_radio.h")
    message(FATAL_ERROR
        "Apollo510L BLE dependency is missing. Run: python3 tools/sync_ble_deps.py")
endif()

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
    # Supplies wsf_platform_now_ms() from the FreeRTOS tick. WSF no longer owns
    # SysTick; the kernel does, and two SysTick_Handler definitions will not link.
    "${CMAKE_CURRENT_LIST_DIR}/../ports/cordio/wsf_platform_freertos.c"
    "${CMAKE_CURRENT_LIST_DIR}/../ports/cordio/ap510_ble_compat.c"
)
set(AP510_BLE_VENDOR_SOURCES
    ${AP510_BLE_CORDIO_SOURCES}
    ${AP510_BLE_OPENAMP_SOURCES}
    "${AP510_BLE_UECC_ROOT}/uECC.c"
    "${AP510_BLE_UECC_ROOT}/uECC_ll.c"
    "${AP510_BLE_AMBIQ_SNAPSHOT}/src/am_devices_510L_radio.c"
    "${AP510_BLE_AMBIQ_SNAPSHOT}/third_party/cordio/ble-host/sources/hci/ambiq/510L_radio/hci_drv_510L_radio.c"
    "${AP510_BLE_AMBIQ_SNAPSHOT}/third_party/cordio/ble-host/sources/hci/ambiq/510L_radio/hci_vs_510L_radio.c"
    "${AP510_BLE_WRAPPER_ROOT}/src/ns_ble.c"
)
add_library(ap510_ble_stack STATIC
    ${AP510_BLE_LOCAL_SOURCES}
    ${AP510_BLE_VENDOR_SOURCES}
)

target_include_directories(ap510_ble_stack PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/../ports/cordio"
    "${AP510_BLE_AMBIQ_SNAPSHOT}/CMSIS/ARM/Include"
    "${AP510_BLE_AMBIQ_SNAPSHOT}/third_party/cordio/ble-host/sources/hci/ambiq/510L_radio"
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
    "${AP510_BLE_AMBIQ_SNAPSHOT}/devices"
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
    nsx::board_flags
    nsx::ambiq_hal
    nsx::ambiq_bsp
    nsx::runtime_core
    # The WSF port reads the FreeRTOS tick for its millisecond clock, so it
    # needs the kernel headers. FreeRTOS owns SysTick; WSF derives from it.
    nsx::freertos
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
        "HciVscSetRfPowerLevelEx=ap510_ble_tx_power_compat"
    COMPILE_OPTIONS
        "-w;-include;${CMAKE_CURRENT_LIST_DIR}/../ports/cordio/nsx_ble_compat.h"
)
