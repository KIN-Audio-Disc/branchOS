# BLE ownership plan

This document records where each BLE layer comes from today, what can be owned
locally, and what cannot be owned without a vendor licence. It is a planning
document; it does not change the build.

## What we actually have

| Layer | Source today | Ownable? |
| --- | --- | --- |
| BLE host | `ports/miniBLE/` + `src/ble_mini_host.c` — repo-owned C11, no HAL/OpenAMP/Cordio dependency (`ports/miniBLE/CMakeLists.txt:29-31`, `cmake/Bluetooth.cmake:1-3`) | **Yes, already** |
| Host↔CM4 transport | First-party `ports/miniBLE/transport/` (OpenAMP/libmetal/RPMsg + Apollo510L radio driver), patches folded in; hashed by `config/ble-artifacts.json` | **Yes — done** (route 1) |
| CM4 BTDM controller | Extracted raw image `artifacts/radio/cm4_btdm_v1p4p0_raw.bin`, SHA `75fa468a…`; descriptor says "extracted read-only from EVB J-Link probe", not an original signed OTA container (`artifacts/radio/cm4_btdm_v1p4p0_raw.json:3,9-10`) | **No** — no source, build recipe, toolchain version or signing key in tree |

The controller is the real ownership boundary. `docs/BLUETOOTH.md:51-54`,
`README.md:241-243` and `docs/BLE_MIGRATION.md:71-75` all say the signed
controller artifact comes from the Ambiq content portal and is not
redistributed. The vendor `firmware_updates/cm4_ble_updates/` tree contains
J-Link/OTA scripts and `history.txt` only; the sole SDK revision hint is
`release_sdk5_2_a_1_1-c2486c8ef` in one script, not a compiler or source tree.
Both installed images (v1p3, v1p4) were extracted from the board, not built
here. The fully named Ghidra database and the cited
`docs/BLE_BRINGUP_INVESTIGATION.md` are absent locally.

## Past resources and what they mean

- **Cordio/WSF** was added historically as `vendor/cordio` and AmbiqSuite's
  `third_party/cordio` (Arm/Packetcraft, Apache-2.0, based on
  `packetcraft-inc/stacks` `86372d84…`). It was host-only: Cordio's BLE host +
  profiles + WSF cooperative scheduler. WSF was removed because it was a
  second scheduler alongside the bare-metal/RTIC runtime; `wsf_os.c` and
  `wsf_timer.c` provided handler/event dispatch and a SysTick timer queue.
  Only the Ambiq 510L HCI radio driver remnants remain
  (`vendor/ambiq-sdk-5.2.0/third_party/cordio/ble-host/sources/hci/ambiq/510L_radio/`).
- **miniBLE** is our own replacement host: HCI, ATT/GATT, legacy SMP,
  connection parameters, plus host-tested LE Audio and BR/EDR exploration
  layers. It is explicitly LE-only in the compiled firmware
  (`docs/BLUETOOTH.md:45-59`); extended/periodic adv, PAwR, vendor HCI, MITM
  SMP and a linked BR/EDR host are still absent.
- **OpenAMP/static vrings** is already source-visible. The snapshot's only
  material differences from the native AmbiqSuite 5.2 copy are a reciprocal
  `peer_bound` handshake in `ipc_rpmsg_static_vrings.c` and an include rename
  in `libmetal/lib/device.c`. Six local patches supply the bare-metal driver,
  HCI counters, NVDS/MAC setup and PRIMASK mutex/sleep shims. The earlier
  static-SHM shortcut is gone: the host now sends the full A870 config request
  path. Licences are BSD-3-Clause (libmetal, Ambiq), Apache-2.0 (ipc_service)
  and BSD-2-Clause (virtio); notices must be preserved.
- **Ambiq Zephyr** (`AmbiqMicro/ambiqzephyr`, Apache-2.0 host side) has an
  open HCI-RAW-over-IPC driver and DTS using OpenAMP static vrings with
  mailbox channels 0/1 (HCI) and 2/3 (RSS vendor requests). It configures the
  controller via vendor HCI opcodes — it does **not** implement the controller.
