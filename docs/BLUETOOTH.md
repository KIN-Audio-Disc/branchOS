# Bluetooth LE

This template contains a complete bare-metal BLE peripheral path for the
Apollo510D Lite. miniBLE is the shipping host; `make build-ble`, `flash-ble`,
`ble-hil-test` and `size-ble` all use that bare-metal image (the Cordio tree is
preserved but is not the shipping target).

The SR1120 LE-UWB radio is a separate driver/protocol slice, not this BLE
controller path. Its fake-SPI host test covers framing only — see
[SR1120.md](SR1120.md) for what is proven and what the contradictory datasheet
leaves unverified (no range, throughput or ranging claims).

```text
application GATT service
  -> miniBLE host (GAP, ATT/GATT, L2CAP, SMP — the target runtime host;
     Cordio is being migrated out, see BLE_MIGRATION.md)
  -> HCI over OpenAMP/RPMsg static vrings (shared transport:
     am_devices_510L_radio.c + OpenAMP; radio_mini.c adapts miniBLE onto it)
  -> Apollo510L IPC mailbox
  -> CM4 BLE controller firmware and integrated 2.4 GHz radio
```

**Host direction (2026-08-10):** miniBLE replaces Cordio as the firmware's BLE
runtime host. The migration plan is [BLE_MIGRATION.md](BLE_MIGRATION.md); until
it completes, the image still runs the Cordio path described below.

The default image (`AP510_BLE_HOST=cordio`) is meant to run Cordio through a
`ble_task`. **That task is not in the shipped image, and its file is gone.**
`ble_task` was defined in `src/app_runtime.c` — the pre-port runtime that no
target compiled — which was deleted 2026-11-17; the tasks the image actually
creates are `ui` (`src/creative_runtime.c:62`), `native`, `library` and `usb`
(`src/system_tasks.c:140-148`), and none of them calls a BLE poll. So the
paragraph below is the design this repository carries, not a description of the
running firmware; wiring it is `template.transport-swap` in the workspace brief.
Where it says `ble_task` calls `ap510_ble_poll()`, read "the BLE task that does
not exist yet calls" — it drains radio mailbox/RPMsg work and the cooperative
Cordio WSF dispatcher, then `ap510_ble_idle()`, an interrupt-safe pending-work
check before `WFI`; the FreeRTOS 1 ms tick drives WSF timers. P0 of the
migration landed: with `AP510_BLE_HOST=miniBLE` the same task runs
`mini_ble_poll()` + `ble_mini_host_poll()` + `mini_ble_idle()` on the miniBLE
host (`src/app_runtime.c:569-577`, a line range in the DELETED pre-port
runtime — kept as the design reference) and the image passes `make hil-test`
(see [BLE_MIGRATION.md](BLE_MIGRATION.md) P0 outcome).

## Transport source

Cordio host and the Apollo510L IPC/HCI transport are vendored under
`vendor/` (Ambiq SDK 5.2.0 and the Cordio tree). The M55 port replaces
FreeRTOS tasks, semaphores, event groups, sleeps, and allocation hooks with a
cooperative bare-metal port under `ports/cordio/`.

## Controller firmware

The CM4 controller binary is a signed Ambiq artifact and is not redistributed
by neuralSPOT or this template. Obtain the OTA from the Ambiq SDK/Content
Portal for Apollo510L. Version 1.4.0 is the reference controller installed and
reverse-engineered for this template; version 1.1.0 is the minimum accepted
version. The controller is dual-mode (BTDM): it supports both Bluetooth Classic
(BR/EDR with SCO/eSCO audio) and Bluetooth Low Energy (LE with ISO/CIS/BIG for
LE Audio). The host stack on the M55 (Cordio in the default image; miniBLE
when `AP510_BLE_HOST=miniBLE` — P0 landed) currently drives only the LE side.

With the EVB connected:

```sh
make ble-controller-check
```

