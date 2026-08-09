# BTDM v1.4.0 CM4 controller — ISO / radio / system-request dispatch path

Reverse-engineering notes for the Ambiq type-3 BLE controller image
(`artifacts/radio/cm4_btdm_v1p4p0_raw.bin`, Ghidra project `ap510l_cm4`).
This document maps how the controller routes HCI vendor/system requests and
LE ISO (CIS/BIG) commands from the CM4 host (Cordio) down to the radio
firmware, and which handlers are actually implemented. It exists to answer
one product question: **which LE Audio features are reachable on this
controller** (answer: unicast CIS + broadcast BIG yes; PAwR and classic
audio no — see `docs/STATUS.md`).

All addresses are bare hex in the single `ram` space of the Ghidra program.

---

## 1. Dispatch architecture (short version)

```
ll_init (0x45fd8)
  -> FUN_00054756
     -> FUN_00044800(5, 0x5ce44)     ; register static table into RAM slot[5]
        (slot array base 0x3c1c8c, slot5 = 0x3c1c8c + 0x14)

HCI/system command arrives
  -> FUN_00044830 (dispatch core, 0x44830..0x44893)
     slot table = *(int*)(0x3c1c8c + (cmd & 0xff)*4)
     gate: (cmd>>8) < *(u16*)(desc+8)  and  enable byte desc+4+(cmd>>8) == mask
     -> FUN_00056266 (list walker, head=DAT_00044898 pred=DAT_0004489c)
        -> FUN_00055f2c (per-node callback dispatch)
        -> FUN_00044478(4) (poll)
```

The static ISO/system command handler table lives at **0x5ce50..0x5cf57**:
**33 entries × 8 bytes** of `{u32 opcode, u32 Thumb handler}`. Its head is
`0x5ce44` (the only code reference to the table is the literal
`44 ce 05 00` at 0x4abac). Ghidra's auto-label `hci_cmd_handler_table3` at
0x5cee0 is **mid-table** (the 0x2067 entry), not a base.

Two other dispatch families also exist and should not be confused with this
one:

- **0x1100 message pump** `FUN_0001e624` — sole caller of the four
  binary-search dispatchers `FUN_0001fac4` (8 HCI command groups, descriptor
  table at 0x5acf8; group 7 = 0x5ae94, 0x83 entries), `FUN_0001fb2c`
  (0x30×8B @ 0x5ab70), `FUN_0001fb38` (2 entries @ 0x5ab58), `FUN_0001fb44`
  (0x29 @ 0x5aa08). This handles standard LE commands (e.g. 0x0801 LE Set
  Event Mask) and the 0x1100-series inter-task messages.
- **RAM slot dispatch** `FUN_00044830` — fan-out over registered tables with
  per-opcode enable bytes (described above). ~58 callers, mostly HCI event
  senders in the 0x26xxx / 0x52xxx ranges.

---

## 2. ISO/system command table (0x5ce50..0x5cf57)

Re-decoded from raw bytes 2026-08-07 (the earlier table had misaligned rows
from 0x5ce90 onward; addresses below are authoritative):

| Entry addr | Opcode | Handler (Thumb) | Status |
|---|---|---|---|
| 0x5ce50 | 0x0001 | 0x4b8b4 | **named** big_record_build |
| 0x5ce58 | 0x021E | 0x4cb98 | **named** cis_established_evt |
| 0x5ce60 | 0x021F | 0x4cc2c | **named** cis_data_path_evt |
| 0x5ce68 | 0x0220 | 0x57fe0 | **named** big_terminate_evt |
| 0x5ce70 | 0x0221 | 0x4b7ac | **named** iso_rx_pkt_dispatch |
| 0x5ce78 | 0x0222 | 0x58062 | **named** iso_evt_process |
| 0x5ce80 | 0x0235 | 0x4b824 | **named** big_evt_terminate |
| 0x5ce88 | 0x0236 | 0x58160 | **named** iso_period_tick |
| 0x5ce90 | 0x1105 | 0x4ac1c | **named** sys_msg_dispatcher |
| 0x5ce98 | 0x2061 | 0x5798a | **named** le_iso_read_params |
| 0x5cea0 | 0x2062 | 0x4bfe4 | **named** le_set_cig_params_sys |
| 0x5cea8 | 0x2063 | 0x4c398 | **named** le_set_cig_params_test |
| 0x5ceb0 | 0x2064 | 0x4c7cc | **named** le_create_cis_sys |
| 0x5ceb8 | 0x2065 | 0x58266 | **named** le_remove_cig |
| 0x5cec0 | 0x2066 | 0x4cac8 | **named** le_accept_cis_request_sys |
| 0x5cec8 | 0x2067 | 0x4cb28 | **named** le_reject_cis_request_sys |
| 0x5ced0 | 0x0406 | 0x4c96c | **named** cis_connected_evt |
| 0x5ced8 | 0x1405 | 0x4ca78 | **named** cis_read_info |
| 0x5cee0 | 0xFC16 | 0x4cc9c | **named** vendor_cmd_fc16_read |
| 0x5cee8 | 0x2068 | 0x4b6bc | **named** le_create_big |
| 0x5cef0 | 0x2069 | 0x4b1e0 | **named** le_setup_big |
| 0x5cef8 | 0x206B | 0x57d64 | **named** le_big_sync_create |
| 0x5cf00 | 0x206C | 0x57f6a | **named** radio_system_request_handler |
| 0x5cf08 | 0x206A | 0x57e92 | **named** le_terminate_big |
| 0x5cf10 | 0x2060 | 0x579c6 | **named** le_iso_cmd_2060_stub |
| 0x5cf18 | 0x206E | 0x579f4 | **named** le_big_terminate_sync |
| 0x5cf20 | 0x206F | 0x57a90 | **named** le_request_peer_sca |
| 0x5cf28 | 0x2070 | 0x57b1a | **named** le_iso_cmd_2070_unsupported |
| 0x5cf30 | 0x2071 | 0x57b3c | **named** le_iso_cmd_2071_unsupported |
| 0x5cf38 | 0x2072 | 0x57b5e | **named** le_iso_cmd_2072_unsupported |
| 0x5cf40 | 0x2073 | 0x57b80 | **named** le_iso_cmd_2073_unsupported |
| 0x5cf48 | 0x2075 | 0x5790a | **named** le_iso_cmd_2075_read_conn_info |
| 0x5cf50 | 0xFC57 | 0x4abe4 | **named** vendor_cmd_fc57_set_param |

All 33 entries are now named. Ghidra auto-label `hci_cmd_handler_table3` at
0x5cee0 lands on the 0xFC16 vendor entry (mid-table), not a base.

**Opcode notes.** The 0x2060–0x206F range does NOT follow the Bluetooth
spec opcode numbering (this is a vendor/system-request table, not the HCI
command table). In particular 0x206C is the **vendor IPC system-request**
handler, not the spec's LE Terminate BIG. The 0x206A/0x206E split
(le_terminate_big vs le_big_terminate_sync) and the 0x2068/0x2069/0x206B
triple (le_create_big / le_setup_big / le_big_sync_create) are the
controller's own command surface. Newly decoded family: 0x2061–0x2067
implements the CIG/CIS lifecycle (read params, set CIG, set CIG test,
create CIS, remove CIG, accept/reject CIS request) plus 0x021E/0x021F/
0x0406 CIS event notifications, 0x0220/0x0235/0x0236 BIG event
notifications, 0x0221 ISO RX dispatch and 0x1105 the sys_msg dispatcher.

## 2b. Host-facing HCI command table (0x5bca8, 89 × 8 bytes)

**This is the table the M55 Cordio host's HCI commands actually go through**
— `hci_cmd_handler` @ 0x20f74 linearly scans it (i=0..0x58), comparing the
u16 at offset 0 against the incoming opcode and tail-calling the u32 at
offset 4 (Thumb `addr|1`). 89 entries × 8 bytes = 0x2c8 bytes, spanning
0x5bca8..0x5bf6f. Decoded 2026-08-07 from raw bytes.

**Critical correction to the mission brief:** this host table does NOT use
Core-Spec LE opcodes for the ISO section. It uses the controller's own
numbering: LE Set CIG Parameters = **0x204B** (spec 0x2062), LE Create CIS =
**0x204D** (spec 0x2064). The spec-numbered 0x206x opcodes appear only in the
0x5ce50 ISO/system table (section 2), which is a *different* dispatch path.
The host table mixes standard LE opcodes for legacy commands (0x2001–0x2014
match spec exactly) with vendor-remapped codes for ext-adv/ISO/CTE.

