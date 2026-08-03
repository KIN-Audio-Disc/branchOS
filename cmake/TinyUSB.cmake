# TinyUSB device stack, built for a single mass-storage interface.
#
# The stack and the Apollo5 device controller driver are vendored in
# third_party/tinyusb. Only the device half is compiled: this board is a USB
# peripheral, and the host classes would pull in buffers that never get used.
#
# UAC2 audio remains unimplemented - see AP510_ENABLE_USB_AUDIO in the top-level
# CMakeLists, which is still gated. Mass storage is separate and does not depend
# on the audio descriptors or on PHY validation for isochronous transfers.
#
# The DCD defines am_usb_isr(), which the NSX startup vector table declares as a
# weak alias to the default handler, so linking this library routes USB
# interrupts without touching the startup code.

set(_ap510_tusb "${CMAKE_CURRENT_LIST_DIR}/../third_party/tinyusb")

add_library(ap510_tinyusb STATIC
    "${_ap510_tusb}/source/src/tusb.c"
    "${_ap510_tusb}/source/src/common/tusb_fifo.c"
    "${_ap510_tusb}/source/src/device/usbd.c"
    "${_ap510_tusb}/source/src/device/usbd_control.c"
    "${_ap510_tusb}/source/src/class/msc/msc_device.c"
    "${_ap510_tusb}/source/src/class/cdc/cdc_device.c"
    "${_ap510_tusb}/ambiq_port/apollo5/dcd_apollo5.c"
)

target_include_directories(ap510_tinyusb PUBLIC
    "${_ap510_tusb}/source/src"
    "${_ap510_tusb}/ambiq_port/apollo5"
    "${CMAKE_CURRENT_LIST_DIR}/../src/usb"
)

# The DCD needs the HAL and BSP headers; tusb_config.h is found through the
# src/usb include directory above.
target_link_libraries(ap510_tinyusb PUBLIC
    ap510::board_flags
    ap510::hal
    ap510::bsp
)

# The DCD gates its PHY and power setup on AM_PART_APOLLO330P_510L, while the
# rest of the build uses the SDK's AM_PART_APOLLO510L. Same silicon, two names:
# without this, every part-specific block in the DCD compiles out, and
# am_hal_usb_initialize() fails with pUSBHandle left null, so dcd_init() returns
# false and the device never enumerates.
#
# Scoped to this target on purpose. Defining it globally would let it reach the
# SDK headers, which key off AM_PART_APOLLO510L and have no opinion about this
# name - only the vendored DCD needs it.
target_compile_definitions(ap510_tinyusb PRIVATE AM_PART_APOLLO330P_510L=1)

# TinyUSB is a vendored third-party snapshot: it does not build clean under this
# application's -Werror settings, and patching upstream warnings would make the
# snapshot harder to update.
target_compile_options(ap510_tinyusb PRIVATE
    -Wno-error
    -Wno-unused-parameter
    -Wno-sign-compare
)

unset(_ap510_tusb)
