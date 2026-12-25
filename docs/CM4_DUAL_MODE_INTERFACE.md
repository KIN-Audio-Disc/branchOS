# CM4 dual-mode controller: state machine and miniBLE interface

Plain-language summary: the Apollo510L has a second processor (CM4) that owns
the Bluetooth radio. Our application processor (M55) does not talk to the radio
directly — it sends short messages through shared memory and two mailbox
signals. miniBLE is our side of that conversation. The CM4 firmware is already
reverse-engineered; this document records what it does, which Bluetooth
features are reachable, and how the host binds today.

**Current status (2026-12-16): BLE HIL is SOLVED.** The *unchanged* installed
controller (SHA `75fa468a…`) plus a corrected host handshake reaches
`stage=6 ready`, `radio=0`, `opmode=0`, `adv=1`, advertising as `KIN Media`.
Earlier stage-3 / "no A870 receiver" findings below are kept only as dated,
retracted diagnosis. The next roadmap stop is LE Audio.

## Current bind — what changed

The fix was host-side, in the first-party transport under
`ports/miniBLE/transport/`:

- `ipc_shm_config_req()` now sends the full five-word request
  `{0xA870, 3, shm_addr, shm_size, 704}` on vendor channel 2 before
  `ipc_service_open_instance()` — matching the Ambiq/CEVA SDK host contract.
- The `AP510_NO_SHM_CONFIG_HANDSHAKE` static-SHM shortcut is gone; the 500 ms
  response wait is unchanged. No timeout was raised and no endpoint bind was
  skipped.
- The controller bytes were **not** changed: post-extract SHA-256 is still
  `75fa468a4540aaa68ead5069a30a7a86f3835df3d9a63014caeb059c23bf6c9c`. No OTA
  was needed for the fix. A signed OTA remains a provisioning action only.

Read-only `arachnid diag` after the corrected host build:

```text
[DIAG] init stage=6 (ready) status=0 radio_status=0 opmode_status=0
[DIAG] g_mini_ble_health: advertising=1 hci_events=14 cmd_cmpl=14 hci_err=0
[DIAG] ipc: ipc_notify_calls=16 ipc_notify_failures=0 ipc_mbox_irq_calls=17
           ipc_sync_responses=1 rss_opmode_req_status=0
[HIL] CMSIS-NN=PASS; BLE advertising started as KIN Media (bare metal)
[ARACHNID-DIAG] stage=6 radio=0 opmode=0 adv=1
```

Evidence and decision trail:
[2026-12-15 radio status](BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md),
[BLE ownership](BLE_OWNERSHIP_PLAN.md), [Bluetooth LE](BLUETOOTH.md).

Unrelated faults in the same boot log are outside this BLE fix and remain
open: storage/catalog unmounted (`LFS_ERR_IO`), AIC3204/I2S not bound,
display/GPU init failed, and the creative runtime stopped.

## What is installed

- Image: `artifacts/radio/cm4_btdm_v1p4p0_raw.bin` — BTDM = Bluetooth Dual Mode.
- Identity from `artifacts/radio/cm4_btdm_v1p4p0_raw.json`: image type 3,
  version `0x01040000`, mapped `0x00594000..0x005fffff`, SHA-256 `75fa468a…`.
  The on-board diagnostic agrees (`docs/BLE_DEBUGGING_PLAYBOOK.md:198`).
- v1.4.0 is the required host floor; the older `ap510l_cm4_ble_v1p3_raw.bin` is
  BLE-only v1.3.0, with its system-request handler at `0x57fc2` versus
  `0x57f6a` in v1p4. The image is extracted read-only from the EVB, not built
  here; it is the vendor boundary (`docs/BLE_OWNERSHIP_PLAN.md`).

**Evidence status (historical, 2026-12-15):** GhidraMCP 5.17.0 was installed in
the `ghidra_12.1.2` user profile and the GUI opened on project `ap510l_cm4`.
The v1p4 raw image was imported as `cm4_btdm_v1p4p0_raw.bin` (language
`ARM:LE:32:Cortex`) over its UDS socket. That fresh import has 297 functions,
while the project's older v1p3 program has 1,672; the fully named 1,748-function
v1p4 database is not present locally. Addresses not re-decompiled therefore
come from the exported RE database (`ghidra/function_export*.csv`), earlier
verified RE documents and SDK source. See `docs/CM4_NAMED_FUNCTIONS.md` for the
named-function map.

## Controller state machine (CM4 addresses)

The addresses below are the dated RE map of the controller, not a current
failure trail. They describe what the CM4 does once the host request is
accepted.