| Entry | Opcode | Handler | Spec command (evidence) |
|---|---|---|---|
| 0 | 0x2039 | le_set_periodic_adv_enable+0x40 @0x22dfc | LE Set Ext Adv Enable (shared-body entry) |
| 1 | 0x2036 | le_set_ext_adv_params @0x54c3e | LE Set Extended Advertising Parameters |
| 2 | 0x207F | le_set_ext_adv_enable @0x21b00 | LE Set Ext Adv Enable (full handler) |
| 3 | 0x2037 | le_set_ext_adv_data @0x21e58 | LE Set Extended Advertising Data |
| 4 | 0x2001 | le_set_event_mask @0x54c08 | LE Set Event Mask |
| 5 | 0x2002 | le_read_buffer_size @0x549f2 | LE Read Buffer Size (returns 0xfb, 8) |
| 6 | 0x2003 | le_read_local_supported_features @0x54bde | LE Read Local Supported Features |
| 7 | 0x2005 | le_set_random_address @0x20f10 | LE Set Random Address |
| 8 | 0x2006 | le_set_adv_params @0x214ec | LE Set Advertising Parameters |
| 9 | 0x2008 | le_set_adv_data @0x21654 | LE Set Advertising Data |
| 10 | 0x200A | le_set_adv_enable @0x21844 | LE Set Advertise Enable |
| 11 | 0x2009 | le_set_scan_rsp_data @0x2174c | LE Set Scan Response Data |
| 12 | 0x2007 | le_read_adv_chan_tx_power @0x214ac | LE Read Advertising Channel TX Power |
| 13 | 0x2035 | le_set_adv_set_random_addr @0x21dcc | LE Set Advertising Set Random Address |
| 14 | 0x2038 | le_set_ext_scan_rsp_data @0x220ec | LE Set Extended Scan Response Data |
| 15 | 0x203A | le_read_max_adv_data_len @0x22e90 | LE Read Maximum Advertising Data Length |
| 16 | 0x203B | le_read_num_supported_adv_sets @0x22ec8 | LE Read Number of Supported Adv Sets |
| 17 | 0x203C | le_remove_adv_set @0x237a0 | LE Remove Advertising Set |
| 18 | 0x203D | le_clear_adv_sets @0x23800 | LE Clear Advertising Sets |
| 19 | 0x203E | le_ext_create_conn @0x54cc0 | LE Ext Create Conn (0xe-record wrapper) |
| 20 | 0x203F | le_set_periodic_adv_data @0x22978 | LE Set Periodic Advertising Data |
| 21 | 0x2040 | le_set_periodic_adv_enable @0x22cfc | LE Set Periodic Advertising Enable |
| 22 | 0x2051 | le_create_bis @0x22f24 | **LE Create BIG/BIS** (controller opcode) |
| 23 | 0x2052 | le_setup_iso_data_path @0x22fd4 | **LE Setup ISO Data Path** (controller opcode) |
| 24 | 0x207C | le_set_conn_phy @0x230dc | LE Set PHY (per-conn) |
| 25 | 0x200B | le_set_scan_params @0x23c24 | LE Set Scan Parameters |
| 26 | 0x200C | le_set_scan_enable @0x23d44 | LE Set Scan Enable |
| 27 | 0x2041 | le_set_ext_scan_params @0x23efc | LE Set Extended Scan Parameters |
| 28 | 0x2042 | le_set_ext_scan_enable @0x24020 | LE Set Extended Scan Enable |
| 29 | 0x2044 | le_periodic_adv_create_sync @0x24264 | LE Periodic Advertising Create Sync |
| 30 | 0x2045 | le_periodic_adv_create_sync_cancel @0x24324 | LE Periodic Adv Create Sync Cancel |
| 31 | 0x2046 | le_periodic_adv_terminate_sync @0x24398 | LE Periodic Adv Terminate Sync |
| 32 | 0x2047 | le_add_device_to_periodic_adv_list @0x243f4 | LE Add Device to Periodic Adv List |
| 33 | 0x2048 | le_remove_device_from_periodic_adv_list @0x244cc | LE Remove Device from Periodic Adv List |
| 34 | 0x2049 | le_clear_periodic_adv_list @0x24570 | LE Clear Periodic Adv List |
| 35 | 0x204A | le_read_iso_tx_sync @0x245d8 | **LE Read ISO TX Sync** (controller opcode) |
| 36 | 0x2059 | le_read_iso_link_quality @0x24704 | **LE Read ISO Link Quality** (controller opcode) |
| 37 | 0x2053 | le_remove_iso_data_path @0x24610 | **LE Remove ISO Data Path** (controller opcode) |
| 38 | 0x200D | le_create_connection @0x25ce4 | LE Create Connection |
| 39 | 0x200E | le_create_connection_cancel @0x263bc | LE Create Connection Cancel |
| 40 | 0x2043 | le_ext_create_conn_v2 @0x2634c | LE Extended Create Connection (0x3c record) |
| 41 | 0x2014 | le_set_host_chan_classification @0x20e7c | LE Set Host Channel Classification |
| 42 | 0x200F | le_read_white_list_size @0x549d2 | LE Read White List Size (returns 8) |
| 43 | 0x2010 | le_clear_white_list @0x20d84 | LE Clear White List |
| 44 | 0x2011 | le_add_device_to_white_list @0x20dd8 | LE Add Device to White List |
| 45 | 0x2012 | le_remove_device_from_white_list @0x20d18 | LE Remove Device from White List |
| 46 | 0x202A | le_read_resolving_list_size @0x549b2 | LE Read Resolving List Size (returns 3) |
| 47 | 0x2027 | le_add_device_to_resolving_list @0x20bdc | LE Add Device to Resolving List |
| 48 | 0x2028 | le_remove_device_from_resolving_list @0x20b88 | LE Remove Device from Resolving List |
| 49 | 0x2029 | le_clear_resolving_list @0x20b50 | LE Clear Resolving List |
| 50 | 0x202E | le_enhanced_rx_test @0x20b00 | LE Enhanced Receiver Test |
| 51 | 0x202D | le_set_phy @0x20928 | LE Set PHY (LE-only mode flag) |
| 52 | 0x202B | le_read_phy @0x54b8a | LE Read PHY |
| 53 | 0x202C | le_set_default_phy @0x54b3c | LE Set Default PHY |
| 54 | 0x2017 | le_encrypt @0x20ae4 | LE Encrypt |
| 55 | 0x2018 | le_rand @0x54ab8 | LE Rand |
| 56 | 0x201C | le_read_supported_states @0x2071c | LE Read Supported States |
| 57 | 0x204B | le_set_cig_params @0x20a80 | **LE Set CIG Parameters** (controller opcode; spec 0x2062) |
| 58 | 0x204C | le_read_rf_path_compensation @0x54a8a | LE Read RF Path Compensation |
| 59 | 0x204D | le_create_cis @0x54a3e | **LE Create CIS** (controller opcode; spec 0x2064) |
| 60 | 0x204E | le_set_privacy_mode @0x20a34 | LE Set Privacy Mode |
| 61 | 0x205F | le_set_host_feature @0x209e4 | LE Set Host Feature |
| 62 | 0x2058 | le_read_fixed_iso_params_2058 @0x54984 | Read fixed {7,4,12,20} params (TODO) |
| 63 | 0x2023 | le_read_random_address @0x206ec | LE Read Random Address |
| 64 | 0x2024 | le_write_rf_path_compensation @0x208e8 | LE Write RF Path Compensation |
| 65 | 0x202F | le_read_max_data_length @0x5495a | LE Read Maximum Data Length |
| 66 | 0x201D | le_accept_cis_request @0x54d4c | **LE Accept CIS Request** (controller opcode) |
| 67 | 0x201E | le_reject_cis_request @0x2683c | **LE Reject CIS Request** (controller opcode) |
| 68 | 0x2033 | le_accept_cis_request @0x54d4c | Accept CIS (alias opcode) |
| 69 | 0x2034 | le_reject_cis_request @0x2683c | Reject CIS (alias opcode) |
| 70 | 0x204F | le_accept_cis_request @0x54d4c | Accept CIS (alias opcode) |
| 71 | 0x2050 | le_reject_cis_request @0x2683c | Reject CIS (alias opcode) |
| 72 | 0x207B | le_reject_cis_request @0x2683c | Reject CIS (alias opcode) |
| 73 | 0x201F | le_test_end @0x54e74 | LE Test End |
| 74 | 0x2025 | le_read_local_p256_pub_key @0x209b0 | LE Read Local P-256 Public Key |
| 75 | 0x2026 | le_generate_dhkey @0x54a2c | LE Generate DHKey |
| 76 | 0x205E | le_set_transmit_power_reporting_enable @0x54a18 | LE Set Transmit Power Reporting Enable |
| 77 | 0x2031 | le_set_default_phy_v2 @0x2088c | LE Set Default PHY (v2, phy-mask form) |
| 78 | 0x205D | le_set_periodic_adv_receive_enable @0x20828 | LE Set Periodic Adv Receive Enable |
| 79 | 0x207D | le_set_connless_cte_params @0x207c0 | LE Set Connectionless CTE Params |
| 80 | 0x2074 | le_set_chan_classification_bit @0x2074c | LE Channel Classification bit set |
| 81 | 0x2082 | le_iso_tx_packet_submit @0x22b60 | **ISO TX data packet** (controller opcode) |
| 82 | 0x2083 | le_iso_tx_test @0x2474c | **ISO TX test** (controller opcode) |
| 83 | 0x2084 | le_iso_rx_test @0x247c8 | **ISO RX test** (controller opcode) |
| 84 | 0x2085 | le_ext_create_conn_build @0x25f8c | Ext Create Conn core builder |
| 85 | 0x2086 | le_ext_create_conn_record_build @0x22800 | Ext Create Conn record builder |
| 86 | 0xFC74 | vendor_cmd_fc74 @0x206d0 | Vendor HCI 0xFC74 (crypto via 0x47298) |
| 87 | 0xFC77 | vendor_cmd_fc77_set_flag @0x26930 | Vendor HCI 0xFC77 (set +0x394 flag) |
| 88 | 0xFC1A | vendor_cmd_fc1a_set_tx_power @0x2e164 | Vendor HCI 0xFC1A (ll_conn_tx_power_set) |

**Corrections from the mission brief:**
- 0x204B / 0x204D are the **host** table opcodes for Set CIG / Create CIS;
  0x2062 / 0x2064 are the **ISO/system** table opcodes (different dispatch).
- 0x2068 / 0x206B / 0x206E live in the 0x5ce50 ISO/system table (le_create_big /
  le_big_sync_create / le_big_terminate_sync), NOT in the host table.
- The host table's BIG/ISO surface: 0x2051 (create BIS), 0x2052 (setup ISO
  data path), 0x2053 (remove ISO data path), 0x204A (read ISO TX sync),
  0x2059 (read ISO link quality), 0x2082–0x2084 (ISO TX/RX data/test),
  0x204B/0x204D + accept/reject aliases (0x201D/0x201E/0x2033/0x2034/
  0x204F/0x2050/0x207B).
