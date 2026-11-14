# BLE Host Migration: Cordio → miniBLE

**Status (2026-08-16):** the migration is **complete — the Cordio host is
removed (P3 done).** miniBLE is the sole BLE runtime host: HCI/radio path, the
LE Audio host layer, and GATT/SMP behavior are all ours — no vendor black box.
The rest of this document is the migration history (kept for the record);
`ports/cordio`, `vendor/cordio`, `src/ble_peripheral.c`, the WSF tests and the
host-selection knob no longer exist.

**Transport decision (2026-08-14, final after hardware bring-up):** the P0
transport is the **OpenAMP static-vring backend, without the rpmsg layer.**
Hardware bring-up (J-Link + arachnid) proved the hand-rolled `radio_mini.c`
RPMsg/vring reimplementation too costly: after fixing the mailbox map
(`0x40034000`, not `0x4002F000`), the RSS power-on (`am_hal_pwrctrl_rss_bootup`,
not `periph_enable(NETAOL)`), the SHM-config handshake format, and the 704-byte
buffer size, the CM4 controller still never signals IPCINIT — replicating its
full wakeup/ISR/vring sequence is exactly the OpenAMP code the raw path tried
to avoid. So: reuse `am_devices_510L_radio.c`'s proven init + the OpenAMP
`ipc_static_vrings.c` vring backend, drop the `ipc_service`/`rpmsg`/`virtio`
layers above it. Two specs record the wire protocol:
`docs/BLE_TRANSPORT_HOST_SPEC.md` (authoritative) and
`docs/BLE_TRANSPORT_SPEC.md` (CM4-side RE). The J-Link `0xA870` spike is
resolved: the flashed CM4 image is byte-identical to the RE'd artifact
(SHA-256 `75fa468a…`) and DOES contain `0xA870`/`0xA871` (16-bit encodings) —
the earlier "all zero" finding was a flawed byte-search.

**P0 outcome (2026-08-14):** the miniBLE image boots and passes `make hil-test`
(`CMSIS-NN=PASS` + `BLE advertising started as KIN Media (bare metal)`). The
implementation reuses the full Ambiq transport (`am_devices_510L_radio.c` +
OpenAMP static vrings **including rpmsg**) — `am_devices_510L_radio.c`'s data
path is written against `ipc_service`/`rpmsg`, so dropping rpmsg is a
post-P0 refactor (rewrite its data path onto `ipc_static_vrings.c` directly),
not the P0 transport. The missing SHM buffer + `ipc_shm_init` + HCI-reset-skip
were the last hardware blockers (see the P0 commits).

**Session decisions (2026-08-14):** (1) **KDP GATT scope = minimal** — KDP chunk
notify (`…1003`) + Device Information only; drop the 4-byte Status notify cadence
and the encrypted Command readback. (2) **LE Audio role = both/defer** — keep the
host layer generic; don't block on Source-vs-Sink. (3) **LE Audio topology =
unicast CIS/CIG first** (broadcast BIG later). (4) **Landing order = KDP first**,
LE Audio after. (5) **Transport = raw-register `radio_mini.c` sooner** (lighter)
— reverses the 2026-08-13 "reuse Ambiq/OpenAMP" call; the J-Link spike becomes a
P0 gate.

This document is the concrete, reviewable migration plan. Every phase lands as
a **host-tested + firmware-linked increment** with a passing hardware test
(`make ble-hil-test`) before the next phase starts. Read alongside
[BLUETOOTH.md](BLUETOOTH.md) (stack diagram + current runtime),
[BLE_LE_AUDIO_UNICAST.md](BLE_LE_AUDIO_UNICAST.md) (LE Audio engineering spec),
[BLE_BRINGUP_INVESTIGATION.md](BLE_BRINGUP_INVESTIGATION.md) (transport bring-up
history), [STATUS.md](STATUS.md) (controller RE feature surface),
[ROADMAP.md](ROADMAP.md) (Phase 3).

**Companion status convention:** every gap row uses
`DONE` / `PARTIAL` / `MISSING`, where DONE means *host-tested and ready to be
linked*, PARTIAL means *some of the path exists, rest must be built*, MISSING
means *nothing runtime-usable exists yet*.

---

## 1. Current state inventory

### 1.1 What Cordio does today that the firmware relies on

The current BLE image (`AP510_ENABLE_BLE=ON`, `make build-ble`) links the
vendored Cordio host (`vendor/cordio/cordio`: wsf, ble-host, ble-profiles),
the Ambiq ns-ble wrapper (`vendor/nsx-ambiq-sdk/modules/nsx-ble/src/ns_ble.c`),
uECC, and the OpenAMP/RPMsg static-vring transport from
`vendor/ambiq-sdk-5.2.0` (`cmake/Bluetooth.cmake`). The application-facing
surface the firmware actually relies on:

| Capability | Where it lives today | What the firmware does with it |
|---|---|---|
| GAP advertising | `ns_ble_start_service()` → `AppAdvSetData(...)` (`ns_ble.c:551-556`) | Advertises the custom 128-bit service UUID in adv data and a local name in scan data (`s_service.name`, `src/ble_peripheral.c:250`). The HIL scanner looks for `KIN Media` (`tools/ble_gatt_test.py:8`). |
| GATT peripheral service | `src/ble_peripheral.c:274-350` via `ns_ble_create_characteristic` | Custom service `19b10000-0000-537e-4f6c-d104768a1214`, base handle `0x0800`; Status `…1001` (read + notify, carries the 4-byte `kin_input` report), Command `…1002` (read/write, 20 B fixed, ENC perms), KDP `…1003` (notify, 244 B chunks) when `AP510_ENABLE_KDP`. |
| Device Information service | `ns_ble_service_set_device_info(&s_device_info)` (`ble_peripheral.c:262`) | Manufacturer/model/firmware/hardware/PnP ID characteristics. |
| Connection parameters | `ns_ble_service_set_connection_config` (`ble_peripheral.c:108-123`) | Preferred MTU 247, data length 251 octets / 0x0848, connection interval 15–30 ms (12–24 × 1.25 ms), latency 0, supervision timeout 600. |
| Security / pairing | `pAppSecCfg` / `pSmpCfg` (`ble_peripheral.c:355-364`) | LE Secure Connections flag + bonding; Just Works association (no display/keypad). |
| Bond persistence | `ap510_bond_store_*` (`src/bond_store.c`, `ble_peripheral.c:366`) | MRAM journal at `0x00590000` (two 1 KiB dual-slot generations) holding local IRK/CSRK + up to **Cordio's three configured peer records** (LTK/IRK/CSRK, security levels, CCCs). Fed by `ap510_bond_store_handle_event(ns_ble_event_t)` from `ble_event()` (`ble_peripheral.c:246`). |
| TX power | `ns_ble_set_tx_power(TX_POWER_LEVEL_PLUS_4P0_dBm)` (`ble_peripheral.c:371`) → `ap510_ble_tx_power_compat()` (`ports/cordio/ap510_ble_compat.c`) → `HciVscUpdateTxpwrLevel` | +4 dBm via vendor HCI. |
| HCI transport | `am_devices_510L_radio.c` + `hci_drv_510L_radio.c` over OpenAMP/RPMsg static vrings (MPU non-cacheable shared window) | Host → CM4 controller HCI; includes the fail-closed `SET_RSS_OPMODE` system-request path from the bring-up fixes (see `BLE_BRINGUP_INVESTIGATION.md` Fix 2). |
| Event loop | `ble_task` (FreeRTOS, priority 4, 2048 words, `src/app_runtime.c:415-436` — a line range in the pre-port runtime that no target compiled, **deleted 2026-11-17**) calls `ap510_ble_poll()` = `wsfOsDispatcher()` (`ble_peripheral.c:388`) | **NOT IN THE IMAGE.** The tasks the firmware creates are `ui`, `native`, `library`, `usb` (`src/system_tasks.c:140-148`) and none polls BLE, so every `src/app_runtime.c` line reference in this table is the design record, not the running firmware. Drains the radio mailbox + the cooperative WSF dispatcher; `ap510_ble_idle()` gates `WFI` via `wsfOsReadyToSleep()`. WSF timers are driven by the FreeRTOS 1 ms tick (`ports/cordio/wsf_platform_freertos.c`). Wiring it is `template.transport-swap`. |
| HIL markers | `src/ble_peripheral.c:176,216` | `[HIL] … BLE advertising started as KIN Media (bare metal)` and `[INFO] …`; `tools/hil_test.py` requires the exact string plus `CMSIS-NN=PASS`. |
| Host GATT test | `tools/ble_gatt_test.py` | Discovers by name, reads Status (4 B), subscribes to Status notify, writes Command (20 B) and reads it back encrypted. |

The WSF port (`ports/cordio/wsf_os.c`, `wsf_timer.c`,
`wsf_platform_freertos.c`, `nsx_ble_compat.h`) is a local cooperative scheduler
that replaced the FreeRTOS WSF port; the transport is **not** the same code path
miniBLE uses (see §2.12).

### 1.2 What miniBLE already provides (host-tested)

`ports/miniBLE/` is a standalone LE host with **zero** dependency on Cordio,
WSF, or ns-ble. P0 **reuses** the Ambiq HCI transport (OpenAMP RPMsg static
vrings + `am_devices_510L_radio.c`) instead of miniBLE's own `radio_mini.c`
transport, which is deferred to post-P2. P1 added the minimal KDP mirror
service (`…1003` notify + Device Information), CCCD-gated notify/indicate, and
the MTU-updated event → `kdp_stream_set_mtu()` plumbing (§2.3, §2.5, §2.15).
It is compiled and exercised by `tests/test_miniBLE.c` (48 `TEST` cases, mock
radio at `tests/host/stubs/radio_mini_mock.c` replaces `radio_mini.c` at link
time — see `tests/host/CMakeLists.txt:108-133`).

