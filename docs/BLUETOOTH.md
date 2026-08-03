# Bluetooth LE

This template contains a complete bare-metal BLE peripheral path for the
Apollo510D Lite:

```text
application GATT service
  -> Ambiq ns-ble wrapper
  -> Cordio host (GAP, ATT/GATT, L2CAP, SMP, LE Secure Connections)
  -> HCI over OpenAMP/RPMsg static vrings
  -> Apollo510L IPC mailbox
  -> CM4 BLE controller firmware and integrated 2.4 GHz radio
```

There is no RTOS. The main loop calls `ap510_ble_poll()`, which drains radio
mailbox/RPMsg work and the cooperative Cordio WSF dispatcher. It then calls
`ap510_ble_idle()`, which performs an interrupt-safe pending-work check before
`WFI`. A 1 ms SysTick drives WSF timers.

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
version.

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
up to Cordio's three configured peer records: addresses, LTK/IRK/CSRK material,
security levels, client configurations, address-resolution state, and signing
counter.

## GATT peripheral

The firmware advertises as `AP510DL-BLE` and exposes:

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

`ports/miniBLE/` is a standalone LE host (HCI, GATT server, legacy SMP, and a
direct register-level RPMsg transport) built for the same controller. It is
host-tested (`tests/test_miniBLE.c`) but not yet linked into the firmware
image; Cordio remains the runtime host. The GATT layer supports 128-bit UUIDs,
long reads/writes, and indications, which are the prerequisites for the LE
Audio services (PACS/ASCS/BASS/TMAS).

The installed BTDM v1.4.0 controller is LE-only with full ISO support
(CIS + BIG) — LE Audio unicast and broadcast are reachable through it, while
classic audio and PAwR are not (see [STATUS.md](STATUS.md) for the complete
HCI feature surface).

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
  fail-closed mode transition and still requires Cordio to complete its real
  HCI reset sequence and report advertising before the hardware test passes.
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
flashes the application, waits for Cordio's real advertising-start indication,
discovers `AP510DL-BLE`, connects and pairs, validates the service layout,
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
