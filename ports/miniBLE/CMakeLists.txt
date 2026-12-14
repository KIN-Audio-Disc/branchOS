# miniBLE -- BLE host stack, linked into the one scheduled image
# Zero external dependencies beyond newlib/libc

add_library(miniBLE STATIC
    miniBLE.c
    hci_mini.c
    gatt_mini.c
    smp_mini.c
    radio_mini.c
    conn_mini.c
    # LE Audio host layer (ASCS ASE subset, CIG lifecycle, ISO SDU ring, LC3)
    le_audio_services.c
    mini_cig.c
    mini_iso.c
    lc3.c
    # Classic BR/EDR host components (L2CAP-classic, SDP, AVDTP, AVRCP, SBC, A2DP)
    l2cap_classic.c
    sdp_client.c
    avdtp.c
    avrcp_target.c
    sbc.c
    a2dp_sink.c
)

target_include_directories(miniBLE PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# Uses inline assembly for register access (CM55 IPC mailbox at 0x4002F000)
# and CMSIS-Core compiler builtins (cpsid/cpsie/dsb/wfi).
# No HAL, no AmbiqSuite, no open-amp, no Cordio, no rpmsg, no WSF required.