| Layer | Item | Location | Test evidence |
|---|---|---|---|
| HCI (legacy LE) | Advertising 0x2006/0x2008/0x2009/0x200A, scanning 0x200B/0x200C, create connection 0x200D, set PHY 0x2032, connection update 0x2013, read remote features 0x2016, LE rand/encrypt 0x2017/0x2018, LTK reply 0x201A, disconnect 0x0406, reset/event-mask/buffer-size/random-addr | `hci_mini.c:154-311` | `test_hci_*` cases |
| HCI (ISO) | 0x204B/0x204D/0x204E/0x204F/0x2050/0x2051/0x2052/0x2053 encoders (CEVA/RW opcodes, verified against the controller's host table @ `0x5bca8`) | `hci_mini.c:330-498` | `test_hci_le_set_cig_params`, `test_hci_le_create_cis`, … |
| HCI (extended adv/scan/PA/CTE) | Encoders for 0x2036–0x2049, 0x207B–0x2084 | `hci_mini.c:516-940` | Compile-linked only; **no runtime path, no event handling** |
| HCI (BR/EDR) | Standard OGF 1–5 command encoders | `hci_mini.c:947-1224` | Compile-linked only |
| ATT/GATT server | MTU exchange, Read By Group Type (16/128-bit), Read, Read Blob, Read By Type, Find Info, Write Req/Cmd, Prepare/Execute Write (long writes), **CCCD-gated** notify + indicate senders (P1) | `gatt_mini.c:165-640` | `test_gatt_*` cases incl. 128-bit discovery, long write, CCCD-gated notify/indicate |
| SMP (legacy) | Just Works confirm/STK (c1/s1 via `hci_le_encrypt`, TK=0), pairing req/rsp/confirm/random/encrypt-info | `smp_mini.c:78-94,247-387` | `test_smp_pairing_req`, `test_smp_pairing_flow` |
| SMP (LESC hooks) | AES-CMAC + f4/f5/f6/g2 helpers, P-256 public key exchange path (0x2025/0x2026), DHKey Complete hook | `smp_mini.c:96-245,318-405` | `test_smp_lesc_hook` — **hook only, no working SC** |
| miniBLE event layer | CONN COMPLETE / ENHANCED CONN / LTK REQUEST / DISCONNECT demux, adv start/stop, notify broadcast, **MTU-updated event** (`MINI_BLE_EVT_MTU_UPDATED` → app + `kdp_stream_set_mtu()`, P1) | `miniBLE.c:141-280,380-425` | `test_scenario_adv_connect`, `test_scenario_conn_handle` |
| KDP mirror + DIS (P1) | Full Cordio-parity KDP service `19b10000-…-1214` (Status `…1001` read+notify, Command `…1002` read/write ENC 20 B, KDP chunk `…1003` notify @ 0x0008 + CCCD 0x0009, **Uplink `…1004` write/write-no-rsp @ 0x000B — audit F-03, wired to `kdp_uplink_apply`**) + Device Information 0x180A (manufacturer/model; Firmware Revision dropped so DIS stays clear of PACS @ 0x0011) | `miniBLE.c:78-96,436-464` | Registered in `mini_ble_init()`; layout comment `miniBLE.c:78-96`; host-tested (`test_kdp_service_128_discovery`, `test_uplink_opcode_length_table`, `test_uplink_char_write_dispatch`) |
| LE Audio host | PACS (0x1850) + ASCS (0x184E) service tables, ASCS §3.6 subset ASE state machine, CP response as indication + Sink ASE notify | `le_audio_services.c` | `test_le_audio_*`, `test_ase_*` |
| CIG lifecycle | Static table 1 CIG × 2 CIS, ordered teardown | `mini_cig.c` | `test_cig_add_remove` |
| ISO data path | SDU ring (4 × 256 B), CIS Request/Established/Terminated handling, HCI ISO (0x05) routing | `mini_iso.c`, `hci_mini.c:73-80` | `test_iso_*` |
| LC3 codec vtable | `iso_codec_ops_t` + minimal 48 kHz/10 ms/mono decoder, auto-bound via `iso_codec_bind()` | `lc3.c`, `iso_codec.h` | `test_codec_bind` |
| Classic BR/EDR | L2CAP-classic, SDP client, AVDTP, AVRCP target, SBC, A2DP sink | `l2cap_classic.c`, `sdp_client.c`, `avdtp.c`, `avrcp_target.c`, `sbc.c`, `a2dp_sink.c` | **Compiled/linked into the host suite only — no behavioral test cases exercise them** (verified: no `test_*` references them) |
| Transport | Thin adapter over the Ambiq radio driver (`am_devices_510L_radio.c` + OpenAMP static vrings **including rpmsg**): SHM buffer in `.shared`, `am_devices_510L_radio_ipc_shm_init` + `am_devices_510L_radio_init`, RX callback, fail-closed `SET_RSS_OPMODE`; H4 framing in `radio_mini_hci_send`/`radio_mini_acl_send` | `radio_mini.c:22-63,79-117`, `cmake/Bluetooth.cmake:185-216` | P0 HIL PASS on hardware (commit `da7c3be`, `make hil-test`); host suite links the mock (`tests/host/CMakeLists.txt:108-133`) — the adapter's hardware coverage is HIL-only |

### 1.3 The KDP mirror GATT service Cordio exposes (parity target)

Identified from `src/ble_peripheral.c` + `tools/ble_gatt_test.py`:

| Attribute | UUID | Properties | Behavior required by the clients |
|---|---|---|---|
| Service | `19b10000-0000-537e-4f6c-d104768a1214` | primary | Discovered by Bleak; base handle 0x0800 in Cordio (client-visible handles must be **stable or re-discovered**) |
| Status | `19b10000-1001-537e-4f6c-d104768a1214` | read + notify | 4-byte `kin_input` report; notified at 100 ms cadence (`AP510_STATUS_NOTIFY_PERIOD_MS`, `ble_peripheral.c:70` — the BLE build always defines `AP510_ENABLE_KDP`) |
| Command | `19b10000-1002-537e-4f6c-d104768a1214` | read + write, **encrypted**, 20 B fixed | `kin_input_handle_message()` echo contract; readback must equal write |
| KDP chunk | `19b10000-1003-537e-4f6c-d104768a1214` | notify only | Up to 244 B chunk at MTU 247; drained by `kdp_stream_next_chunk()` |
| Uplink | `19b10000-1004-537e-4f6c-d104768a1214` | write + write-without-response, **encrypted** | Mirror clients write input back (`KDP_V2.md §3.4`): ENC_STATE via Write Command, BTN_EVENT via Write Request, RESYNC_REQUEST control write; handler = `kdp_uplink_message_length` + `kdp_uplink_apply` (`ble_peripheral.c write_uplink`; miniBLE mirror at `miniBLE.c` uplink_write). **miniBLE now registers it (audit F-03); on-air write verification is HIL-gated.** |
| Device Information | standard 0x180A | read | Cordio: manufacturer/model/firmware/hardware/PnP ID; **miniBLE: manufacturer/model** (Firmware Revision dropped so DIS stays clear of PACS @ 0x0011 — no client reads 0x2A26) |
| Advertised identity | — | — | Name the HIL scanner discovers (`KIN Media` per `ble_gatt_test.py:8`); service UUID in adv data |

`kdp_stream_set_mtu()` must be called on connect (23 B minimum) and on MTU
update (`src/ble_peripheral.c:239-243`). P1 landed the miniBLE equivalent: the
ATT MTU exchange raises `MINI_BLE_EVT_MTU_UPDATED` and calls
`kdp_stream_set_mtu()` (`miniBLE.c:147-160,383-385`; §2.15 DONE), and
`ble_mini_host.c` re-sizes the stream on connect (`src/ble_mini_host.c:53-58`).

---

## 2. Gap analysis — Cordio capability → miniBLE readiness

Evidence-based. DONE = host-tested and linkable; PARTIAL = some path exists;
MISSING = nothing runtime-usable.

| # | Cordio capability the firmware needs | miniBLE readiness | Evidence / notes |
|---|---|---|---|
| 2.1 | **Advertising (legacy, name + service UUID discoverable)** | **DONE** | `mini_ble_adv_start()` (`miniBLE.c:500-546`) sends 0x2006/0x200A **and** sets adv data (flags + 128-bit KDP service UUID, `hci_le_set_adv_data` at `miniBLE.c:507-518`) and scan response (complete local name, `hci_le_set_scan_rsp_data` at `miniBLE.c:520-530`). Host test `test_adv_data_uuid_and_name` (`tests/test_miniBLE.c:1354`); the P0 image boots and `make hil-test` passes on hardware (commit `da7c3be`). |
| 2.2 | **GATT server, 128-bit UUIDs + long reads/writes + indications + notify** | **DONE** | `gatt_mini.c` handles 128-bit discovery (Read By Group Type with 16 B UUIDs, `gatt_mini.c:204-241`), Read Blob (`:281`), Prepare/Execute Write (`:485-573`), CCCD-gated notify/indicate senders (`:602-640`). The services registered in `mini_ble_init()` are the **real** KDP + DIS services (`miniBLE.c:436-464`), not placeholders. |
| 2.3 | **KDP mirror service (19b10000-…, Status/Command/KDP/Uplink + DIS)** | **PARTIAL** | Full char parity registered in `mini_ble_init()` (`miniBLE.c:436-464`; layout `miniBLE.c:78-96`): Status `…1001` read+notify @ 0x0003, Command `…1002` read/write ENC 20 B @ 0x0006, KDP chunk `…1003` notify @ 0x0008 + CCCD 0x0009, **Uplink `…1004` write/write-no-rsp ENC @ 0x000B** (audit F-03): the write handler mirrors Cordio's `write_uplink` (`kdp_uplink_message_length` + `kdp_uplink_apply`), and `ble_mini_host.c` calls `kdp_uplink_on_connect()` on CONNECTED (parity with `ble_peripheral.c`). Remaining gaps: the Write Command (0x52) path in `gatt_mini.c` bypasses the ENC permission check entirely (affects the uplink's high-rate ENC_STATE writes — see §2.4), and DIS dropped Firmware Revision 0x2A26 (no client reads it; DIS stays clear of PACS @ 0x0011). |
| 2.4 | **Encrypted-access enforcement (Command requires ENC)** | **MISSING** | `gatt_mini.c` stores `GATT_PERM_READ_ENC`/`GATT_PERM_WRITE_ENC` (`gatt_mini.h:11-12`) but **never checks them** — the Read/Write handlers only test `GATT_PERM_READ`/`GATT_PERM_WRITE` (`gatt_mini.c:254,454`). `ATT_ERR_INSUFFICIENT_ENC` (0x06) is defined but never sent. |
| 2.5 | **CCCD tracking + notify/indicate gating** | **DONE** | CCCDs are stored on Write (`gatt_mini.c:465-471`) and consulted on the send path: `gatt_mini_send_notify()` gates on `GATT_CCCD_NOTIFY` and `gatt_mini_send_indicate()` on `GATT_CCCD_INDICATE` via `gatt_mini_cccd_enabled()` (`gatt_mini.c:159-168,602-640`); not-subscribed is a successful no-op. Host-tested (`test_gatt_notify`, `test_gatt_indicate`, `tests/test_miniBLE.c:509,633`). Caveat: no Handle Value Confirmation tracking for indications (`ATT_OP_HANDLE_VAL_CFM` is a no-op, `gatt_mini.c:595`). |
| 2.6 | **Connection (peripheral) flow** | **PARTIAL** | CONN COMPLETE / ENHANCED CONN handled (`miniBLE.c:154-165`), `conn_add()`/`conn_remove()` maintained. No data-length negotiation, no preferred-MTU request on connect, no connection-parameter update on connect, no supervision-timeout handling. |
| 2.7 | **Connection parameters (15–30 ms, latency 0, timeout 600)** | **MISSING** | The 0x2013 encoder exists (`hci_mini.c:232-243`) but nothing drives it; `s_connection_config` (`ble_peripheral.c:108`) has no miniBLE counterpart. |
| 2.8 | **PHY (1M default, 2M capable)** | **PARTIAL** | `hci_le_set_phy` 0x2032 encoder exists (`hci_mini.c:220-225`); no runtime call, no `HCI_LE_PHY_UPDATE` event handling (subevent 0x06 falls to the default demux and is dropped). |
| 2.9 | **SMP legacy Just Works pairing** | **DONE** | `smp_mini.c` confirm/STK flow with TK=0, host-tested (`test_smp_pairing_flow`). Caveat: `MINI_BLE_EVT` has no pairing-complete event to the app. |
| 2.10 | **SMP bonding + key distribution + persistence** | **MISSING** | `smp_mini.c` stores the LTK in RAM only; no IRK/CSRK distribution, no bond-store integration. `src/bond_store.c` is **ns-ble/Cordio-event-shaped** (`ap510_bond_store_handle_event(ns_ble_event_t)`, `bond_store.h:15`) and must be reworked to a host-agnostic event interface. |
| 2.11 | **SMP LE Secure Connections** | **PARTIAL (hooks only)** | `SMP_AUTH_SC` define + DHKey Complete hook exist (`smp_mini.h:31,56`), but no working exchange: nonces are never generated, `smp_f4` CMACs 72 bytes instead of the full 87 (`smp_mini.c:174`), `smp_f6` uses zero addresses (`smp_mini.c:354`), `n_local`/`n_peer` are never populated, and the controller's 0x2025/0x2026 public-key/DHKey path has never run against real hardware. |
| 2.12 | **HCI transport (host → CM4 controller)** | **DONE** (P0) | `radio_mini.c` is a **thin adapter** over the Ambiq radio driver: SHM buffer in `.shared` (`radio_mini.c:27-31`), `am_devices_510L_radio_ipc_shm_init` + `am_devices_510L_radio_init` + RX callback + fail-closed `SET_RSS_OPMODE` (`radio_mini.c:43-63`), H4 command/ACL framing (`radio_mini.c:79-117`). The transport is linked via `ap510_ble_transport_mini` (OpenAMP static-vring sources + `am_devices_510L_radio.c`, `cmake/Bluetooth.cmake:185-216`); rpmsg is retained because the driver's data path is written against it. The raw-register reimplementation is abandoned; dropping rpmsg is post-P2 (§5.1). The P0 image boots and `make hil-test` passes on hardware (commit `da7c3be`). Host suite links the mock instead (`tests/host/CMakeLists.txt:108-133`), so the adapter's hardware coverage is HIL-only. |
| 2.13 | **System requests (`SET_RSS_OPMODE` etc.)** | **PARTIAL** | The fail-closed `SET_RSS_OPMODE` requirement is met: `radio_mini_init()` leaves co-processor mode after init and `radio_mini_sys_send()` re-affirms it (`radio_mini.c:61-63,120-128`). No generic system-request framing beyond that — the Ambiq driver owns the typed system-request APIs. |
| 2.14 | **TX power (+4 dBm)** | **DONE** | `radio_mini_set_tx_power()` sends the Ambiq vendor HCI 0xFC83 with the dBm parameter (`radio_mini.c:131-145`); `ble_mini_host_init()` applies +4 dBm at startup (`src/ble_mini_host.c:71`, `BLE_MINI_HOST_TX_POWER_DBM` at `src/ble_mini_host.c:31`), the Cordio parity value. TX-power *measurement* is HIL-verification territory. |
| 2.15 | **MTU-updated event to the application** | **DONE** | The ATT MTU Req handler stores `s_mtu` and calls the MTU callback (`gatt_mini.c:198-201`); miniBLE wires it to `mini_ble_on_mtu_changed()` — updates `mini_ble_mtu()`, raises `MINI_BLE_EVT_MTU_UPDATED` (enum at `miniBLE.h:33`), and calls `kdp_stream_set_mtu()` (`miniBLE.c:147-160`; wired at `miniBLE.c:383-385`). Connect-time sizing in `ble_mini_host.c` (`src/ble_mini_host.c:53-58`). Host-tested (`test_gatt_mtu`, `tests/test_miniBLE.c:445`). |
| 2.16 | **Scan-result surfacing** | **MISSING** | `hci_evt_handler` has no `HCI_LE_ADV_REPORT` case (`miniBLE.c:141-280`); `HCI_LE_ADV_REPORT` is defined (`hci_mini.c:35`) but never consumed. Not needed for the peripheral role, but blocks any future miniBLE source/scan path. |
| 2.17 | **Extended advertising** | **MISSING** | Encoders exist (`hci_mini.c:516-594`) but no event handling, no higher-level API, no adv-data path. |
| 2.18 | **BR/EDR runtime** | **NOT A TARGET** | Classic host components are link-tested only (no behavioral tests, §1.2). Classic audio remains off-roadmap; the controller supports BR/EDR but no BR/EDR host profile is a firmware target. |
| 2.19 | **Event-loop integration (poll/idle/WFI)** | **DONE** | `ble_task` runs `mini_ble_poll()` + `ble_mini_host_poll()` + `mini_ble_idle()` in the miniBLE image (`src/app_runtime.c:546-577`). `radio_mini_work_pending()` is now a trivial "no host-side queue" gate (`radio_mini.c:74-77`) — the D2M mailbox ISR wakes the CPU on RX. |
| 2.20 | **LE Audio host layer** | **DONE (host-test level)** | See §1.2; the firmware wiring (CIG in runtime, LC3 on M55, ISO → audio pipeline) is Phase 4 + `BLE_LE_AUDIO_UNICAST.md`. |