If the controller is absent or old, install the vendor-supplied signed OTA:

```sh
make BLE_CONTROLLER_OTA=/absolute/path/cm4_btdm_v1p4p0_ota.bin \
     ble-controller-install
make ble-controller-check
```

Installation stages the OTA at `0x00522000`, writes the Ambiq OTA descriptor at
`0x00520000` (a free, page-aligned MRAM page — the descriptor must go through
the flash loader, not a raw write), triggers the ROM installer via
`OTAPOINTER` + SW-POI reset, and verifies INFO1 after reset. The tool validates
the target, staging bounds, pinned DFP flash loader, descriptor, and staged
bytes before reset. The descriptor page was moved off `0x0043c000` because that
address collides with the application image, and ProgramPage calls are padded
to full aligned chunks because the DFP 1.6.0 FLM silently under-writes
non-16-aligned byte counts. It never substitutes an unsigned controller.

The application linker and flash utility reserve `0x00520000..0x005fffff`, so
normal `make flash` cannot overwrite the OTA descriptor, staging, bond-storage
reserve, or the installed controller at `0x00594000..0x005fffff`.

`0x00590000..0x00594000` is the application-owned BLE bond-store reserve
(`AP510_BOND_STORE_*`). Two alternating 1 KiB slots at `0x00590000` and
`0x00592000` (each its own 8 KiB MRAM erase sector) carry a generation, payload
length, CRC32, and commit marker. Updates write and verify the inactive slot,
with its commit word programmed last, so an interrupted write leaves the
previous generation usable. The journal contains the local identity keys and
up to the host's three configured peer records (Cordio today; the format is the
on-disk contract the miniBLE migration keeps): addresses, LTK/IRK/CSRK material,
security levels, client configurations, address-resolution state, and signing
counter.

## GATT peripheral

The firmware advertises as `KIN Media` and exposes:

| Item | UUID / behavior |
| --- | --- |
| Custom service | `19b10000-0000-537e-4f6c-d104768a1214` |
| Status | `19b10000-1001-537e-4f6c-d104768a1214`; read and 1 Hz notify |
| Command | `19b10000-1002-537e-4f6c-d104768a1214`; encrypted read/write, 20 bytes |
| Device Information | Manufacturer, model, firmware, hardware, PnP ID |

The preferred ATT MTU is 247, requested data length is 251 octets, preferred
connection interval is 30–50 ms, and TX power is +4 dBm.

The command characteristic requires LE Secure Connections encryption and the
stack supports bonding/key distribution. With no trusted display or keypad on
the EVB, the default association is Just Works: traffic is encrypted, but the
link does not provide MITM authentication. On first boot, the firmware obtains
the local IRK and CSRK from the Apollo510L PUF entropy source and commits them
to the journal. Successful pairing/security and CCC changes snapshot Cordio's
database, and boot restores the latest complete snapshot before advertising.

Bond keys are stored as plaintext in application MRAM, as they are in Cordio's
database while running. A production device must configure Ambiq debug/readout
protection and define its authenticated bond-reset policy as part of product
provisioning. The template does not silently erase bonds when a journal is
malformed; Bluetooth initialization reports an error instead.

## miniBLE host stack

`ports/miniBLE/` is a standalone LE host (HCI, GATT server, legacy SMP, an
LE Audio host layer, classic BR/EDR host components, and a thin adapter over
the Ambiq radio transport) built for the same controller. It is host-tested
(`tests/test_miniBLE.c`). **miniBLE is the target runtime host and is now
linked into the firmware image behind `AP510_BLE_HOST=miniBLE` (P0/P1 of the
migration, see [BLE_MIGRATION.md](BLE_MIGRATION.md))** — Cordio remains the
default runtime host until the migration completes (Cordio removal, P3).

### LE Audio readiness (honest assessment)

