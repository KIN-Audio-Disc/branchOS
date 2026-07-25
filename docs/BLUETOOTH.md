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

## Fetch the transport source

NSX supplies current Cordio host and wrapper sources. Public Apollo510L IPC
transport sources currently come from the pinned neuralSPOT commit
`9eb45d1d48017e5ce9cfc7249a4f6ecad4fd40f5` and are patched locally to replace
FreeRTOS tasks, semaphores, event groups, sleeps, and allocation hooks with a
cooperative bare-metal port.

```sh
make ble-sync
python3 tools/sync_ble_deps.py --check
```

The generated checkout is ignored. The revision, sparse paths, and all local
changes live in `tools/sync_ble_deps.py` and `patches/ble/`.

## Controller firmware

The CM4 controller binary is a signed Ambiq artifact and is not redistributed
by neuralSPOT or this template. Obtain `cm4_ble_v1p2_ota.bin` from the Ambiq
SDK/Content Portal for Apollo510L. Version 1.2.0 is the public reference used by
the transport; version 1.1.0 is the minimum accepted version.

With the EVB connected:

```sh
make ble-controller-check
```

If the controller is absent or old, install the vendor-supplied signed OTA:

```sh
make BLE_CONTROLLER_OTA=/absolute/path/cm4_ble_v1p2_ota.bin \
     ble-controller-install
make ble-controller-check
```

Installation stages the OTA at `0x00530000`, writes the Ambiq OTA descriptor at
`0x0043c000`, triggers the ROM installer, and verifies INFO1 after reset. The
tool validates the target, staging bounds, pinned DFP flash loader, descriptor,
and staged bytes before reset. If the last 8 KiB staging erase sector overlaps
the bond journal, the tool reads the journal first, restores it with the same
flash loader, and verifies the restoration before triggering the install. It
never substitutes an unsigned controller.

The application linker and flash utility reserve `0x00530000..0x005fffff`, so
normal `make flash` cannot overwrite staging, metadata, bond-storage reserve,
or the installed controller at `0x00594000..0x005fffff`.

`0x00593800..0x00593fff` contains the application-owned persistent bond
journal. Two alternating 1 KiB slots carry a generation, payload length, CRC32,
and commit marker. Updates write and verify the inactive slot, with its commit
word programmed last, so an interrupted write leaves the previous generation
usable. The journal contains the local identity keys and up to Cordio's three
configured peer records: addresses, LTK/IRK/CSRK material, security levels,
client configurations, address-resolution state, and signing counter.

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

## Source and license provenance

- Cordio host, Ambiq wrappers, and uECC come from the NSX lockfile-resolved
  modules under `modules/nsx-ambiq-sdk`.
- The Apollo510L radio/HCI transport is reconstructed from the exact public
  neuralSPOT revision recorded in `tools/sync_ble_deps.py`; the applied local
  patches remain visible under `patches/ble`.
- The M55 maps the dedicated RPMsg shared-memory window as normal
  non-cacheable memory. The wrapper temporarily disables the MPU before
  installing that region because Apollo510L can enter the application with
  the MPU already active; Ambiq's MPU configuration calls otherwise reject
  the update and leave the vrings cacheable.
- The installed type-3 v1.3 controller retains the public system-request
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