---

## 3. Phased migration

Discipline: **each phase is a firmware-linked increment that boots and passes
its stated HIL test before the next phase starts.** Adjustments from the
original cut: P0's exit is the RTT/HIL advertising portion of `ble-hil-test`
(`tools/hil_test.py`) because an advertising-only profile cannot satisfy
`ble_gatt_test.py`'s GATT discovery — the full target joins at P1.

### P0 — Firmware build switch (miniBLE linked, Cordio stubbed)

**Entry:** miniBLE compiles standalone; `tests/test_miniBLE.c` green.

**Status: DONE (2026-08-14, commits `2c31473` → `da7c3be`).** The miniBLE
image boots and passes `make hil-test` (`CMSIS-NN=PASS` + `BLE advertising
started as KIN Media (bare metal)`); the transport is the Ambiq reuse, not
raw-register (top-of-doc "P0 outcome"). The steps below record how each one
landed.

**Work:**
0. **J-Link spike (resolved).** The flashed CM4 image is byte-identical to the
   RE'd artifact (SHA-256 `75fa468a…`) and DOES contain the `0xA870`/`0xA871`
   SHM-config encodings (top-of-doc). Validating a raw-register handshake
   became moot when the P0 transport pivoted to the Ambiq driver reuse (step 3
   below).