miniBLE is a **host-tested** LE Audio foundation, not a working LE Audio stack
in the firmware. The LE Audio host layer (PACS/ASCS service tables, the ASE
state machine, CIG/ISO/LC3) compiles into the miniBLE image and is initialized
by `mini_ble_init()` (`miniBLE.c:386-388`), but it is **not wired into the
runtime data plane** — no CIG lifecycle drive from the runtime, no LC3 on the
M55, no ISO routing into the audio pipeline; that is Phase 4 of the migration
(see [BLE_MIGRATION.md](BLE_MIGRATION.md)). The engineering plan for unicast
CIS is [BLE_LE_AUDIO_UNICAST.md](BLE_LE_AUDIO_UNICAST.md); the summary:

- **CIS unicast: HCI primitives + a host-tested host layer.** The ISO host-HCI
  opcodes (0x204B LE Set CIG Parameters, 0x204D LE Create CIS, 0x204F/0x2050
  accept/reject CIS request, 0x2052/0x2053 setup/remove ISO data path), the
  PACS/ASCS service tables, an **ASCS v1.0 §3.6 ASE state machine using the
  spec's Table 3.6 opcode set and Table 3.7 response codes** — the Control
  Point response is transmitted as an ATT indication and the Sink ASE notifies
  after every state change (`le_audio_services.c`) — **CIG lifecycle
  tracking** (`mini_cig.c`), an **ISO SDU ring plus CIS Request/Established/
  Terminated LE Meta handling** (`mini_iso.c`; CIS Established drives the sink
  ASE Enabling → Streaming), **HCI ISO (0x05) packet routing into the SDU ring**
  (`hci_mini.c`), and an **LC3 codec vtable** (`lc3.c` + `iso_codec.h`) all
  exist at host-test level. Still missing for a real stream: the full ASCS
  §3.6 edge cases (Config ASE and Start 0x02, reconfiguration from later
  states, server-initiated Receiver Start Ready, codec/metadata validation),
  the CIG lifecycle in the runtime host, LC3 on the M55, and firmware routing
  of ISO SDUs into the audio pipeline.
- **BIG broadcast: blocked by controller framing.** BIG Create Sync /
  BIG Terminate Sync are controller ISO/system-table commands (0x5ce50 slot
  dispatch / RAM system requests), a different dispatch path from host HCI.
  The encoders in `hci_mini.c` are kept **for reference only** and must not be
  sent over the host HCI path, so miniBLE cannot drive broadcast BIG receive
  with host HCI framing.
- **Security: legacy SMP (Just Works) with an LESC DHKey hook.** `smp_mini.c`
  implements the legacy confirm/STK flow with TK=0. `SMP_AUTH_SC` is defined
  in `smp_mini.h` and `smp_mini_handle_le_meta()` now has a DHKey Complete
  hook, but there is no P-256/DHKey exchange — LE Secure Connections are still
  unavailable.
- **Classic BR/EDR: host-tested components, not a firmware target.** miniBLE
  now carries host-tested classic host components — L2CAP-classic
  (`l2cap_classic.c`), SDP client (`sdp_client.c`), AVDTP (`avdtp.c`), AVRCP
  target (`avrcp_target.c`), SBC codec (`sbc.c`), and A2DP sink (`a2dp_sink.c`)
  — wired into miniBLE's init and ACL path (CIDs 0x0001/0x0019/0x0017) for
  exploration. They are **host-test-only**: Cordio (the runtime host) is
  LE-only, and no BR/EDR host runs in the firmware image.
- **No extended advertising / periodic advertising / PAST / CTE / vendor HCI.**
  miniBLE implements legacy advertising (0x2006/0x2008/0x200A), scanning
  (0x200B/0x200C — scan results are not surfaced: `hci_evt_handler` has no
  `HCI_LE_ADV_REPORT` case), connection (0x200D), PHY set (0x2032), connection
  update (0x2013), and read remote features (0x2016). Extended advertising
  (0x2036–0x203F), PAST/CTE (0x207B–0x207F), and vendor HCI (0xFCxx) are not
  implemented. BR/EDR *controller* commands (OGF 1–6) remain out of scope for
  the LE host; the classic components above are the miniBLE exploration
  surface.