- `le_rand` was previously misnamed: 0x20d18 is LE Remove Device from White
  List; the real LE Rand is 0x54ab8.

---

## 2c. BR/EDR HCI command groups (descriptor table at 0x5acf8, 8 × 8 bytes) — new 2026-08-09

The `hci_group_binary_search` function (`FUN_0001fac4`, 0x1fac4) dispatches
standard HCI commands (message types 0x1100/0x1101) over 8 command groups.
The descriptor table at `0x5acf8` has 8 × 8-byte entries: `{u16 entry_count,
u16 pad, u32 table_ptr}`. OGF mapping: OGF 1→index 0, OGF 2→1, …, OGF 6→5,
OGF 0x3F (vendor)→6, OGF 7 (LE)→returns 0 (LE uses the separate host table
at 0x5bca8 via path 2).

| Index | OGF | Table address | Entries | Description |
|---|---|---|---|---|
| 0 | 1 (Link Control) | `0x5ba34` | 38 | BR/EDR link control: Inquiry, Create Connection, Disconnect, Accept/Reject Connection, Link Key, PIN Code, Remote Name, SCO/eSCO, SSP |
| 1 | 2 (Link Policy) | `0x5b9b0` | 11 | Hold/Sniff/Park Mode, QoS, Role Discovery/Switch |
| 2 | 3 (Controller & Baseband) | `0x5b5d8` | 82 | Set Event Mask, Reset, Scan Enable, Page Scan, Class of Device, Auth, Encrypt, Host Buffer Size, AFH, LE Host Support |
| 3 | 4 (Informational) | `0x5b584` | 11 | Read Local Supported Commands/Features/Extended Features, Buffer Size, BD_ADDR, Data Block Size, Supported Codecs |
| 4 | 5 (Status) | `0x5b4f4` | 8 | Read Failed Contact Counter, Link Quality, RSSI, AFH Channel Map, Clock |
| 5 | 6 (Testing) | `0x5b4b8` | 5 | Read/Write Loopback Mode, Enable Device Under Test |
| 6 | 0x3F (Vendor) | `0x5ad38` | 29 | Vendor-specific: 0xFC0B, 0xFC13–0xFC17, 0xFC1A, 0xFC45, 0xFC50, 0xFC57, 0xFC70–0xFC77, 0xFC80–0xFC88, 0xFCE0 |
| 7 | 7 (LE) | `0x5ae94` | 131 | LE commands — **unused by this dispatcher** (returns 0); LE handled via host table at 0x5bca8 |

Entry format per group table: 12 bytes `{u16 opcode, u8 flags, u8 param_size,
u32 handler_ptr, u32 helper_or_0}`. The `flags` byte upper nibble encodes
dispatch attributes (bit 4 = async, bit 5 = needs response). Handler pointers
are Thumb addresses (some with bit 0 set).

**Key BR/EDR Link Control OCFs decoded (group 0, table at 0x5ba34):**

| OCF | Opcode | HCI command | param_size | Handler |
|---|---|---|---|---|
| 0x001 | 0x0401 | Inquiry | 5 | 0x05dc76 |
| 0x002 | 0x0402 | Inquiry Cancel | 0 | 0x05d55a |
| 0x005 | 0x0405 | Create Connection | 13 | 0x05de3c |
| 0x006 | 0x0406 | Disconnect | 3 | 0x05de86 |
| 0x009 | 0x0409 | Accept Connection Request | 7 | 0x05dcd2 |
| 0x00A | 0x040A | Reject Connection Request | 7 | 0x05dcd2 |
| 0x00B | 0x040B | Link Key Request Reply | 22 | 0x05dd0b |
| 0x00D | 0x040D | PIN Code Request Reply | 23 | 0x05dd81 |
| 0x013 | 0x0413 | Remote Name Request | 3 | 0x05de86 |
| 0x01D | 0x041D | **Setup Synchronous Connection** (SCO) | 2 | 0x05dcab |
| 0x01F | 0x041F | Accept Synchronous Connection Request | 2 | 0x05dcab |
| 0x020 | 0x0420 | Reject Synchronous Connection Request | 2 | 0x05dcab |
| 0x028 | 0x0428 | User Confirmation Request Reply (SSP) | 17 | 0x05de49 |
| 0x030 | 0x0430 | Enhanced Setup Synchronous Connection | 38 | 0x05de5a |
| 0x03D | 0x043D | Triggered Clock Capture | 59 | 0x05de5e |
| 0x03E | 0x043E | Synchronous Connection Complete (event) | 63 | 0x05de73 |
| 0x045 | 0x0445 | Enhanced Setup Synchronous Connection v2 | 70 | 0x05de89 |

**Consequence:** The BTDM v1.4.0 controller firmware fully implements the
BR/EDR HCI command surface. Classic Bluetooth (inquiry, page, SCO/eSCO audio,
SSP pairing, role switch, AFH, sniff/hold/park) is present at the controller
level. The limitation is on the host side: the M55's Cordio stack is LE-only.
To use BR/EDR features (e.g. A2DP/HFP audio), a BR/EDR host stack would need
to be integrated alongside or instead of Cordio.

---

## 3. Handler semantics (documented so far)

### 3.1 le_big_sync_create — 0x57d64 (opcode 0x206B)
BIG/BIS record builder. Allocates a 0x1101 message, resolves BIG context
(3-slot), errors 0x12 if BIS count == 0 or any BIS index > 0x1E; per-BIS
nodes via FUN_0004af64 into the +0x3c table; record flags `|= 1 |
(encrypted<<2)` at +0x1a, fields +0x12/+0x10; copies the broadcast code for
encrypted BIGs. Helpers:
- `FUN_00057bf4` — BIG index→context resolver (shared with
  le_setup_big / le_terminate_big / radio_system_request_handler).
- `FUN_00057c96` — BIG record allocator (FUN_000204cc seed 6,
  FUN_0004aaf0 hook at +0x3c, sets +0x17).
- `FUN_0004af64` — BIS node allocator (global DAT_0004afe0 count at +0x16
  must be < 3; nodes stored in DAT_0004afe4 table of 6).

### 3.2 radio_system_request_handler — 0x57f6a (opcode 0x206C)
IPC system-request handler (e.g. `SET_RSS_OPMODE`). Body 0x57f6a..0x57fdf.
**Version note:** the earlier v1p3 documentation referenced 0x57fc2; in
v1.4.0 the entry is 0x57f6a and 0x57fc2 is mid-function (`movs r1,#0`), not
a function start.

### 3.3 le_terminate_big — 0x57e92 (opcode 0x206A)
Sends 0x1103/0x441b async notify; uses FUN_00023a34 when busy bit 3 set;
teardown via FUN_0003e698 / FUN_0004afe8 / FUN_0004ac4c. Statuses: 0x42 no
context, 0xc invalid.

### 3.4 le_big_terminate_sync — 0x579f4 (opcode 0x206E)
Synchronous terminate: FUN_00043e14 alloc; low-byte opcode path
FUN_0004d3a8 / FUN_0004b0d4; statuses 0x12 / 0x11 / 2.

### 3.5 le_request_peer_sca — 0x57a90 (opcode 0x206F)
Peer SCA request: FUN_0004d428 / FUN_0004b170 flag gating.

### 3.6 le_create_big — 0x4b6bc (opcode 0x2068), le_setup_big — 0x4b1e0 (opcode 0x2069)
BIG create / ISO data-path setup. Named in earlier sessions; le_setup_big
shares the FUN_00057bf4 context resolver.

### 3.7 Unsupported stubs (0x2070–0x2073)
`le_iso_cmd_2070_unsupported` (0x57b1a), `_2071_` (0x57b3c),
`_2072_` (0x57b5e), `_2073_` (0x57b80). All return status 0x11
(unsupported feature) in a 0x1100 message; 0x2070/0x2071 allocate 4 bytes,
0x2072/0x2073 allocate 0x10 bytes. Evidence: 0x2060–0x206F handled, the
next four opcodes explicitly unsupported — a deliberate command-surface cut.

### 3.8 le_iso_cmd_2060_stub — 0x579c6 (opcode 0x2060)
Builds a fixed 10-byte 0x1100 response `{status 0, u16 0xfb, u8 8, u16
0xfff, u8 5}`; no parameter validation — a vendor "read iso params"
placeholder.

### 3.9 le_iso_cmd_2075_read_conn_info — 0x5790a (opcode 0x2075)
Connection info query. 0x20-byte 0x1100 response. Opcode < 0x200 with
low<6 → FUN_0004d494 reads 8 dwords (BD addr etc.) via DAT_0003c688;
opcode ≥ 0x200 with low<6 → FUN_0004bb58 reads 2 fields via
FUN_0003e8d8; else status 2. Echoes opcode at +2.

### 3.10 Vendor commands
- `vendor_cmd_fc16_read` — 0x4cc9c (opcode 0xFC16): dispatches through
  per-index table DAT_0004ccd8, calls FUN_0003c708(index, param_1[2]);
  returns 4-byte {status, echo}.
- `vendor_cmd_fc57_set_param` — 0x4abe4 (opcode 0xFC57): gate on
  DAT_0004ac18+0x16 == 0 (slot free); stores uint at DAT_0004ac18+0xc
  (min 0x96). Statuses 0x12 / 0xc / 0.

### 3.11 CIG/CIS system handlers (ISO table 0x2061–0x2067 + events) — new 2026-08-07

Decoded this session; all renamed, plated, tagged `iso`/`hci`:

- `le_set_cig_params_sys` — 0x4bfe4 (opcode 0x2062): validates CIG_ID/
  SDU intervals/packing, big_ctx_alloc(0,0x3c,&ctx), per-CIS records via
  iso_cis_ctx_alloc + list_append, iso_evt_time_calc timing, echoes CIS
  handles +0x100. Statuses 0x12/0xc/9/0x11. Mirror of the host-table
  le_set_cig_params @0x20a80 (0x204B).