1. Add a CMake path that builds the BLE image with the miniBLE **host stack**
   (`ports/miniBLE/*`) replacing Cordio's WSF/ble-host/ble-profiles/ns-ble.
   Keep the option name `AP510_ENABLE_BLE`; introduce
   `AP510_BLE_HOST=miniBLE|cordio` defaulting to `cordio` during the migration
   so the working image is never broken. **Landed:** `AP510_BLE_HOST` option
   (`CMakeLists.txt:11`); the miniBLE branch compiles `src/ble_mini_host.c` +
   `src/ble_mini_kdp.c` and links `miniBLE` (`CMakeLists.txt:289-302`);
   `cmake/Bluetooth.cmake` selects the host and the shared transport
   (`cmake/Bluetooth.cmake:3-9,169-216`).
2. Wire `ble_task` (`src/app_runtime.c:415-436`) to `mini_ble_init()` +
   `mini_ble_poll()`/`mini_ble_idle()` instead of `ap510_ble_init()`/
   `ap510_ble_poll()`/`ap510_ble_idle()`. **Landed:** `ble_task` runs
   `ble_mini_host_init()` (`src/app_runtime.c:551-559`) and loops
   `mini_ble_poll()` + `ble_mini_host_poll()` + `mini_ble_idle()`
   (`src/app_runtime.c:569-577`); the Cordio path remains the default branch
   (`src/app_runtime.c:560-580`).