- **Packetcraft `stacks`** has Apache-2.0 host *and* controller source, but its
  link layer targets nRF52840; there is no Apollo510 radio/PHY port.
- **nsx-cordio / nsx-ble** (v5.2.33) are host-only Cordio modules; their
  manifests say 510L/330P IPC radio transports remain follow-up work.

## Why "build our own" has a hard limit

Public material gives us a complete host and a complete transport, but **not**
the radio-subsystem firmware. AmbiqSuiteC 5.2.0 for Apollo510L includes a CEVA
component under separate terms; the BSD-3 AmbiqSuite EULA does not grant
rights to republish that firmware. The Zephyr route still consumes a radio
image blob (`components/bluetooth/ble_fw_image.h`). Therefore:

- full control of the host, transport, build and dependency graph is achievable
  now;
- full source ownership of the CM4 controller requires an Ambiq/CEVA licence
  or a different radio platform. Rewriting the transport alone cannot fix the
  missing controller — the installed raw image may be a non-SDK v1p4 variant,
  while the official CEVA SDK v1.4 OTA and its host driver support the
  five-word A870/A871 SHM-config channel. Flashing that signed image is the
  next owner-gated experiment; its fixed h4tl slot is not on the M55 bus (see
  `docs/BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md`). The endpoint-bind
  protocol itself is *not* Ambiq-specific: Zephyr's validated Apollo510dL
  board uses the same `ipc_rpmsg_static_vrings`, endpoint name `"am_ipc"`,
  704-byte buffer and IRQ 17/18 wiring. What is missing is the controller's
  SHM-config receiver, which is binary-side and cannot be added from the host.

## Routes

1. **Own the upper layers (recommended).** Absorb the 18 OpenAMP/libmetal files
   and the radio driver into first-party source, fold the six patches in as
   normal code, keep RTIC + miniBLE as the runtime, and treat the controller
   as a contracted vendor binary with a documented version/acceptance test.
   This removes the sparse snapshot and patch chain without changing the
   architecture.
2. **Adopt the Ambiq Zephyr host.** Gains Apache-2.0 HCI-RAW IPC and vendor
   setup, but replaces RTIC as chief orchestrator — a large architecture
   change for no controller-source gain.
3. **Licence/own the controller.** Only route that gives literal full-source
   ownership; requires an external Ambiq/CEVA agreement or a different radio.

## Route 1 status

Done: the post-patch OpenAMP/libmetal tree and Apollo510L radio driver are
first-party under `ports/miniBLE/transport/` with `NOTICE.md`; `cmake/Bluetooth.cmake`
no longer reads the sparse snapshot; the six `patches/ble/` files are deleted;
`tools/sync_ble_deps.py` now fetches only the vendor controller update scripts;
`config/ble-artifacts.json` plus `tools/check_ble_artifacts.py` pin the owned
transport bytes and the controller descriptor, with a negative-control test in
`tests/test_ble_artifact_pins.py`.

Host preparation landed and **proved sufficient**: the five-word
`{0xA870, 3, shm_addr, shm_size, 704}` request is sent before
`ipc_service_open_instance()`, the `AP510_NO_SHM_CONFIG_HANDSHAKE` shortcut is
gone, and the 500 ms wait is unchanged. With the **unchanged** installed
controller (SHA `75fa468a…`) the board now reaches `stage=6 ready`,
`radio=0`, `opmode=0` and advertises as `KIN Media`. No controller replacement
was needed; the CEVA SDK was valuable as protocol evidence, not as a new image.

Still owner-gated: commit the untracked `rust/rtic/` tree and resolve the
unrelated storage/audio/display faults seen in the same boot log.
`check-ble-artifacts` reports the controller SHA from the descriptor and
verifies the bytes whenever the gitignored `.bin` is present.