- `le_set_cig_params_test` — 0x4c398 (opcode 0x2063): test variant with
  SDU interval modulo check (0x4e2 units), same record building. Statuses
  0x12/0x11/0xc/9.
- `le_create_cis_sys` — 0x4c7cc (opcode 0x2064): chan_bitmap_test(0x20)
  gate, per-CIS {ACL handle, CIS_ID} validation, FUN_0004abb0 slot resolve,
  iso_evt_time_calc, stores CIS list at DAT_0004c964, FUN_0004be48 kick.
  Mirror of host le_create_cis @0x54a3e (0x204D).
- `le_remove_cig` — 0x58266 (opcode 0x2065): iso_ctx_find by CIG_ID, tears
  down every BIS record via big_record_teardown loop.
- `le_accept_cis_request_sys` — 0x4cac8 (opcode 0x2066): CIS state 1 →
  FUN_000555ac(cis_id,0), state 2.
- `le_reject_cis_request_sys` — 0x4cb28 (opcode 0x2067): state 1 →
  FUN_000555ac(cis_id, reason default 0x44), big_record_teardown.
- `le_iso_read_params` — 0x5798a (opcode 0x2061): 0x10-byte 0x1100
  response, FUN_0003a450(handle) fills 3 dwords.
- `cis_established_evt` — 0x4cb98 (opcode 0x021E): per-CIS teardown after
  establish: FUN_00042d28 radio cleanup, conn_start_helper(0x3d),
  FUN_00058240, big_record_teardown if flagged.
- `cis_data_path_evt` — 0x4cc2c (opcode 0x021F): FUN_0004bcf0 data-path
  setup, state 0x33 = (param_2[1]==0)<<2, teardown on completion.
- `cis_connected_evt` — 0x4c96c (opcode 0x0406): state 2/5 →
  FUN_0003c41c chan setup + conn_chan_timing_check; state 4 → FUN_000555f4
  teardown, FUN_00058240, FUN_0004bcf0, mem_free.
- `cis_read_info` — 0x4ca78 (opcode 0x1405): 0x1100 opcode 0x1405, state
  == 4 → FUN_0003c68c(cis_id).
- `sys_msg_dispatcher` — 0x4ac1c (opcode 0x1105): second dispatch family;
  linear scan over DAT_0004ac48 (0x18 × 8-byte {opcode u16, handler|1})
  matching param_4, tail-call handler. Same pattern as hci_cmd_handler.

### 3.12 BIG event handlers (ISO table 0x0220/0x0235/0x0236, 0x0001) — new 2026-08-07

- `big_record_build` — 0x4b8b4 (opcode 0x0001): scans 3-slot ctx for
  matching channel, ll_timer_alloc(0x8c,2) BIG record, copies 0x50 params,
  validates SDU/PHY/timing via FUN_000547b2, FUN_00057ba2 kick; status via
  FUN_00057c20 + big_ctx_teardown. Broadcast audio path.
- `big_terminate_evt` — 0x57fe0 (opcode 0x0220): FUN_0004abb0 type-1 resolve,
  sends 0x1100/0x1103 notify (0x206C or 0x3e), big_ctx_teardown.
- `iso_rx_pkt_dispatch` — 0x4b7ac (opcode 0x0221): reads RX pkt from
  DAT_48010000+u16, format_string_v2, dispatch via per-slot vtable
  DAT_0004b820[i*0xc], slot_queue_append. Broadcast RX data path.
- `iso_evt_process` — 0x58062 (opcode 0x0222): +0x1a flags: bit5 clear +
  bit4 → conn_evt_counter_get + radio_tx_pkt_send; else mode 3 →
  conn_stop_irq_safe.
- `big_evt_terminate` — 0x4b824 (opcode 0x0235): FUN_00057c20 status;
  param_2[1]==0 → program conn slot (FUN_000204b8, slot_register_with_check),
  free record; else big_ctx_teardown.
- `iso_period_tick` — 0x58160 (opcode 0x0236): event counter != conn period
  counter → conn_period_tick.

---

## 4. Message types used by these handlers

| Type | Direction | Layout (payload base = msg base + 12) | Used by |
|---|---|---|---|
| 0x1100 | response | status byte @0, echoed opcode u16 @2; sizes 4/0x10/0x20 | stubs, 0x2075, vendor |
| 0x1101 | request/record | 1–2 bytes, record creation | le_big_sync_create |
| 0x1103 / 0x441b | async notify | — | le_terminate_big |
| 0x112 | BIG create sync | — | le_big_create_sync (0x2c308, LL-layer API) |

Allocator: `FUN_00056220` = `ll_timer_alloc(size+0xc)`; header u32
0xffffffff, u16 type @+4, u16 subtype @+6, u16 param @+2, u16 size @+10;
returns payload at base+12.

---

## 5. Slot / context idioms

- Slot tables are per-family arrays of 3 contexts (BIG / ISO / vendor).
- `FUN_0004abb0(index, type, &out)` is the shared 3-slot getter:
  index>2 → 0x12; slot[index] matches type (2 = any) → *out = slot, 0;
  else 0xc.
- Byte `+0x16` in slot headers is the **active/count gate** (e.g.
  DAT_0004afe0+0x16 < 3 for BIS nodes; DAT_0004ac18+0x16 == 0 gates the
  FC57 vendor set; decremented by teardown).
- Byte `+0x1a` holds mode flags (bit3 busy, bits0-1 mode {1,2}).

---

## 6. Remaining open items

- **0x5cf58 region** (immediately after the table): dump shows
  `{0x57d19, 0x5dec6, 8}, {0x57cd3, 0x5da2d, 4}, {0xa868, 0xa869, -1, -1,
  0x59bc4, 0x5cf90}` — possibly a second descriptor list of
  `{handler, table, count}` triples. TODO: interpret.
- **Table head layout** at 0x5ce40: `{u32 0, 0x5ce50, 0x3c6d07, u16 1,
  u16 9}` — the 0x3c6d07 field and the two u16s are not yet explained.
- **Group 7 overlap**: opcodes 0x2060–0x2075 also fall inside the
  `FUN_0001fac4` group-7 range (0x5ae94, 0x83 entries). Some group-7
  12-byte entries have a second pointer landing on DATA/strings
  (0x5d9ef / 0x5dc52 / 0x5d55a / 0x5d9ee), so group-7's entry format may
  differ from groups 0–6. Relationship to the 0x5ce50 table is unresolved.
- Host-table entries that still carry TODO-level names pending deeper
  decompile evidence: `le_read_fixed_iso_params_2058` (0x54984, returns
  fixed {7,4,12,20} — likely a Read-Buffer-Size-v2-style fixed-params
  response), `le_set_default_phy_v2` (0x2088c, phy-mask form vs the
  le_set_default_phy @0x54b3c), `le_set_periodic_adv_receive_enable`
  (0x20828). Re-examine if LE Audio bring-up needs their exact semantics.
- **Resolved 2026-08-07**: all 18 ISO/system table FUN_* handlers now named
  (see 3.11/3.12), and the host-facing 0x5bca8 table fully decoded (see 2b).

---

## 7.5 Xref-tier bulk documentation (3-xref slice, 2026-08-07)

Documented in the 3-xref tier pass (all renames have decompile + caller
evidence; every function got a plate comment and tags):