3. **Transport = reuse the Ambiq transport** (the 2026-08-14 raw-register
   `radio_mini.c` plan was abandoned — the controller never signaled IPCINIT
   against the hand-rolled RPMsg/vring path; see the top-of-doc "Transport
   decision"). `radio_mini.c` is now a **thin adapter** over
   `am_devices_510L_radio.c` + the OpenAMP static vrings (**including rpmsg** —
   the driver's data path is written against it): SHM buffer in `.shared`,
   `am_devices_510L_radio_ipc_shm_init` + `am_devices_510L_radio_init`, RX
   callback, fail-closed `SET_RSS_OPMODE` (`radio_mini.c:22-63`), H4 command/
   ACL framing (`radio_mini.c:79-117`). The transport is linked via
   `ap510_ble_transport_mini` = OpenAMP sources + `am_devices_510L_radio.c`
   (`cmake/Bluetooth.cmake:185-216`); `hci_drv_510L_radio.c` stays with the
   Cordio stack only. Dropping the rpmsg layer is post-P2 (§5.1). **Landed**
   and HIL-passed (commit `da7c3be`).
4. Fixed advertising-only profile on miniBLE: **landed.**
   `mini_ble_adv_start()` sets adv data (flags + 128-bit service UUID) and scan
   response (name `KIN Media`) and emits `MINI_BLE_EVT_ADV_STARTED`
   (`miniBLE.c:500-546`); the event handler prints the exact `BLE advertising
   started as KIN Media (bare metal)` marker (`src/ble_mini_host.c:49-50`), so
   `tools/hil_test.py` passes on hardware (commit `da7c3be`).
5. Provide a Cordio-disabled stub: **landed** via the build switch — the
   miniBLE branch compiles `ble_mini_host.c`/`ble_mini_kdp.c` only and does not
   link `ble_peripheral.c`, `bond_store.c`, or the `nsx_ble_compat.h` forced
   include (`CMakeLists.txt:289-302`).

**Exit criteria (HIL):** **met** — `make flash-ble` boots, `make hil-test`
passes on the miniBLE image with both markers (`CMSIS-NN=PASS` and
`BLE advertising started as KIN Media (bare metal)`), and the BLE task keeps
polling (commit `da7c3be`). `ble_gatt_test.py` was not expected to pass at P0
(minimal KDP has no Status/Command characteristics) — the trimmed script joins
at P1.

**Host-test gate:** **met** — `test_adv_data_uuid_and_name`
(`tests/test_miniBLE.c:1354`) asserts the mock-captured adv bytes carry the
name + service UUID, and `test_radio_work_pending_gate`
(`tests/test_miniBLE.c:1368`) exercises the idle gate.

### P1 — KDP notify parity (minimal KDP service on miniBLE)

**Entry:** P0 exit green.

**Status: DONE (2026-08-14).** Work items 1–5 landed (commits `fb59431`,
`42bb0b2`, `975f59c`, `805effc`) plus the two host-test-gate cases — minimal
KDP + DIS service, CCCD gating, MTU plumbing, and the batched drain +
back-pressure are all in the tree. The HIL exit passed on hardware:
`make ble-hil-test` → `BLE GATT test: PASS device=KIN Media mtu=247 kdp=244B
manufacturer=Ambiq` (J-Link `1160003512`, SWD @ 8000 kHz).

**Work:**
1. Register the **minimal** KDP service (§1.3, trimmed per the 2026-08-14
   decision): 128-bit service `19b10000-…1214`, KDP chunk `…1003` (notify,
   244 B chunk) under `AP510_ENABLE_KDP`, and a Device Information service
   (0x180A). **Drop** Status `…1001` (4 B @100 ms) and Command `…1002`
   (encrypted readback) for the fast path; they return only if a real client
   needs them. **Landed:** `miniBLE.c:436-464` (layout comment
   `miniBLE.c:78-96`).
2. Advertising: adv data = flags + 128-bit service UUID; scan response = local
   name `KIN Media` (locked to `s_service.name` and `tools/ble_gatt_test.py`'s
   `DEVICE_NAME`; P0 already advertises this name, so discovery is unchanged).
   **Landed:** adv data + scan response in `mini_ble_adv_start()`
   (`miniBLE.c:507-530`).
3. CCCD gating on the KDP notify path (only send when the client subscribed) and
   unconditional-notify removal. **Landed:** `gatt_mini.c:159-168,602-640`.
4. MTU plumbing: raise `MINI_BLE_EVT_MTU_UPDATED` from the ATT MTU exchange and
   call `kdp_stream_set_mtu()` on connect + update (parity with
   `ble_peripheral.c:239-243`). **Landed:** `miniBLE.c:147-160,383-385` +
   connect-time sizing at `src/ble_mini_host.c:53-58`.
5. **Batched notify + back-pressure (2026-08-14 decision, the latency fix).**
   The miniBLE KDP notify path must drain **multiple chunks per connection
   event** — not one per timer expiry like ns-ble's
   `ns_ble_handle_indication_timer_expired` — and must **back-pressure**
   (throttle/skip when the radio cannot drain, never silently drop a chunk).
   This removes the `AP510_KDP_NOTIFY_PERIOD_MS` one-chunk-per-timer ceiling
   that pins ns-ble at 100 chunks/s and stalls the stream ~13% of the time on
   checkpoints (`docs/LATENCY.md`, `docs/KDP_V2.md` §3.7). A checkpoint must
   drain in one connection event. **Landed:** `ble_mini_kdp_drain()` in
   `src/ble_mini_kdp.c` (≤ `BLE_MINI_KDP_MAX_CHUNKS_PER_PASS` = 4 chunks/pass,
   `BLE_MINI_KDP_DRAIN_BACKPRESSURE` on radio refusal; header
   `src/ble_mini_kdp.h`), driven from `ble_task` via `ble_mini_host_poll()`
   (`src/app_runtime.c:573-576`).

**Exit criteria (HIL):** **met** — `make ble-hil-test` passes in full on the
trimmed `ble_gatt_test.py`: discover by name (`KIN Media`), subscribe +
receive KDP notify (244 B chunk), Device Information read (`Ambiq`). (Status
read/notify and Command readback are out of scope for P1.) A checkpoint frame
drains in one connection event — the batched `ble_mini_kdp_drain()` path runs
every `ble_task` iteration (`src/app_runtime.c:573-576`) and is host-tested
(`test_kdp_batched_notify`).

**Host-test gate:** **met** — `test_kdp_service_128_discovery` (128-bit KDP
service + chunk/CCCD handle discovery against the mock) and
`test_kdp_batched_notify` (a multi-chunk frame drains in one
`ble_mini_kdp_drain()` pass, with never-drop and back-pressure phases) are
registered and green; the CCCD-gated notify/indicate (`test_gatt_notify` /
`test_gatt_indicate`) and MTU (`test_gatt_mtu`) tests landed earlier in P1.

### P2 — Connection + SMP parity

> **P2 exit — 2026-08-16 (connect + GATT discovery leg): PASSED.**
> `make ble-hil-test` green on the shipping image: hil_test smoke PASS + the
> GATT half (connect → MTU 247 → 4 services → link alive through the window,
> no CONN_STALE) via the raw-pyobjc central. What it took:
> - **Root cause was device-side, not the Mac:** the CONN_STALE watchdog tore
>   down EVERY usable link ~20 s after its one-shot MTU re-arm (WRITE/READ
>   events were never emitted — recovery audit F1b). `on_link_healthy` now
>   disarms the killer; gatt_mini emits actual traffic events (a4cb5a7).
> - **RTT logging never silently dies** (TRIM ring + RdOff sync + silence
>   watchdog, a0f3dc0) — the silent blackout that hid the evidence.
> - **Gate central swapped** (255d83f): `ble_trace.py --require att-fine`
>   (raw pyobjc) replaces bleak-in-TCC-bundle (`arachnid gatt`); macOS stack
>   windows where bluetoothd accepts the LL link but never drives ATT are
>   aggravated by the bundle identity — see docs/MAC_BLE_HOST.md §4.
> **Still open within P2:** the SMP/pairing leg (work items 2–4 below — legacy
> Just Works on a live link, encrypted-access enforcement, bond-store rework)
> and the reboot-reconnect criterion. The connect+discovery leg is verified;
> pairing is the remaining sub-item (ble_trace does not pair yet).

**Entry:** P1 exit green.

**Work:**
1. Connection parameters: on `MINI_BLE_EVT_CONNECTED`, drive
   `hci_le_conn_update` (15–30 ms, latency 0, timeout 600), `hci_le_set_phy`
   (2M-capable) and data-length negotiation — parity with
   `s_connection_config`.
2. Encrypted-access enforcement: honor `GATT_PERM_READ_ENC`/`WRITE_ENC` in the
   Read/Write handlers and return `ATT_ERR_INSUFFICIENT_ENC` (0x06) when the
   link is not encrypted; track encryption state from the LE LTK Request /
   encryption-complete events (miniBLE currently auto-replies with a zero LTK
   at `miniBLE.c:166-175`).
3. Legacy Just Works pairing flow on a real connection: pairing request →
   confirm → random → STK, then the LE Encrypt Info / Master ID exchange and
   the peripheral's `hci_le_ltk_reply` answer when the master starts encryption
   (`hci_mini.h:61-62` — there is no `hci_le_start_encryption`; the peripheral
   replies, it does not initiate); surface a pairing-complete/security event to
   the app.
4. Bond persistence: rework `src/bond_store.c` from the `ns_ble_event_t`
   interface to a host-agnostic interface (a small `ble_host_events` struct or
   a `bond_store_handle_evt()` with the same fields), keep the MRAM dual-slot
   format unchanged (it is the on-disk contract), and feed it from miniBLE
   events. Persist the LTK and restore it on reconnect (LTK request path).
5. Keep the "boot restores the latest complete snapshot before advertising"
   behavior from `BLUETOOTH.md` §GATT peripheral.

**Exit criteria (HIL):** `make ble-hil-test` passes **twice**: pair + exercise
encrypted GATT, then reset/power-cycle the board and prove the persisted bond
reconnects and encrypted Command access still succeeds (the exact
reboot-reconnect criterion `BLUETOOTH.md:225-228` documents for Cordio).

**Host-test gate:** pairing flow against the mock with encryption-state asserts;
bond-store round-trip through the host-agnostic interface (reuse
`test_bond_store_format.c`); LTK-restore-on-reconnect test.

### P3 — Cordio removal

**Entry:** P2 exit green.

**Work:**
1. Delete the Cordio sources from the BLE build: `cmake/Bluetooth.cmake`
   reworked to build only miniBLE + the radio transport; `ns_ble.c`, WSF, uECC,
   OpenAMP, `hci_drv_510L_radio.c`, `ports/cordio/*` no longer linked.
2. Reclaim flash/SRAM: record `size-ble` before/after; remove `s_wsf_pool`
   (8 × 16 B + 4 × 32 B + 6 × 64 B + 14 × 512 B ≈ 7.7 KiB, plus pool
   descriptors) and the OpenAMP buffers from BSS. Re-verify the FreeRTOS heap
   budget (ns_ble used `pvPortMalloc`; miniBLE is no-malloc).
3. Remove the `-include nsx_ble_compat.h` forced include (Cordio-only).
   **Keep** `sbrk.c`: it is the bounded heap the *app* needs — the dr_mp3
   decoder (`audio_player.c` → `drmp3__malloc_default` → `malloc`) allocates
   in both hosts, and dropping it HardFaulted the miniBLE P0 image (imprecise
   bus error in `_malloc_r`).
4. Run the full suite: `make test` (host), `make build-ble`, `make ble-hil-test`,
   `make sbom` (inventory must show no cordio/openamp/uecc).

**Exit criteria (HIL):** full `ble-hil-test` green on the Cordio-free image,
including the P2 reboot-reconnect criterion; `arm-none-eabi-nm` on the BLE ELF
shows no Cordio/WSF/ns-ble symbols; flash/SRAM deltas recorded in STATUS.md.

### P4 — Feature work (LE Audio, extended advertising)

**Entry:** P3 exit green.

**Work:**
1. LE Audio wiring per `BLE_LE_AUDIO_UNICAST.md`: CIG lifecycle driven from the
   runtime (ASE CP → `hci_le_set_cig_params` → CIS established → streaming),
   LC3 encode/decode on the M55, ISO SDU ring → `iso_codec_ops_t` →
   `codec_backend_*` → AIC3204.
2. Add ISO/CIS events to `mini_ble_evt_type_t` (`miniBLE.h:24-40` has BR/EDR
   events but no ISO events — `BLE_LE_AUDIO_UNICAST.md` §5.3).
3. Extended advertising only if a feature needs it (encoders exist, event
   handling does not).
4. Optional hardening: scan-result surfacing (`HCI_LE_ADV_REPORT`), full ASCS
   §3.6 edge cases.

**Exit criteria (HIL):** LE Audio control-plane test (Bleak: discover PACS/ASCS,
write Config ASE / Start / Stop / Release, assert Sink ASE notifications) per
`BLE_LE_AUDIO_UNICAST.md` §6.2; end-to-end data plane when a real LE Audio
source peer is available.

---

## 4. Risks

1. **The raw-register transport never ran on hardware — resolved by the P0
   pivot.** The hand-rolled RPMsg/vring `radio_mini.c` was abandoned during
   bring-up (the controller never signaled IPCINIT; top-of-doc "Transport
   decision"), and the P0 transport is the Ambiq driver reuse, which **has**
   run on hardware (HIL PASS, commit `da7c3be`). The SHM-magic `0xA86E`-vs-
   `0xA870` concern is moot for that path; the J-Link spike confirmed the
   flashed CM4 image contains the `0xA870`/`0xA871` encodings. Residual risk:
   the adapter's host-test coverage is the mock (`tests/host/CMakeLists.txt:
   108-133`), so host regressions in `radio_mini.c` need HIL re-runs.
2. **HCI event-handling differences.** Cordio's DM consumes a broad event set;
   miniBLE's `hci_evt_handler` handles a small subset and **drops everything
   else silently** (default case in `miniBLE.c:177-180` forwards only to the
   SMP/ISO hooks). Unhandled events (ENC change 0x08, CONN UPDATE 0x03, PHY
   UPDATE 0x06, DATA LEN 0x07, NUM COMP PKTS 0x13, ADV REPORT 0x02) can stall
   controller state machines or hide link-quality regressions. Enumerate the
   full event set the controller can raise and add explicit cases.
3. **GATT attribute handle stability.** The desktop/iOS clients may cache
   handles. miniBLE's layout is `service_handle + i` with contiguous handles
   (`gatt_mini.c:70-91`); the Cordio service used base `0x0800`. Reproduce a
   stable layout or ensure clients re-discover (Bleak re-discovers per
   connection; still, keep handle assignment deterministic and documented).
4. **SMP feature parity.** Legacy Just Works works; SC does not (§2.11); the
   Command characteristic's encrypted-access enforcement does not exist on
   miniBLE (§2.4); LTK persistence is absent (§2.10). The HIL's encrypted
   readback and the reboot-reconnect bond test are the enforcement mechanism —
   do not declare P2 done without them.
5. **Memory footprint.** Cordio+ns-ble+OpenAMP+uECC is heavy (WSF pool
   ~7.7 KiB + OpenAMP vring/buffer BSS); miniBLE is much smaller but the
   change in allocation style (pvPortMalloc → static) and the removal of
   `sbrk.c`/`nsx_ble_compat.h` must not break the FreeRTOS heap accounting.
   Record size deltas at P3.
6. **The transport is single-instance.** Only one host can own the RPMsg/vring
   window. There is no "Cordio and miniBLE side by side" state; the P0 switch
   must be a hard build-level cut (option defaulting to `cordio` during the
   migration, flipping to `miniBLE` at P0, deleting the Cordio path at P3).
7. **HIL marker coupling.** `tools/hil_test.py` greps for the exact Cordio-era
   printf. If the miniBLE path cannot emit the same string, the test script
   must change in the same commit as the P0 switch — never a commit later.
8. **KDP stream timing.** Notify cadence (10 ms chunk period) and MTU sizing
   are tuned for the Cordio notify handler (`ble_peripheral.c:49-76,192-204`).
   miniBLE's unconditional notify + missing MTU event would either flood the
   link or leave `kdp_stream` at the 23 B minimum; **addressed by P1** — the
   MTU plumbing (§2.15 DONE) and CCCD gating (§2.5 DONE) landed, and the drain
   is batched with back-pressure (`src/ble_mini_kdp.c`).
9. **Advertising name contract (resolved 2026-08-14).** The name is `KIN Media`
   (`s_service.name`, `tools/ble_gatt_test.py` `DEVICE_NAME`, `tools/hil_test.py`
   marker). miniBLE advertises the same name (`BLE_MINI_HOST_NAME`). Do not
   introduce a second client-facing name.
10. **BR/EDR surface is exploration-only.** The classic components are
    link-tested, not behavior-tested; do not count them as runtime capability.

---

## 5. Success criteria — "migration complete"

Measurable, all required:

1. **Cordio-free image:** `make build-ble` links zero Cordio/WSF/ns-ble/uECC
   sources; `make sbom` inventory confirms it; `arm-none-eabi-nm` on the BLE
   ELF matches no Cordio symbols. (The Ambiq OpenAMP transport stays for
   P0–P2; its removal is a post-P2 stretch, not a P3 gate.)
2. **Full HIL parity:** `make ble-hil-test` passes on the miniBLE image —
   RTT markers, GATT discovery, Status read + notify, encrypted Command
   readback — **and** the reboot-reconnect bonded-session run passes (P2 exit
   re-run at P3).
3. **Host suite green:** `make test` passes with `tests/test_miniBLE.c`
   extended to cover every new path (advertising data, KDP service discovery,
   CCCD gating, MTU event, encrypted-perm enforcement, bond persistence,
   connection parameters).
4. **Resource deltas recorded:** flash and SRAM numbers for the Cordio image vs
   the miniBLE image captured at P3 and recorded in STATUS.md; the BLE task
   stack still fits (2048 words) with headroom.
5. **Feature runway real:** the LE Audio layer is the runtime host's, and the
   P4 wiring (CIG lifecycle in the runtime, LC3 on the M55, ISO → audio
   pipeline) has an approved engineering spec (`BLE_LE_AUDIO_UNICAST.md`) with
   the P4 HIL exit defined, even if the final end-to-end data-plane gate waits
   for a source peer.
6. **Docs reconciled:** BLUETOOTH.md and BLE_LE_AUDIO_UNICAST.md describe
   miniBLE as the runtime host with the migration in progress (this document);
   STATUS.md's LE-Audio/BLE-host rows match the new direction.