The installed BTDM v1.4.0 controller is **dual-mode** (BR/EDR + LE) with full
ISO support (CIS + BIG) — the *controller* is capable of all of the above. At
the host level, miniBLE now carries host-tested LE Audio and classic BR/EDR
components (see above), and the miniBLE host is linked into the firmware image
behind `AP510_BLE_HOST=miniBLE` (P0/P1); the **default runtime is still
Cordio (LE-only) while the miniBLE migration is in progress (see
[BLE_MIGRATION.md](BLE_MIGRATION.md))** — the LE Audio and classic layers are
not yet wired into a runtime data plane. Classic BR/EDR (SCO/eSCO, SSP, role
switch, page
scan, inquiry) needs a BR/EDR host stack on the M55 to be usable from the
device; Cordio provides none. PAwR is not supported (see
[STATUS.md](STATUS.md) for the complete HCI feature surface).

## Source and license provenance

- Cordio host, Ambiq wrappers, and uECC come from the vendored
  `vendor/ambiq-sdk-5.2.0` / `vendor/cordio` trees (the lockfile +
  `sync_ble_deps.py` workflow and its `patches/ble` overlays were absorbed
  into the vendor tree during the vendor migration).
- The Apollo510L radio/HCI transport targets the installed type-3 v1.4
  controller; its raw image is extracted to
  `artifacts/radio/cm4_btdm_v1p4p0_raw.bin` and reverse-engineered in the
  `ap510l_cm4` Ghidra project.
- The M55 maps the dedicated RPMsg shared-memory window as normal
  non-cacheable memory. The wrapper temporarily disables the MPU before
  installing that region because Apollo510L can enter the application with
  the MPU already active; Ambiq's MPU configuration calls otherwise reject
  the update and leave the vrings cacheable.
- The installed type-3 v1.4 controller retains the public system-request
  framing and `SET_RSS_OPMODE` operation. The application keeps that
  fail-closed mode transition and still requires the runtime host (Cordio in
  the default image; miniBLE behind `AP510_BLE_HOST=miniBLE`, P0 landed) to
  complete its real HCI reset sequence and report advertising before the
  hardware test passes.
- The RPMsg/OpenAMP layer in that snapshot retains its upstream license
  notices. The local WSF scheduler, timer, and compatibility shims are
  project-owned BSD-3-Clause code.

Run `make sbom` after a build to inventory the linked application inputs. The
ignored transport checkout is reproducible with `make ble-sync` and verified
against the pinned commit before patches are applied.

## Validation

Software verification:

```sh
make build-debug
make build-release
make test
arm-none-eabi-nm build/gcc-debug/ap510dl_template | \
  rg 'xTask|vTask|xSemaphore|FreeRTOS|pvPortMalloc|vPortFree'
```

The final command must produce no matches. Hardware completion additionally
requires a connected J-Link and host BLE adapter. The combined hardware test
flashes the application, waits for the runtime host's real advertising-start
indication (Cordio default, or miniBLE behind `AP510_BLE_HOST=miniBLE`), discovers
`KIN Media`, connects and pairs, validates the service layout,
receives a status notification, then writes and reads back the encrypted
fixed-length command characteristic:

```sh
make ble-hil-test
```

The host test runs pinned Bleak 3.0.2 through `uv`, selecting the native backend
for the host OS without changing the project's cross-platform developer lock.
The first run may download that isolated test environment. macOS initiates
pairing when the encrypted command is accessed; accept the system pairing
prompt if one appears. Run the test again after resetting or power-cycling the
board to prove that the persisted bond reconnects and encrypted access still
succeeds.
