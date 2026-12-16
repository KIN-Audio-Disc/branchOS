# BLE migration — Cordio → miniBLE (HISTORICAL)

Status: **superseded**. miniBLE now ships in the one scheduled image described
by the FINAL STATE of `docs/RTIC_ADR.md` (integration 1: one image with
miniBLE, CDC and the bond store). `AP510_ENABLE_BLE` and the second BLE ELF no
longer exist; this document is kept as the record of how the migration was
made, not as current build or runtime guidance.

Current status (2026-12-16): miniBLE is the **sole host**, the transport is
first-party under `ports/miniBLE/transport/` (no sparse snapshot or patch
chain), and Cordio/WSF are retired. BLE HIL is **solved** with the unchanged
installed controller (SHA `75fa468a…`): the five-word A870 request reaches
`stage=6 ready`, `radio=0`, `opmode=0`, `adv=1` as `KIN Media`. The next
roadmap stop is LE Audio. Sections 1–6 below are the dated migration record.

## 1. Runtime rule: bare metal, no legacy scheduler (historical stage)

The historical BLE-only image was bare metal: miniBLE replaced Cordio without
adding a second scheduler. That mechanism was folded into the one RTIC image —
there the four hardware tasks (native IRQ 92, UI SysTick 30 Hz, library STimer
compare0 4 Hz, USB IRQ 95) are the only pollers, and the PRIMASK/CMSIS-DWT
mechanisms survive as the one KDP lock owner and the DWT millisecond clock.
No legacy scheduler headers, `task.h`, `xTask*`, `vTask*`,
`pvPortMalloc` or `vPortFree` symbol is linked today. `HOST-ONLY` remains a
hardware-test boundary, never a substitute for a linked image.

The historical build enforced this on the linked ELF: `make build-ble-miniBLE`
required `g_mini_ble_health`, `ble_mini_host_poll()` and `mini_ble_idle()` in
`arm-none-eabi-nm` output and rejected the forbidden symbols above. That make
target now aliases the single gcc-debug build, so no separate BLE ELF is
produced; symbol presence in the one image is checked by `make symbols`
against `config/image-symbols.json`.

`ports/miniBLE/libmetal_baremetal/` carries repo-owned shadow libmetal headers
and `libmetal_baremetal.c` (cooperative single-owner mutex, CMSIS PRIMASK IRQ
helpers, `nsx_delay_us()` sleep, system/cache/IO hooks). The pinned OpenAMP and
radio trees are compiled unmodified; none of their legacy scheduler system-port files
are linked. `src/kdp_lock.c` supplies the KDP critical section with
`__disable_irq()`/`__enable_irq()` in place of the legacy scheduler variant.

## 2. Transport: reuse OpenAMP and static vrings

The HCI path stays the proven one: `am_devices_510L_radio.c` over the OpenAMP
static-vring RPMsg backend and the Apollo510L IPC mailbox. `radio_mini.c`
adapts miniBLE's H4 framing onto that driver; it calls
`am_devices_510L_radio_poll()` and `am_devices_510L_radio_work_pending()`
rather than yielding to an RTOS task. The shared-memory window remains the
MPU-mapped, non-cacheable `AM_SHARED_RW` vring buffer. No raw vring
reimplementation, no legacy scheduler IPC task, and no retired WSF/HCI sources
are linked (`cmake/Bluetooth.cmake` owns the `ap510_ble_transport` source list).

## 3. Runtime scope: LE only

The shipping host is LE-only: legacy advertising, scanning, connection,
ATT/GATT, the KDP mirror characteristics, and legacy SMP Just Works pairing
with persisted bonds. The controller is dual-mode and LE Audio capable, but
host-tested LE Audio (ISO/CIS, PACS/ASCS, LC3) and the classic BR/EDR
components in `ports/miniBLE/` are exploration surfaces, not a firmware data
plane. Extended/periodic advertising, PAST/CTE, vendor HCI, PAwR and a BR/EDR
host remain out of scope for this image.

## 4. Bond store is an on-disk contract

`0x00590000..0x00594000` is the application-owned MRAM reserve. Two
alternating 1 KiB slots at `0x00590000` and `0x00592000` carry a generation,
payload length, CRC32 and commit marker; the commit word is programmed last so
an interrupted write leaves the previous generation usable. The journal's
addresses, local LTK/IRK/CSRK and up to three peer records (keys, security
level, CCC, address resolution, signing counter) are the on-disk format the
migration keeps. `src/bond_store.c`, `src/bond_store_core.c` and
`src/bond_store_format.c` are compiled into the miniBLE image;
`ble_mini_host_init()` restores the snapshot before advertising and serves
`MINI_BLE_EVT_LTK_REQUEST` from it. A malformed journal is reported, not
silently erased.

## 5. Controller requirement

The installed controller is the type-3 **BTDM v1.4.0** image extracted
read-only from the EVB (`artifacts/radio/cm4_btdm_v1p4p0_raw.bin`, reverse-
engineered in the `ap510l_cm4` Ghidra project). v1.4.0 is the requirement for
this host path; the older v1.1.0 floor in `docs/BLUETOOTH.md` is not a
substitute. The host keeps the fail-closed RSS opmode transition and the real
HCI reset sequence. HIL was solved with this exact image (SHA `75fa468a…`)
once the host sent the five-word request — no controller replacement was
needed. Installing a signed controller OTA remains a provisioning action:

```sh
make BLE_CONTROLLER_OTA=/absolute/path/cm4_btdm_v1p4p0_ota.bin ble-controller-install
make ble-controller-check
```

## 6. Gates and hardware-only checks

Software gate (no probe), as recorded historically; the BLE-specific build
targets are now aliases of the one image, so `make ci` and `make symbols` are
the current gate:

```sh
# from the repository root
make check-generated
make test-c                 # test_miniBLE must pass
make build-ble-miniBLE      # alias of the one gcc-debug image
make size-ble               # alias using the same image
make ci
```

`make check-ble-artifacts` pins the first-party transport bytes; hardware rows
stay `HOST-ONLY` and remain the owner's.

Hardware completion needs a connected J-Link and a host BLE central, and is
never claimed by a container result:

```sh
make flash-ble
make ble-hil-test           # advertising, GATT, encrypted command, bond reconnect
make arachnid-ble ARGS="health"
python3 tools/ble_radio_health.py ...
make ble-controller-check
```

`ble_radio_health.py` / `arachnid-ble ARGS="health"` and all flash/debug
targets require elevated hardware access; a sandbox failure to open the probe
is not a firmware verdict.

Hardware completion was demonstrated on 2026-12-16: `stage=6 ready`,
`radio=0`, `opmode=0`, `adv=1` as `KIN Media`, 14 HCI command-completes and no
HCI errors with the unchanged controller. Evidence:
[2026-12-15 radio status](BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md).