| Stage | Function / address | Trigger | Next | Failure evidence (historical) |
|---|---|---|---|---|
| Reset / vector | vector table `0x0`; `isr_reset 0x13e0`; `os_scheduler_start 0x4eee4` | CM4 boot | init-table walk (3)/(4), mailbox descriptor install | no descriptor → signals unmapped |
| Init / thread | `radio_ctrl_thread 0x454`, `radio_hw_init_and_register 0x4d8d4`, `radio_system_protocol_init 0x4dd68` | init walk | mailbox + HCI dispatch | init failure blocks every later stage |
| HCI reset | `msg_pump_1100 0x1e624` → `hci_group_binary_search 0x1fac4`; group table `0x5acf8`, OGF3/reset at `0x5b5d8`; `hciMsgProcessCmd 0x1d32c`, `hci_msg_dispatch 0x1de1c` | HCI Reset `0x0C03` | command-complete | M55 re-arms with `DmDevReset()` on CONN_DROP |
| RSS opmode | `radio_set_rss_opmode 0x4dda0`, `radio_system_request_handler 0x57f6a` | host SYS request | NP / NP_XO, then advertising | no response → status 2, readback `0xFFFFFFFF` |
| Mail / RPMsg | `ipc_mailbox_dispatch 0x4d544`; signal table `0x5cf70 = {A868,A869,-1,-1}`; `mbox_signal_dispatch 0x4d0d4`, `ipc_rpmsg_rx_callback 0x4d354`, `rpmsg_mbox_rx_callback 0x50962`, `rpmsg_vring_work_handler 0x5096e`, `ipc_platform_drain_events 0x4d69c` | mailbox word | H4TL / vring work | unknown word → no-op stub `0x58336` (`bx lr`) |
| Advertising | `adv_data_process 0x7d18`, `adv_enable_start 0x6850`, `ll_adv_enable 0x68a8` | LE adv enable | scan / connection | stale SHM → adv commands fail `0x12` |
| Scanning | `ll_scan_enable_set 0x6748`, `ll_scan_adv_cleanup 0x8cfc`, `hci_le_set_scan_enable_cancel 0xb540` | LE scan enable | adv report | failure mode OPEN |
| Connection | `conn_start 0x6ac8`, `conn_init 0x17840`, `llConnInit 0x1400c`, `ll_evt_conn_init 0x2c2ac` | create / initiate | connected | `conn_supervision_timeout 0x2d5bc` |
| SMP | `smp_sc_pairing_init 0x47760`, `smp_sc_pairing_process 0x475a8`, `smpScStart 0x2ec0`, `smpScMsgRx 0x2f74` | pairing | encryption | crypto detail OPEN |
| BR/EDR | tables `0x5ba34` (LC 38), `0x5b9b0` (LP 11), `0x5b5d8` (CBB 82); SCO/eSCO, SSP | classic HCI | ACL / SCO | no BR/EDR host linked on M55 |
| LE Audio | tables `0x5ce50` (33), `0x5cf04`; `le_set_cig_params 0x204B`, `le_create_cis 0x204D`, `le_create_big 0x2068` | ISO HCI | CIS / BIG | BIG RX blocked by non-host-HCI sync framing — OPEN |

## Which subsystems can we actually use?

| Subsystem | Reachable from the shipping image? |
|---|---|
| LE legacy (adv / scan / connect / GATT) | Yes — `ports/miniBLE/{miniBLE,hci_mini,gatt_mini,conn_mini}.c` |
| LE legacy SMP (Just Works) + bonds | Yes — `smp_mini.c`, persisted bonds in MRAM; SC crypto is a DHKey hook only, no P-256 exchange |
| Vendor HCI | Yes — group 6, 29 commands; `radio_mini.c` sends `0xFC83` set-TX-power |
| LE Audio ISO / CIS / BIG | Controller yes; host CIG/ISO/LC3 compiled but not wired to the audio runtime — the next roadmap stop (`docs/STATUS.md`) |
| Classic BR/EDR | Controller yes; host-tested classic components, no BR/EDR host stack linked — unusable from the device today |
| PAwR | Yes — feature bitmap byte 5 = `0x19` (bits 43/44), host LE handlers `0x2082..0x2086`; `0x2069..0x206C` are ISO/BIG, not PAwR |

So "dual mode" is a controller property, not a host feature we can use
end-to-end yet. The RTIC image ships LE only.

## Historical diagnosis — stage-3 failure and the transport fork (2026-12-15; RESOLVED)

This section is kept as the reasoning trail that led to the fix. None of its
conclusions describes the current image.