| Address | Name | Evidence |
|---|---|---|
| 0x44460 | table_slot_set | store param_2 into slot table DAT_00044474[param_1]+4 when param_1<0xb; returns 0/3 (scheduler) |
| 0x444f8 | mem_pool_alloc | IRQ-safe pool allocator over DAT_00044598 pool lists, size-class search + 3-bucket retry (scheduler) |
| 0x451c0 | radio_keystream_gen | whitening/cipher keystream: 2 block ops via 0x5653e → 2 bytes via 0x56596 (radio) |
| 0x4524c | radio_cipher_key_setup | programs cipher/whitening keys via mbox (0x360/0x364, 0x1ba/0x1bb/0x322/0x323/0x1d4+), 4×4 key matrix + readback (radio,init) |
| 0x458e0 | radio_calib_sequence | mbox calib writes 0xe83/0x360/0x3d6/0xe06/0xe40, results at 0x45050/54/5c/60; param_1!=0 write vs 0 read path (radio,init) |
| 0x43ea4 | ll_env_init | LL env init called from ll_init: registers dispatch slot 6→0x5c444 via 0x44800, handler slot 2, pool at 0x3c1998 (0x20c B, magic 0x55), runtime fn ptr 0x3c5ab0, then ll_env_registry_append (init,scheduler) |
| 0x44108 | ll_env_registry_append | appends env record via 0x44398, seeds fields, type 0x102 (init) |
| 0x516a0 | crypto_xor16 | XOR 16 bytes block mix (radio) |
| 0x518b4 | cmac_prf_compute | AES-CMAC PRF: extends input to 16 B, adds counter, aes_cmac_calc over key — LE key derivation family (radio) |
| 0x525c4 | adv_data_process_hdr80 | 20 B adv block + header (p&1)\|0x80 → adv_data_process; conn-create path (ble) |
| 0x525f2 | adv_data_process_hdr7e | same with header \|0x7e; adv/scan paths 0x6198/0x641c/0x111ec (ble) |
| 0x5286e | adv_evt_msg_send | sends 0x602 adv evt msg subtype 1/0x101 gated on cmd_enable_byte; called from adv_evt_notify (ble) |
| 0x52b1c | bit_count | SWAR popcount (scheduler) |
| 0x52b4e | conn_param_feature_check | feature-gated conn-param ranges; 0x1c/0x1e HCI errors; only caller hci_validate_conn_params (ble) |
| 0x52bde | phy_features_support_check | PHY/feature bit requirements (0x8/0x10/0x20/0x40/0x80/0x100/0x200); 0x1c/0x1e (ble) |
| 0x53020 | hci_cmd_complete_send | 0x1100 cmd-complete (7 B) status+payload+u16 tail; wrapper 0x5304c status 0xc (ble) |
| 0x53a06 | feature_flags_to_mode | maps feature flags→PHY/role mode 1/3/5 from bits 0x1a/0xd00/0xd000 (radio) |
| 0x53b12 | feature_mask_build | clears unsupported bits from feature bytes at p2+1..+5 (ble) |
| 0x54508 | trace_msg_fill_rev | byte-reversed trace fill for conn events, callers 0x5f2c/0x78e8 (console) |
| 0x5467c | ll_init_notify_send | 0x1102 init-done notify, type 0x10, 1 B; sole caller ll_init (init) |
| 0x5484e | record_create_send | 0x1101 record-create notify 1 B (ble) |
| 0x54fe8 | conn_evt_status_send | 0x1102 conn status: 6 B (status+u16 opcode+ok flag) or 0x30 B; caller 0x27cc0 (ble) |
| 0x55768 | slot_index_calc | wrapped slot index from hop params; used by 0x36120 radio evt desc (radio) |
| 0x55790 | struct_copy_22b | 22-byte struct copy (scheduler) |
| 0x5588c | scan_evt_timing_fill | per-slot timing entries at p2+idx*6+0x17/0x18 using p1+0x4a/0x65; callers 0x5590c, scan_evt_done (radio) |
| 0x55b88 | conn_evt_msg_send | conn evt msg 0x223 (3 B) or 0x220 (2 B) subtype 5 + p1+0xee/+0xf1; conn anchor/rx paths (ble) |
| 0x55bd6 | scan_rx_slot_program | programs scan RX window: 0x8000 to DAT_48010000+ch or scan_rx_data_build / bit clear; p3[1]=1 (radio) |
| 0x4f5cc | sched_evt_enqueue | scheduler event enqueue: push onto doubly-linked pending queue (head +0xb4 / tail +0xb8 of ctx), set flag bit 2; returns 1/2/err; callers 0x4f848, 0x58efe, 0x58f4c (scheduler) |
| 0x4fe78 | rtos_task_block | RTOS task block: raise base prio 0x20, clear flag bit1 at +0xd, insert into wait list (rtos_task_list_insert), schedule next runnable (scheduler) |
| 0x50a74 | slot_bitmap_alloc | slot bitmap allocator: LZCOUNT lowest free bit, set bit at +0xc, link into free list (head +0x10); callers 0x50c46/0x50c64/0x50cc4 (scheduler) |
| 0x50ff8 | atomic_store32 | atomic 32-bit store via exclusive-access loop (DMB + STREX retry) (scheduler) |
| 0x5168c | bytes_add16 | byte-wise ADD of 16 bytes: out[i]=a[i]+b[i] (radio) |
| 0x55f74 | list_unlink_node | linked-list unlink helper: pop head or splice param_2→param_3, fix tail pointer (scheduler) |
| 0x566f6 | p256_field_inv | P-256 modular inverse via binary-GCD bisection over 16-bit limbs using radio_keystream_gen as multiplier; 7 iterations (radio) |
| 0x56998 | radio_sleep_cfg_set | radio sleep config: OR param_1<<3\|param_1<<2 into regs 0x48000550 and 0x48000950 (radio) |
| 0x56b70 | random_seed_collect | pull 8 dwords from TRNG (0x59462) then run 0x4721c hash/expand; callers 0x27cc0, 0x4ae80 (radio) |
| 0x56ba2 | xor_bytes_n | XOR n bytes (char count): out[i]=a[i]^b[i] (radio) |
| 0x56cae | bitmap_test_bit | test bit 0..191 in 6-word bitmap at param_1+4 (radio) |
| 0x56ede | copy_24b | copy 24 bytes (6 dwords) into param_1-4; P-256 limb copy (radio) |
| 0x56f8a | bigint_word_count | bigint significant-word count over 5 dwords, returns index+1 (radio) |
| 0x575dc | bigint_add9 | bigint add 9 words (288-bit) with carry; stores length at out+0x24 (radio) |
| 0x57720 | bigint_add_signed | bigint signed add/sub handling sign words [9]/[10], calls 0x57666 (sub)/0x576b6 (add); in-place (radio) |
| 0x5820a | iso_slot_radio_cfg | ISO slot radio config per index 0/1 via 0x3a3c8 table at (param_1+(param_2+8)*4); cleanup 0x3c490; from big_bis_slot_build + 0x4d3a8 (radio,ble) |
| 0x58546 | table_entry_get | return *(*(ctx+0x1c)+idx*0x10+8); RTOS scheduler table read (scheduler) |
| 0x58618 | rtos_task_wake_check | RTOS task wake check: state at *param_1+0x10 (bit 0x20000000)/+0x18, invoke cb param_1[5] when condition met; clears +0x2a (scheduler) |
| 0x586ae | refcount_dec | refcount decrement; at 0 invoke cb at +0x30 or clear +0x20 (scheduler) |
| 0x58d8c | rtos_priority_change | RTOS priority change: IRQ-lock, reinsert task into ready queue DAT_0004fc88 sorted by new prio, update current-task ptr (scheduler) |
| 0x58ef0 | wait_queue_pop_wake | pop first queued element from list head at param_1+0xbc (0x5919c), remove + clear timer (0x59254), reinsert as runnable (scheduler) |
| 0x58fec | in_exception_ctx | true when running in exception/ISR context (current exception number & 0x1f != 0) (scheduler) |
| 0x59226 | time_remaining_calc | time remaining to deadline (64-bit subtract via 0x50184), clamped 0/0x7fffffff/delta (timer) |
| 0x59492 | memcmp_n | memcmp over param_3 bytes with early NUL exit (radio) |
| 0x594b6 | strncpy_terminated | strncpy with guaranteed NUL termination + memset remainder (radio) |

Note: the 3-xref search returned 86 total; the first 45 were done in the
previous session (tier batches 1–6). This slice covers offsets 45+ (20
renamed here) plus the earlier 5-rename slice (0x44460/0x444f8/0x451c0/
0x4524c/0x458e0) and the ll_env_init pair — 27 names this session. Two
search hits were data, not functions: 0x43ea0 (DAT_00043ea0 global read by
FUN_00043e94) and 0x45244 (pointer table read by radio_keystream_gen).

Second 25-name slice (0x4f5cc–0x594b6, all renamed + plated + tagged):
mostly RTOS scheduler primitives (task block, priority change, ready-queue
insert, wait-queue pop/wake, refcount) plus P-256/bigint crypto helpers
(field inverse via binary GCD, 9-word add, signed add, 24-byte copy, word
count) and small radio/misc utils (radio sleep cfg, bitmap test, atomic
store, memcmp/strncpy). 45/86 of the 3-xref tier now documented.

The 3-xref tier is now fully exhausted (86/86 documented across the
previous and current sessions).

---

## 7.6 Xref-tier bulk documentation (4-xref tier, 2026-08-07)

All 51 undocumented 4-xref functions documented (renamed + plate + tagged)
across two batches:

