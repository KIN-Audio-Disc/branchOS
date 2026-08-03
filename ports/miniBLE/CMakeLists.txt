# miniBLE -- standalone BLE host stack
# Zero external dependencies beyond newlib/libc

add_library(miniBLE STATIC
    miniBLE.c
    hci_mini.c
    gatt_mini.c
    smp_mini.c
    radio_mini.c
)

target_include_directories(miniBLE PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# Uses inline assembly for register access (CM55 IPC mailbox at 0x4002F000)
# and CMSIS-Core compiler builtins (cpsid/cpsie/dsb/wfi).
# No HAL, no AmbiqSuite, no open-amp, no Cordio, no rpmsg, no WSF required.