- A fresh decompile of `ipc_mailbox_dispatch @ 0x4d544` pops one signal word,
  walks a four-entry table at `DAT_0004d5b8`, and calls the table's fallback
  handler on no match; `unknown_signal_noop @ 0x58336` is `return;`.
  `radio_system_request_handler @ 0x57f6a` builds a 2-byte message at `0x1100`
  and calls `FUN_0001e624`; `radio_set_rss_opmode @ 0x4dda0` bounds-checks
  `param_4 <= 0x147`. `ipc_platform_drain_events @ 0x4d69c` is a generic event
  drain with no SHM-config constants.
- A byte search of `cm4_btdm_v1p4p0_raw.bin` found `0xA868`/`0xA869` at
  `0x5cf70`/`0x5cf74` and **zero** matches for `0xA86E`, `0xA86F`, `0xA870`,
  `0xA871`. No `"am_ipc"` or `"rpmsg"` string was found in that import. This
  led to the conclusion "this image has no A870 handler / SHM-config receiver",
  which is **retracted**: the official SDK host contract requires the five-word
  request, and the unchanged image answered it once the host sent it correctly.
- Two documents disagreed about the same image: `docs/BLE_TRANSPORT_SPEC.md`
  reported the byte search and a fixed single slot at `0x3c5e70` (payload
  `0x3c5e7c`); `docs/BLE_TRANSPORT_HOST_SPEC.md` documented the SDK gate
  (`0xA870` + address/size (+704), then `0xA871`, then vrings and endpoint
  `"am_ipc"`). The fork is resolved — the host path was right, but its request
  was incomplete. The 2026-12-15 capture and the later success are both in
  [the radio status report](BLE_DIAG_REPORTS/2026-12-15-radio-status-2.md).
- The observed failure was `[ARACHNID-DIAG] stage=3 radio=2
  opmode=4294967295 adv=0` (`2` = `AM_DEVICES_510L_RADIO_STATUS_TIMEOUT`):
  `src/main.c` called BLE init → `ble_mini_host.c` stage 3 → `miniBLE.c`
  `radio_mini_init()` → `ports/miniBLE/transport/radio/am_devices_510L_radio.c`
  `ipc_init()` → SHM-config/bind wait. Ranked explanations at the time included
  SHM-config mismatch, cache/MPU coherence, a vring-versus-fixed-slot data-plane
  fork, ring predicates, mail registers and v1p3/v1p4 layout differences. All
  were superseded by the host-side five-word fix.
- Guidance from that session still worth keeping: do not "fix" a handshake
  timeout by raising the timeout, and do not treat a sandbox J-Link failure as
  a controller verdict.

## How RTIC drives the BLE host

RTIC 2 is the chief orchestrator; the `rust/rtic/` rename is complete.

- STimer compare0 hardware task: `rust/rtic/src/tasks.rs:90-93` (IRQ 100 at `:40`).
- FFI bridge: `rust/rtic/src/ffi.rs:151-165` calls
  `system_tasks_ble_housekeeping()` at `:162`.
- C service: `src/system_tasks.c:62-65` calls `mini_ble_poll()` and
  `ble_mini_host_poll()`.
- Shared primitives: KDP critical section in `src/kdp_lock.c:43-67` (PRIMASK);
  CMSIS/DWT millisecond clock in `ports/miniBLE/libmetal_baremetal.c:149-158`;
  native IRQ 92 / USB 95 in `tasks.rs:63-77,97-100` and `ffi.rs:119-135`;
  ADR `docs/RTIC_ADR.md:151-174,306-323`.

At the historical stage-3 failure `main.c` started the RTIC tasks only after
BLE init succeeded. That ordering is no longer a live blocker: once the link is
up, the hardware tasks poll the host and drain events.

## Next actions

The controller bind is done; no controller change or RE work is required for
BLE HIL. Remaining owner-gated work:

1. Wire LE Audio (ISO/CIS + LC3) into the runtime data plane — the next
   roadmap stop (`docs/ROADMAP.md`, `docs/BLE_LE_AUDIO_UNICAST.md`).
2. Triage the unrelated boot-log faults listed above (storage/catalog,
   AIC3204/I2S, display/GPU, creative runtime).
3. Commit the untracked `rust/rtic/` tree; `docs/BLE_OWNERSHIP_PLAN.md` records
   this as owner-gated.

Historical actions now closed: power-cycle recapture, capturing whether CM4
emits `0xA871`, and a `radio_mini.c` transport rewrite. The driver is
first-party, so any future change goes through normal review and the gate,
not an external patch chain.