| Address | Name | Evidence |
|---|---|---|
| 0x00e78 | flag_inv_get | returns *DAT_00000e84 ^ 1 (radio) |
| 0x01d64 | state_bit_set | set/clear bit0/1 of DAT_00001d9c+0x18; returns 0/6 (radio) |
| 0x02bb8 | bitmap_bit_clear | clears bit (param_1-1) of byte at DAT_00002bd4+0x4c (radio) |
| 0x030f8 | status_byte_get | returns status byte at DAT_00003100+0x61 (radio) |
| 0x06f94 | conn_state_active_check | *(short*)(conn_ctx+0x48)==0x101 (ble) |
| 0x086a4 | ctrl_buf_init | alloc 0x3c B, store DAT_000086c8+4, dispatch 0x44830(p,2) (init) |
| 0x09164 | evt_timing_calc | ll_time_get+0x42d34+0x182ec → adv/conn timing; feeds ll_channel_sel (timer,radio) |
| 0x14288 | radio_desc_init | 0xffff/0x7fff sentinels + hop/offset into desc table at ctx+0xb4; busy bit 0x4000 (radio) |
| 0x14338 | conn_setup_init | init LE conn ctx, ch_occupancy_set(0,p,0,1), radio regs (ble,radio,init) |
| 0x1eec4 | msg_type_dispatch | 0xffffffxx → 6-entry jumptable DAT_0001eefc; else format_string/4 (scheduler) |
| 0x20014 | retry_timeout_kick | set timeout +0x2b0 = *(ushort)(+0x2fc)*1000, call retry_timer_ctx_create, bump +0x2fe (timer) |
| 0x20474 | copy_global_8b | copy 2 dwords from DAT_00020480 (radio) |
| 0x20508 | slot_free_clear | clear +0xcc of slot p*0x4c+DAT_00020518; companion to ctx_slot_find_free (radio) |
| 0x26cb0 | conn_timing_calc | *(short)(+0x14)*(*(short)(+0x10)+1) + 0x389b8 + 8 (timer,radio) |
| 0x26d60 | dispatch_ctx_word_set | store p3 into conn_ctx[p2], wake 0x44830 with enable bit (scheduler) |
| 0x26e8c | conn_activity_sm | activity states 0..3, start/stop via ll_conn_supervision_timer_start (ble) |
| 0x2c420 | conn_evt_schedule_update | anchor+window calc, interval negotiation, BIG/BIS slot build path (ble,radio,timer) |
| 0x2e3c8 | retry_timer_ctx_create | alloc 0x48 B retry ctx, timeout 5000, retries 5, ll_timer_schedule (timer) |
| 0x2ebe4 | rand_table_pick | TRNG % table-size → pseudo-random table byte (radio) |
| 0x2ed04 | conn_ctx_teardown | queue remove x2, radio reg cleanup, 0x207 msg, mem_free, clear slot (ble,radio) |
| 0x3131c | radio_desc_flush | if *(short)(p*0x30+0x484+DAT_00031334)!=0 radio_reg_write32 (radio) |
| 0x31368 | adv_data_publish | copy ctx+0x56 → DAT_000313b0, 0x4bc marker, len (ble,radio) |
| 0x327f4 | phy_chan_decision | hw_slot table DAT_00032878 + radio byte 0x48010002 → PHY mode (radio) |
| 0x34b48 | conn_evt_schedule_loop | multi-slot conn events: anchors +0x58/+0x74, window 0x556a4, PHY 0x547b2, ll_timer_schedule loop (ble,radio,timer) |
| 0x374b8 | scan_win_clamp | clamp +0xc4 event-count from +0xb8*+0x5c vs +0xbc, 500000/DAT_00037514 (timer,radio) |
| 0x38920 | irq_safe_timing_set | if ctx+0xb8>p2*4 and PHY==3 call 0x37378(p,PHY,p2<<2,3); 0/0xc (radio) |
| 0x38968 | irq_safe_phy_set | PHY/interval setter with table DAT_000389b4 compare; 0/0xc (radio) |
| 0x39e00 | slot_table_release | mem_free(DAT_00039e1c[p2*6+p1]) and clear (radio) |
| 0x3dd60 | conn_stop_irq_safe | IRQ-safe conn stop: +0xf1 reason, +0xe6|=0x20, refcount_dec(0xc), queue remove x2, timer dequeue, conn_evt_msg_send (ble,radio) |
| 0x3e91c | adv_data_publish_v2 | variant: copy ctx+0x96 → DAT_0003e964, 0x4bc marker (ble,radio) |
| 0x42348 | timer_queue_adjust | compute due delta vs DAT_000423f8, queue insert 0x46b74/hw_timer_kick, +5=1 near-miss (timer) |
| 0x428f8 | timer_queue_dispatch | pop due timers from DAT_000429d8, cb +0x30, re-queue +3 list, then adjust (timer) |
| 0x44158 | notify_dispatch_call | 0x55ece(+0x1c), store +0x24/+0x28, vtable call via *(p+4) (scheduler) |
| 0x46e0c | retry_backoff_pair | two retry_backoff_tick with table byte*2 and +1 (timer) |
| 0x47954 | bigint_field_op | ECC field op: zero-check, 0x56cf4/0x56cd0/0x5708e; returns 0/1 (radio) |
| 0x48668 | p256_field_reduce | bigint_add9 + mod helpers 0x57666/0x576b6 vs DAT_000486b0 (radio) |
| 0x486b4 | p256_field_mod_div | sign word +10, two's-complement via bigint_add_signed, vs DAT_00048788 (radio) |
| 0x4aaf0 | big_ctx_alloc | 3-slot BIG ctx alloc via ll_timer_alloc, tag+slot idx; 0/0xd (ble) |
| 0x4bb98 | big_ctx_find | scan 6 records matching +0x2e/+4/+5 (ble) |
| 0x4d71c | lp_wake_timing | sleep/wake decision via 0x1c94 vs DAT_0004d78c, 0x1d34/0x1cb4 (timer,radio) |
| 0x50194 | tick_read_irq_safe | IRQ-safe current tick read *DAT_0004d7b4 (timer) |
| 0x503c0 | tick_read_64 | 64-bit tick CONCAT44(DAT_000503ec[1]+carry, tick+[0]) (timer) |
| 0x51284 | atomic_read32 | double DMB + read (scheduler) |
| 0x516b4 | crypto_blend16 | 16-byte mix: byte0 XOR, bytes1-3 ADD per lane (radio) |
| 0x55fce | list_push_node | list push helper with head/empty handling (scheduler) |
| 0x56a78 | hw_timer_kick | regs 0x48000020=8, 0x48000018|=8, 0x48000000|=0x8000000 (timer,radio) |
| 0x56b6a | timer_list_enqueue | append +0x40 list DAT_00046bcc, arm 0x46904 if was empty (timer) |
| 0x56c4a | bigint_bit_length | highest set bit across 6 dwords (radio) |
| 0x56fa4 | bigint_sub6 | 6-word subtract with borrow (radio) |
| 0x57bf4 | big_handle_to_ctx | shared BIG handle→ctx: iterate 3 slots match +0x16; used by le_setup_big/le_terminate_big/radio_system_request_handler/le_big_sync_create (ble) |
| 0x58192 | iso_ctx_find | iterate 3 slots match +0x36/+0x37/+0x34 (ble) |

Note: the 4-xref tier (51 total) is now fully exhausted. Key discoveries:
big_handle_to_ctx (0x57bf4) is the shared BIG handle resolver used by the
LE Audio BIG lifecycle HCI handlers — direct evidence of the BIG/broadcast
audio path. hw_timer_kick (0x56a78) + timer_queue_adjust/dispatch
(0x42348/0x428f8) complete the ll_timer run-queue picture. conn_evt_schedule_
update/loop (0x2c420/0x34b48) anchor the connection event scheduling engine
that the ISO/BIG slots hook into.

---

## 7.7 Xref-tier bulk documentation (5-xref tier, 2026-08-07)

All 36 undocumented 5-xref functions documented (renamed + plate + tagged):

| Address | Name | Evidence |
|---|---|---|
| 0x01af4 | flags_hi_get | bitfield getter: (*DAT_00001b00 & 0x3ffff) >> 0x10 (radio) |
| 0x01da0 | shared_arr_read_irq_safe | IRQ-safe copy dwords from DAT_00001de8; 0/6/7 (scheduler) |
| 0x06b60 | conn_evt_state_step | state step: set +0x37, clear +0xca, adv_data_process, ll_timer_start(0x603), dispatch 0x44830 (ble,radio) |
| 0x07834 | conn_evt_processor | alloc 0x1102 msgs, supervision timeout, 0x44830 dispatch per-state masks (ble,radio,timer) |
| 0x08094 | adv_scan_data_process | build scan-response/adv payload via adv_data_process → 0x542c (ble) |
| 0x08250 | adv_evt_send | alloc 0x1102, fill addr/chan/type, post via 0x1e624 (ble) |
| 0x15374 | radio_slot_drift_monitor | loop hw_slot_check_4/alloc_4, RSSI/timing drift +0xb6/+0xb8/+0xb9, emit 0x62a/0x62b/0x62c (radio) |
| 0x1fe44 | slot_queue_append | IRQ-safe append index ((p1-0x621)/0x104 & 0xff)+1, 8-byte stride (scheduler) |
| 0x1ff6c | adv_slot_scan | scan 8 timer/adv slots, match +0x266 + flag +0x267, compare 0x56082 (ble,timer) |
| 0x27250 | conn_err_trace_post | opcode 0x11/0xd trace packet via trace_msg_post (ble,console) |
| 0x27cc0 | conn_setup_sm | conn setup state machine 9..0x10 via 0x54ea8: 0x1103 notify, retry_timer_ctx_create, trace (ble) |
| 0x28864 | conn_supervision_timer_start | if +0xde bit5: ll_timer_start(0x102/0x103) supervision kick (ble,timer) |
| 0x2da98 | conn_chan_timing_check | radio clock reads vs expected +0xa8/+0xb6, trace 0x25 (radio) |
| 0x2e2e8 | timer_slot_scan3 | scan 3 timer slots, match bit15, compare 0x56082 (timer) |
| 0x2edd8 | conn_aa_refresh | TRNG until 12-bit differs from +0x9e, write (ble) |
| 0x34510 | rssi_report_send | 0x204 msg, rssi 0x7f7f, index, +0x70 value (ble,radio) |
| 0x34550 | scan_slot_teardown | 0x205 msg, radio_reg_write32(+0x8e), mem_free, clear DAT_0003458c (radio) |
| 0x3740c | scan_ctx_teardown | reg writes x2, list_pop_head chain, 0x218 msg, mem_free, clear DAT_000374b0 (radio) |
| 0x389b8 | conn_timing_field_get | IRQ-safe *(short*)(ctx+0xca) from DAT_000389d4[p1] (radio) |
| 0x3a4c0 | conn_ctx_cleanup | ll_timer_dequeue(+0x38), mem_free(+0x68), clear DAT_0003a4e8, mem_free (ble) |
| 0x3ac64 | tx_pkt_queue_advance | +0xf counter wrap +0x12, +0x10 decrement, per-slot +0x18 flags; 0x3a648/0x3a4ec (radio) |
| 0x3cea4 | rx_slot_update | RX per-slot (+0xfb counter, 0xc stride) counters/CRC via scan_rx_slot_program, clear +0x144/+0x145 (radio) |
| 0x3ecf8 | scan_ctx_teardown_v2 | reg writes x2 (+0x10a/+0x110), ll_timer_dequeue(+0xa4), mem_free, clear DAT_0003ed34 (radio) |
| 0x42400 | timer_tick_advance | advance +4/+8 by p2 (0x271 carry), drift +0x29, 0x55e5a on early deadline (timer) |
| 0x4320c | radio_irq_clear | if DAT_0004322c+0x108==p1 clear +0x104 + bit0 0x48000018 (radio,isr) |
| 0x43310 | slot_list_pop | IRQ-safe list_pop_head wrapper returning *(short*)(node+8) (scheduler) |
| 0x44398 | obj_registry_append | store into DAT_000443ac[b*4], set +0x19, bump +0x18 (scheduler,init) |
| 0x462b0 | clock_read_irq_safe | time delta vs DAT_00046318+0x34 via 0x56a24, accumulator +0x3c (timer) |
| 0x46a48 | counter_sel_get | +0x1e4 if +0xc set else +0x1e0 (timer) |
| 0x47824 | p256_field_op | 0x34-byte field op dispatch 0x56c2c/0x4778c/0x56dea/0x56f06, 6-limb mul 0x56cf4 (radio) |
| 0x4bc7c | big_record_teardown | BIS record teardown: queue remove, vtable notify x2, slot_free_clear, mem_free, count (ble,radio) |
| 0x5198c | crypto_xor16_wrapper | forwards 4 words to crypto_xor16 (radio) |
| 0x5236c | adv_data_publish_type2 | AD structure type 2, length p4|0xfe → adv_data_process (ble) |
| 0x55e5a | timer_deadline_check | round p2 to +0x24 multiple, +0x18-p2 vs +0x1c; 0/1 (timer) |
| 0x5705a | bigint_op_alloc | init workspace 0x56de2, prep 0x56f2e, heap_alloc_small, copy/refcount fallback (radio) |
| 0x5708e | bigint_sub_eq_zero | 0x56dea(p1,1), bigint_sub6(p1+4,...), return result==0 (radio) |

Note: the 5-xref tier (36 total) is now fully exhausted. Key discoveries:
conn_setup_sm (0x27cc0) is the LE connection-establishment state machine
(calls retry_timer_ctx_create + random_seed_collect), conn_evt_processor
(0x07834) is the core connection-event dispatcher, rx_slot_update (0x3cea4)
is the per-slot RX data-path update that programs scan slots, and
p256_field_op (0x47824) confirms an ECC P-256 implementation in the crypto
subsystem.

---

## 7.8 Xref-tier bulk documentation (6-xref tier, 2026-08-07)

All 17 undocumented 6-xref functions documented (renamed + plate + tagged):

| Address | Name | Evidence |
|---|---|---|
| 0x0542c | ctx_3byte_set | 3-byte setter into ctx+0x2cc/+0x2cd/+0x2ce via DAT_00005444[p1] (radio) |
| 0x1fea4 | conn_slot_scan | scan 6 conn slots (0x4c stride), match +0xcc==9 + +0xaa^p2 bit31, compare 0x56082 (ble,timer) |
| 0x1ffac | adv_slot_scan3 | scan 3 adv slots (0x27 stride), match +6 byte, compare 0x56082 (ble,timer) |
| 0x39ccc | slot_idx_alloc | list_pop_head(DAT_00039ce0), byte at +4 or 0xff (scheduler) |
| 0x39ce4 | slot_idx_free | list_append to DAT_00039cf8 at (p1+1)*8 if p1<0xf (scheduler) |
| 0x3ce7c | slot_desc_ptr | DAT_0003cea0[p2] + wrap(p3+ctx+0xf4 mod ctx+0xf3)*4 + 0x2a (radio) |
| 0x40750 | scan_slot_teardown_v2 | 0x205 msg (index/reason), reg writes x2 (+0xb0/+0xb8), mem_free, clear DAT_00040794 (radio) |
| 0x43e8c | radio_slot_get | returns DAT_00043e90; used by conn radio-slot init 0x19128 (radio) |
| 0x45ee0 | whitening_aa_build | packs LFSR DAT_00045f58+0x1ee into 4 bytes with scrambling step (radio) |
| 0x46a6c | byte_1e3_get | returns DAT_00046a74+0x1e3 (radio) |
| 0x4ac4c | big_ctx_teardown | BIG teardown: decrement +0x16 counts, kill per-BIS records, 0x4ab3c; le_terminate_big path (ble,radio) |
| 0x50184 | list_head_get | first node of DAT_00050190 or 0 (scheduler) |
| 0x519a2 | random_fill16 | 16 bytes from 0x59462 PRNG into p1 (radio) |
| 0x52324 | adv_data_publish_v3 | AD structure type 0x100, length p3|0xfffffffe → adv_data_process (ble) |
| 0x56dfa | bigint_shr1 | 6-limb shift-right-1 with carry propagation (radio) |
| 0x57666 | bigint_sub9 | 9-limb subtract storing to p3, +0x24 length = 9 - leading zeros (radio) |
| 0x576b6 | bigint_sub9_inplace | 9-limb subtract in place (radio) |

Note: the 6-xref tier (17 total) is now fully exhausted. Key discoveries:
big_ctx_teardown (0x4ac4c) completes the BIG lifecycle picture alongside
big_handle_to_ctx (0x57bf4) and big_record_teardown (0x4bc7c) — the full
BIS record create/destroy path for LE Audio broadcast. whitening_aa_build
(0x45ee0) is the packet whitening/access-address generator, and the
bigint_sub9 pair (0x57666/0x576b6) feeds p256_field_reduce (0x48668).

---

## 7.9 Xref-tier bulk documentation (7-xref tier, 2026-08-07)

All 20 undocumented 7-xref functions documented (renamed + plate + tagged):

| Address | Name | Evidence |
|---|---|---|
| 0x01e60 | state_enable_set | set bit0/bit1 in DAT_00001e8c+0x14; 0/6 (radio) |
| 0x1e000 | whitening_prng_gen | LFSR over 4-byte state, XOR tables 0x1e150/0x1e154, 64 iters → 8-byte PN (radio) |
| 0x1eb74 | bitmap_bit_test_inv | ~bit (p1-1) of bitmap DAT_0001eb90+0x10 (scheduler) |
| 0x275b4 | conn_start_helper | if +0x101==0: set +0xe4, 0x3843c, mark, 0x26cd0(2,3) (ble) |
| 0x37378 | sleep_timing_calc | window advance from +0xd4 flags, 0x547b2 size, clamp +0xd6, store +0xe4 (timer,radio) |
| 0x37518 | sleep_window_advance | PHY-dependent window via 0x547b2, clamp +0xdc, store +0xb0/+0xb4/+0x1c (timer,radio) |
| 0x44800 | dispatch_slot_set | IRQ-safe DAT_0004482c[p1]=p2 (p1<7); 0/4/3; companion to 0x44830 (scheduler) |
| 0x46dc4 | clock_delta_calc | wrap vs DAT_00046e08+0x34, scale 0x271, +0x3c/+0x1e6 (timer) |
| 0x4ab3c | big_slot_free | mem_free(DAT_0004ab58[p1]) if p1<3; shared BIG slot release (ble) |
| 0x4cd38 | big_ctx_resolve | 0x4abb0(*(+0x2f),0,...); *p2=local_14+3, *p3=iVar2+4 (ble) |
| 0x5135c | atomic_bit_test | DMB x2 + bit read (scheduler) |
| 0x51a70 | random_ctx_gen | PRNG + ll_time_get + radio_global_copy6 → 0x1e33c hash, 28-byte out (radio) |
| 0x5298a | div1600_exact | (p1*p2)/0x640 if exact multiple of 1600 else 0 (radio) |
| 0x52dee | cmd_param_validate | LL param bounds + 0xff specials; 0 ok, 0x12 invalid (ble) |
| 0x54658 | evt_msg_send | 0x1102 msg (p1,0x13,10), +2/+4, *p=1, post 0x1e624 (ble) |
| 0x55ee0 | ll_chain_build | build p4-node chain at p3 stride; *p1=head, p1[1]=tail (scheduler) |
| 0x56596 | mbox_bits_read | bit-field read via radio_mbox_write per byte (radio) |
| 0x56b48 | ll_timer_alloc_set | timer alloc + set +0x14/+0x18, +0x10=1, +4=cb (timer) |
| 0x56cd0 | bigint_cmp6 | 6-limb compare: 1/0xffffffff/0 (radio) |
| 0x577f2 | bigint_mul_scalar9 | 9-limb × scalar via longlong carry, then p256_field_mod_div (radio) |

Note: the 7-xref tier (20 total) is now fully exhausted. Key discoveries:
whitening_prng_gen (0x1e000) + whitening_aa_build (0x45ee0) + random_ctx_gen
(0x51a70) form the packet-whitening/random-material generation family;
big_slot_free (0x4ab3c) is the shared BIG slot release completing the
BIG/BIS lifecycle (with 0x57bf4 resolver, 0x4bc7c record teardown,
0x4ac4c ctx teardown); sleep_timing_calc/sleep_window_advance
(0x37378/0x37518) are the connection sleep-window schedulers; bigint_cmp6
(0x56cd0) and bigint_mul_scalar9 (0x577f2) extend the ECC P-256 helpers.

---

## 7.10 Xref-tier bulk documentation (8-xref tier, 2026-08-07)

All 15 undocumented 8-xref functions documented (renamed + plate + tagged):

| Address | Name | Evidence |
|---|---|---|
| 0x01c94 | critical_read_wrapper | critical_section_read(DAT_00001cb0); returns p3 or p4 if changed (scheduler) |
| 0x086cc | radio_subsys_teardown | 0x0a37c(0) + 0x42d28(*DAT_000086ec) + mem_free reset path (radio,init) |
| 0x1791c | conn_flag_clear | IRQ-safe clear +0xca via DAT_00017940[p1]; 0/0xc (ble) |
| 0x26cd0 | ll_ctx_state_set | state setter +0xe0 bits0-1/2-3 mode+sub-mode, wake 0x27110 (ble) |
| 0x32698 | conn_state_notify | 0x201/3/0xff/0x24 msg, copy ctx+0x48 (9 dwords), type, msg_send (ble) |
| 0x39b00 | conn_timing_get | IRQ-safe +0xce/+0xa4 or +0xca+0xcc/+0x98 per +0xd4; 0/0xc (timer,radio) |
| 0x42d34 | slot_window_adjust | chain DAT_00042dd4, shared window uVar6, adjust [2]/[3]/[4], 0x42a10 (timer,radio) |
| 0x47b38 | p256_mul_reduce | memset 0x34 + bigint_add_n 6-limb + bit_length/cmp vs DAT_00047b90 + copy (radio) |
| 0x4fc8c | base_prio_set | setBasePriority + ISB; task sleep if queue non-empty in thread mode (scheduler) |
| 0x52912 | evt_code_map | 0x10->0xc, 0x20->0xd, 8->7, 0x40->0x26, 0x80->0x37, 0x100->0x2c, 0x200->0x3d (ble) |
| 0x54f00 | evt_msg_1101_send | 0x1101 msg (p1,p2,1), *p=p3, post 0x1e624 (ble) |
| 0x55f2c | ll_push_head | O(1) list head insert (scheduler) |
| 0x56cf4 | bigint_add_n | N-limb add with carry (radio) |
| 0x56f6c | bigint_is_one | true if limb0==1 and rest zero (radio) |
| 0x5941e | memmove_impl | overlap-safe backward/forward copy (syscall) |

Note: the 8-xref tier (15 total) is now fully exhausted. Key discoveries:
ll_ctx_state_set (0x26cd0) is the link-layer channel state machine entry
(used by conn_setup_sm and conn_start_helper); conn_state_notify (0x32698)
emits the connection-update event to the host; bigint_add_n (0x56cf4) is the
generic multi-limb add feeding p256_mul_reduce (0x47b38); evt_code_map
(0x52912) is a HCI event-code translation table; base_prio_set (0x4fc8c)
implements the RTOS base-priority/yield primitive.

---

## 7.11 Host HCI table decode + ISO/CIG/BIG handler session (2026-08-07)

Session that delivered the host-facing HCI table decode (section 2b) and the
CIG/CIS/BIG system handler names (sections 3.11/3.12). In addition, the
following high-xref core functions were documented (all renamed + plated +
tagged):

| Address | Name | Evidence |
|---|---|---|
| 0x1e624 | msg_pump_1100 | 0x1100-series message pump; dispatch via FUN_0001fac4/0x1fb2c/0x1fb38/0x1fb44, 0x1102/0x1103 event handling, list-pop delivery (scheduler) |
| 0x44830 | dispatch_core | RAM-slot command dispatch core (gate + list-walk FUN_00056266/FUN_00055f2c) (scheduler) |
| 0x56220 | msg_alloc | ll_timer_alloc(size+0xc) message allocator; header 0xffffffff/type@+4/subtype@+6/param@+2/size@+10; returns payload+12 (scheduler) |
| 0x59462 | prng_rand31 | TRNG/PRNG 31-bit random read via 0x5055c (radio) |
| 0x547b2 | radio_pkt_duration_slots | PHY-dependent packet duration in slots (cases 0-3) (radio) |
| 0x54832 | hci_cmd_status_send | 0x1100 cmd-status send, 1-byte status (hci) |
| 0x4abb0 | iso_slot_get | shared 3-slot ISO context getter (iso,radio) |
| 0x56a24 | ll_tick_read64 | LL 64-bit tick read with radio-clock spin (timer,radio) |
| 0x471f4 | tx_power_offset_read | TX power offset field read (radio) |
| 0x1fac4 | hci_group_binary_search | binary search over group table at 0x5acf8 (12-byte entries) (hci) |
| 0x26754 | iso_ctx_slot_alloc | ISO context slot alloc: state 0x18 gate + ctx_slot_find_free + FUN_0003593c (iso) |
| 0x21268 | conn_evt_chain_build | connection event chain builder (anchor/window/PHY/timing) (ble,radio,timer) |
| 0x21220 | conn_evt_radio_program | programs radio for a connection event (ble,radio) |
| 0x3371c | conn_evt_schedule_core | connection event scheduling core (ll_timer_schedule loop) (ble,radio,timer) |
| 0x326f8 | conn_cleanup_poll | connection cleanup poll (queue remove, state notify, reg writes) (ble,radio) |
| 0x37620 | scan_evt_timer_advance | scan/adv event timer advance + clamp (radio,timer) |
| 0x4bcf0 | cis_evt_notify_send | CIS event notify (0x1103/0x3e) with ISO timing fields (iso,radio) |
| 0x57c20 | big_status_notify_send | BIG status notify (0x1103/0x3e) (iso,radio) |
| 0x58240 | iso_evt_msg_send | 0x1102 ISO event msg (5-byte) (iso) |
| 0x484b0 | p256_field_sub_mod | P-256 field subtract + mod (radio) |
| 0x571ac | p256_field_mul | P-256 field multiply (radio) |
| 0x5725e | p256_field_add_sub | P-256 field add/sub (radio) |
| 0x56f06 | bigint_copy28 | 28-byte bigint copy (radio) |
| 0x56de2 | bigint_clear34 | 0x34-byte bigint zero (radio) |
| 0x20fa4 | adv_ctx_alloc_init | adv context alloc + init (ble,radio) |
| 0x21014 | pkt_duration_total_calc | total packet duration calc (radio,timer) |
| 0x236a4 | adv_ctx_teardown | adv context teardown (ble,radio) |
| 0x23aa8 | scan_evt_schedule | scan event schedule (ble,radio,timer) |
| 0x27110 | conn_evt_tx_chain_flush | connection TX chain flush (ble,radio) |
| 0x2fda8 | radio_adv_tx_window_set | radio adv TX window set (radio) |
| 0x2fe80 | radio_scan_tx_window_set | radio scan TX window set (radio) |
| 0x31154 | adv_tx_window_irq_safe | IRQ-safe adv TX window set (radio) |
| 0x31190 | scan_tx_window_irq_safe | IRQ-safe scan TX window set (radio) |
| 0x1feec | conn_slot_addr_match | connection slot address match check (ble) |
| 0x1ffe4 | adv_slots_full_check | all-adv-slots-full check (ble) |
| 0x20650 | any_adv_conn_active_check | any adv/conn active check (ble) |
| 0x2095c | p256_dhkey_start | P-256 DHKey compute start (radio) |
| 0x209b0 | le_read_local_p256_pub_key | LE Read Local P-256 Public Key (hci) |
| 0x2e430 | white_list_slot_program | white-list slot program (ble,radio) |
| 0x2e670 | white_list_clear_flags | white-list flag clear (ble) |
| 0x23b94 | adv_evt_notify_send | adv event notify (0x1103/0x3e) (ble) |
| 0x23860 | adv_set_params_query | adv set params query (ble) |
| 0x310fc | conn_ctx_teardown_by_idx | conn ctx teardown by index (ble) |
| 0x3c41c | conn_ctx_teardown_idx | conn ctx teardown by index (variant) (ble) |
| 0x182ec | conn_state_read_irq_safe | IRQ-safe conn state read (ble) |
| 0x54eac | conn_state_byte_set | conn state byte setter (ble) |
| 0x54ea8 | conn_state_byte_get | conn state byte getter (ble) |
| 0x55694 | tick_read_wrap | tick read wrapper via 0x56a24 (timer) |
| 0x556a4 | timer_wrap_delta_calc | timer wrap delta calc (timer) |
| 0x43348 | irq_safe_list_append | IRQ-safe list append (scheduler) |
| 0x44478 | dispatch_enable_set | dispatch enable bit set (scheduler) |
| 0x4449c | dispatch_enable_clear | dispatch enable bit clear (scheduler) |
| 0x445f8 | mem_pool_alloc_checked | mem pool alloc with size check (scheduler) |
| 0x55e8a | buf_alloc_zero | buffer alloc + zero (scheduler) |
| 0x55f48 | list_unlink_node_by_ptr | list unlink by node ptr (scheduler) |
| 0x55ed8 | list_head_init | list head init (scheduler) |
| 0x56082 | memcmp_6bytes | 6-byte compare (syscall) |
| 0x59472 | memcmp_bytes | n-byte compare (syscall) |
| 0x5886c | rtos_semaphore_wait_forever | RTOS semaphore wait forever (scheduler) |
| 0x59254 | rtos_task_sleep_until | RTOS task sleep-until (scheduler,timer) |
| 0x50d42 | log_trace_post | log trace post (console) |

Key discoveries: msg_alloc (0x56220) is the allocator every ISO/HCI handler
uses — understanding it unlocks the entire message layer. hci_group_binary_search
(0x1fac4) is the binary-search dispatcher for the standard-opcode group-7 LE
table (0x5ae94). conn_evt_chain_build (0x21268) + conn_evt_radio_program
(0x21220) + conn_evt_schedule_core (0x3371c) complete the connection-event
scheduling engine that ISO/CIS/BIG slots hook into.

---

## 7. Feature conclusions (for docs/STATUS.md)

- **Bluetooth Classic (BR/EDR) is fully supported** at the controller level:
  38 Link Control commands (Inquiry, Create Connection, Disconnect, SCO/eSCO,
  SSP, Remote Name, etc.), 82 Controller & Baseband commands (Scan Enable,
  Page Scan, Class of Device, Auth, Encrypt, AFH, etc.), 29 vendor commands.
  The controller provides the BR/EDR transport (ACL + SCO); classic audio
  profiles (A2DP/HFP/AVRCP) require a BR/EDR host stack on the M55.
- **LE Audio unicast (CIS) + broadcast (BIG)** is reachable: full
  create/setup/terminate handler family present (0x2068/0x2069/0x206A/0x206B
  + sync variants 0x206E/0x206F + 0x112 LL API), plus the host-facing
  surface 0x204B/0x204D/0x2051–0x2053/0x2082–0x2084 and the CIG/CIS
  lifecycle 0x2061–0x2067 in the ISO/system table.
- Opcodes 0x2070–0x2073 are explicitly stubbed as **unsupported** (0x11).
- **PAwR** absent (feature bit 5.2 = 0; no 0x2069–0x206C standard handlers
  — those opcode slots are vendor-remapped).
