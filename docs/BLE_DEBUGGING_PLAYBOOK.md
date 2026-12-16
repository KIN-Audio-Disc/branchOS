# BLE Debugging Playbook — the consolidated HIL diagnostic procedure

Status: 2026-12-16 (BLE HIL solved). Consolidates the procedures that
finally cracked the P2 connect blocker (three sessions of red herrings).
**Read before any BLE HIL investigation.** The orchestrator owns the gates
(`flash`, `hil-test`, `ble-hil-test`); the diagnostics below are the
*observation* layer — the procedures any agent or session uses to gather
evidence.

> **Current state:** the `stage=3` bind-timeout in §8.3 is **historical**
> (2026-12-15), not the expected failure. With the unchanged controller
> (SHA `75fa468a…`) and the corrected host build (five-word A870 request), the
> board now reaches `stage=6 ready` — see §8.4. Read that section before
> concluding a fresh log is a regression.

## 1. The invariant that made everything findable

> **A teardown at an exact constant interval is a state-machine/watchdog
> fingerprint, not an environmental glitch.** The P2 "Mac wedge" was our own
> CONN_STALE watchdog killing every usable link at exactly T+20.000 s after
> its one-shot MTU re-arm (WRITE/READ events were never emitted — audit F1b).
> It looked *exactly* like the peer stopping. Fix: `on_link_healthy` disarms
> the stale killer for healthy links (a4cb5a7).

Corollaries that must be restated in every investigation:
- **Never conclude from absence of evidence.** "The device was silent" was the
  RTT ring's skip-mode full-ring blackout (a0f3dc0), not the device. Any log
  pipeline needs a *liveness* property independent of the logged path: the
  tools print `[RTT-DETECT]` after 10 s without bytes; the device prints
  `[BLE-HEALTH]` every 2 s. If neither shows, the channel is broken — check
  the channel before the device.
- **Cache coherence across reset is first-class.** On Apollo510L, ANY state
  that must survive SYSRESETREQ (panic page, flags, counters) needs a
  `dcache_clean` of its region before the reset — the panic-dump pending flag
  was silently lost until 4a348f7 (a dirty 16-byte line discarded by the
  boot's `dcache_invalidate`). Verify on hardware, not just host tests.
- **Tests can encode the bug as spec.** Our suite asserted skip-mode
  drop-on-full and the zombie-kill teardown as intended. For every behavior
  change, add the adversarial invariant test ("must never X after a silent /
  idle period"), not only the happy path.

## 2. Environment (bench facts)

- Probe: J-Link, serial **1160003512**, on the `AP510DLA-CBR` board header,
  SWD 8000 kHz. Make targets need `JLINK_ROOT=/Applications/SEGGER/JLink_V962`.
- Python: `tools/` run under the repo venv — always
  `.venv/bin/python <tool>`.
- Images: `build/gcc-debug` (Debug; `AP510_ENABLE_PANIC_DUMP=1` — crash
  forensics + `crash`/`softcrash` console commands active); `gcc-release-ble`
  (Release; panic compiled out, the shipping/HIL image). `make flash` → debug,
  `make flash-ble` → shipping.
- RTT console (rtt-send down channel): `help`, `status`, `echo`,
  `pk`, `crash` (hard-fault capture + reset), `softcrash` (soft-panic
  capture + flush on `library_task` loop, no reset).
- Room environment: radio-saturated (15+ BLE devices visible). The **Mac's
  stack fluctuates between good and wedged windows** (minute scale):
  scans miss the target, or bluetoothd accepts the LL link then never drives
  ATT. Client-independent (bleak AND raw pyobjc both hit it); aggravated by
  the TCC bundle identity (LSBackgroundOnly without a `bluetooth-central`
  background mode). **Use the raw-pyobjc central for diagnostics**
  (`ble_liveness`/`ble_trace`), not bleak-in-bundle; retry in a good window
  rather than concluding the device is sick.

## 3. Tools

| Tool | Purpose | Key flags |
|---|---|---|
| `tools/rtt_log.py` | Device console/RTT (J-Link) | `--no-reset` (stream, no reboot), `--filter RE`, `--timeout N`, silence watchdog prints `[RTT-DETECT]` |
| `tools/ble_liveness.py` | Raw-pyobjc LL-only connect probe, 3 phases, labelled verdict | `--phase-a-ms`, `--phase-b-ms`, `--no-att-trigger` (documents bluetoothd's auto-MTU), `--jsonl` |
| `tools/ble_trace.py` | Verbose every-callback trace (subclasses LivenessProbe) | `--require att-fine` (gate mode: exit 2 unless that verdict), `--jsonl` |
| `tools/arachnid.py` | J-Link control + rtt-send + bp/wp; `gatt` (bleak+bundle — AVOID for diagnosis); `diag` (safe boot-init read, no halt) | `rtt-send "crash"`, `bp set ADDR`, `diag --timeout 2` |
| `tools/ble_gatt_test.py` | bleak connect+discovery+pair test | direct (no bundle) preferred |
| `tools/check_memory.py` | DTCM/Shared SRAM budgets | `elf binary` |
| `tools/hil_test.py` | Boot/smoke gate (orchestrator only) | — |

## 4. The paired-run procedure (the ONE first move)

Run the device RTT and a Mac-side central SIMULTANEOUSLY and correlate
timestamps. Never run one side alone for a connect diagnosis.

```sh
# Terminal A — device, unfiltered or BLE-filtered:
JLINK_ROOT=/Applications/SEGGER/JLink_V962 .venv/bin/python tools/rtt_log.py \
  --no-reset --timeout 75 --filter "ATT|HEALTH|RECOVERY|disconnected|HCI" > /tmp/dev.log &
# Terminal B — central (raw pyobjc):
.venv/bin/python tools/ble_trace.py --scan-timeout 15 --jsonl /tmp/mac.jsonl
# correlate /tmp/dev.log vs /tmp/mac.jsonl
```

Correlation table (the product of the run):
| Device | Mac trace | Meaning |
|---|---|---|
| `[ATT] acl-in len=3 op=02` | `p-did-discover-services` count=4 | ATT flowed both ways — healthy |
| no `[ATT]` | `cb-did-connect` + `att-issue` | ATT died between CoreBluetooth and the radio — Mac stack window (docs/MAC_BLE_HOST.md §4) |
| `RECOVERY: CONN_STALE` at connect+20.000 s | `cb-did-disconnect` ~same time | **watchdog regression** — a device-side bug reintroduced |
| no `[ATT]`, `RECOVERY: CONN_STALE` | no-ATT-response | half-open link + correct watchdog behavior |
| `[PANIC] seq=N reason=...` at boot | — | the device crashed — read the banner (below) |

## 5. Crash-forensics verification (panic-dump)

- Hard path: `arachnid.py rtt-send "crash"` → `[PANIC] ASSERT` → reset → boot
  flush → `[PANIC] seq=+1 reason=ASSERT ...` replayed from the eMMC slot
  (exactly once). Cache rule from §1 applies — reclean if it regresses.
- Soft path: `rtt-send "softcrash"` → banner within a library_task loop
  (~250 ms when the loop is warm; the loop starts late on a cold card doing
  its first catalog build), NO reboot (uptime keeps climbing).
- Power-loss case: NOT scriptable on this bench (no board power control);
  Shared SRAM is volatile across POR — documented cost, host-tested torn-write
  skip + seq-skip (Q4).
- Console hooks are weak-default in `src/segger_rtt.c`, strong-overridden in
  `src/panic_dump.c` when the feature is on; release images cannot be crashed.
- J-Link gotchas: rtt-log attach can return empty right after an `rtt-send`
  session (J-Link RTT state); retry with a loop. One J-Link session at a time
  ("J-Link is already open").

## 6. The P2 gate (orchestrator-owned, for reference)

`make ble-hil-test` = flash-ble + `hil_test.py` smoke + `ble_trace.py
--require att-fine` (connect + discovery verdict). Passed 2026-08-16
(connect + GATT discovery leg). Remaining sub-item: the SMP/pairing leg
(`ble_trace` does not pair yet).

## 7. Evidence standards

- Write the evidence to a dated report under `docs/BLE_DIAG_REPORTS/`
  (`NNNN-<topic>.md`): environment window, exact commands, key timestamps,
  address/commit citations, and the failure-mode verdict.
- Cite addresses/commits for every claim; leave a question open rather than
  guessing.
- State the Mac window (good/bad) in every report — it is a variable.
- Agents run `rtt_log`/`ble_liveness`/`ble_trace`/`arachnid rtt-send bp wp`
  (sandbox-proven); agents do NOT run `flash`/`hil-test`/`ble-hil-test`/
  `ble-controller-check` (physical gates — orchestrator runs those).

## 8. Boot-init diagnostics (`arachnid diag`)

Historically, when the board booted the scheduled image but
`ble_mini_host_init()` failed, the failure was a bare `status=-1` —
indistinguishable from a radio, HCI or advertising failure. Firmware now
publishes SRAM diagnostics and prints a `[DIAG]` line at the failing step.
These are **observations only**: no stage status changes scheduling, BLE
logic, or the pinned `[HIL]` / marker strings. **Expected today is stage=6
(§8.4); the stage=3 example in §8.3 is kept as a historical fingerprint, not
as the current baseline.**

### 8.1 Stage table

| Stage | Name | Step | Failure return in `[HIL] FAIL: ... status=<n>` |
|---|---|---|---|
| 0 | `pre-init` | diag fields initialised, nothing started | (no failure) |
| 1 | `bond-store-init` | `ap510_bond_store_init()` | (logs `[DIAG]`, then continues — MRAM bonds are optional) |
| 2 | `mb_init` | `mb_init(&s_mb)` engine arming | `-2` |
| 3 | `mini_ble_init` | `mini_ble_init()` radio/HCI/GATT bring-up | `-3` |
| 4 | `tx-power` | `radio_mini_set_tx_power(+4 dBm)` | (void call, no failure) |
| 5 | `adv_start` | `mini_ble_adv_start()` | `-5` |
| 6 | `ready` | init returned 0 | (no failure) |

The distinct negative returns are the **only** change to the failure values;
`tools/hil_test.py` keys on the `[HIL] FAIL:` prefix, so it is unaffected.

### 8.2 Exact `[DIAG]` line formats

- `src/ble_mini_host.c` (one line per failing init stage):
  `[DIAG] ble_mini_init stage=<n> name=<stage> status=<signed>`
  — e.g. `[DIAG] ble_mini_init stage=3 name=mini_ble_init status=-1`.
  Exported SRAM fields: `g_ble_mini_diag_stage`,
  `g_ble_mini_diag_status`, `g_ble_mini_diag_radio_status`,
  `g_ble_mini_diag_opmode_status` (all `volatile uint32_t`, `used` so
  `--gc-sections` keeps them).
- `ports/miniBLE/radio_mini.c`: `[DIAG] radio_mini: <step> ret=0x<hex>`
  for `ipc_shm_init`, `mpu_attr_configure`, `mpu_region_clear`,
  `mpu_region_configure`, `dcache_invalidate`, `mpu_enable`, `radio_init`,
  `ipc_register_rx_cback`, `set_rss_opmode`; plus
  `[DIAG] radio_mini: rss_opmode_req_status=0x<hex>` when the driver symbol is
  present (`symbol-absent` otherwise). The true `am_devices_510L_radio_init()`
  return is copied into `g_ble_mini_diag_radio_status`, and the opmode readback
  into `g_ble_mini_diag_opmode_status` (`0xFFFFFFFF` means the driver never got
  far enough to request it — the HIL symptom).
- `ports/miniBLE/miniBLE.c`: `[DIAG] miniBLE init radio_mini_init failed ret=<n> enum=<n>`
  and `[DIAG] miniBLE adv_start <hci_call> failed ret=<n> enum=<n>` (one per
  HCI command: `hci_le_set_adv_params`, `hci_le_set_adv_data`,
  `hci_le_set_scan_rsp_data`, `hci_le_set_adv_enable`). `ret` is the real HCI
  return, `enum` is the `mini_ble_err_t` value handed back to the host.
- `src/main.c`: the existing `[HIL] FAIL: miniBLE init status=...` line is
  appended with `init_stage=%u radio_status=%u opmode_status=%u` after
  `rss_opmode_req_status`; every old field keeps its name, order and value.

### 8.3 Reading the report

`diag` is deliberately non-halting: safe SRAM reads (four stage globals,
`g_mini_ble_health`, IPC counters), the radio tool's INFO1 image check, and a
bounded RTT boot tail. It never halts the M55, sets break/watchpoints,
resets, or scans BLE — the §1 liveness rule still applies (if the tail is
empty, check RTT before blaming the device).

```sh
JLINK_ROOT=/Applications/SEGGER/JLink_V962 \
  .venv/bin/python tools/arachnid.py --elf build/gcc-debug/branchos \
  diag --timeout 2 --tail 20
```

Historical example output (2026-12-15, trimmed — **not** the current
expected state):

```text
[DIAG] === arachnid BLE boot diagnostics ===
[DIAG] elf: build/gcc-debug/branchos
[DIAG] target: CHIPPN=0x..., SKU=0x..., VENDORID=0x414d4251
[DIAG] controller image: OK type=3 version=0x01040000 range=0x00594000..0x005fffff
[DIAG] init stage=3 (mini_ble_init) status=-1 radio_status=1 opmode_status=4294967295
[DIAG] g_mini_ble_health: adv=0 hci_events=... cmd_cmpl=... ...
[DIAG] ipc: ipc_notify_calls=0 ipc_notify_failures=0 ipc_mbox_irq_calls=0 ipc_sync_responses=0 rss_opmode_req_status=4294967295
[DIAG] rtt boot tail (3 lines):
[DIAG]   [DIAG] radio_mini: radio_init ret=0x00000001
[DIAG]   [DIAG] ble_mini_init stage=3 name=mini_ble_init status=-1
[DIAG]   [HIL] FAIL: miniBLE init status=-3 ... init_stage=3 radio_status=1 opmode_status=4294967295
[ARACHNID-DIAG] stage=3 radio=1 opmode=4294967295 adv=0
```

How to read the historical log: `stage=3` with `radio_status=1` and
`opmode_status=4294967295` meant `mini_ble_init()` failed inside the Ambiq
radio init (`0x00000001`), and the CM4 never reached the opmode request — the
`ipc_notify_calls=0` in the HIL line was a consequence, not the cause.
`status=-1` at stage 3 was the miniBLE error enum (`MINI_BLE_ERR_IPC`); the
`[HIL] FAIL` `status=-3` was the stage-3 fingerprint. Any field printed as
`-1` means its symbol was absent from the flashed ELF, not that the hardware
reported -1. `--elf` must name the image actually flashed, otherwise symbol
addresses come from the wrong layout.

### 8.4 Solved state (2026-12-16) — this is what `diag` should show now

The root cause was the **host handshake**, not the controller: the installed
BTDM image was never replaced (post-extract SHA-256 still
`75fa468a4540aaa68ead5069a30a7a86f3835df3d9a63014caeb059c23bf6c9c`). The
fix was the host build `build/gcc-debug/branchos.bin` (SHA-256
`c10aa7cf3f687cfe1c02a819a8eb95e196b54c76dc0ad8b72378ab31e17d9857`) sending
the full five-word request
`{0xA870, 3, shm_addr, shm_size, RPMSG_BUFFER_SIZE}` before
`ipc_service_open_instance()`, with the `AP510_NO_SHM_CONFIG_HANDSHAKE`
shortcut removed. The earlier "no A870 handler in the controller" conclusion
is retracted (CEVA SDK evidence): **no controller OTA or bind-skip is needed.**

Read-only `arachnid diag` after that flash:

```text
[DIAG] init stage=6 (ready) status=0 radio_status=0 opmode_status=0
[DIAG] g_mini_ble_health: advertising=1 hci_events=14 cmd_cmpl=14 hci_err=0
[DIAG] ipc: ipc_notify_calls=16 ipc_notify_failures=0 ipc_mbox_irq_calls=17
           ipc_sync_responses=1 rss_opmode_req_status=0
[HIL] CMSIS-NN=PASS; BLE advertising started as KIN Media (bare metal)
[ARACHNID-DIAG] stage=6 radio=0 opmode=0 adv=1
```

Decode each field (this is the inverse of the §8.3 failure fingerprint):

| Field | Solved value | Meaning |
|---|---|---|
| `stage=6` / `status=0` | `ready` | `ble_mini_host_init()` returned 0; stage 3 is no longer the expected stop |
| `radio_status=0` | success | `am_devices_510L_radio_init()` completed; `1` was the historical radio failure |
| `opmode_status=0` | success | RSS `SET_RSS_OPMODE` answer read back; `0xFFFFFFFF` means never requested |
| `advertising=1` | up | host believes advertising is running (still confirm on air via `health`) |
| `ipc_notify_calls=16`, `ipc_mbox_irq_calls=17` | traffic | host→CM4 IPC is flowing, not stalled at the bind wait |
| `ipc_sync_responses=1` | A871 seen | the five-word A870/A871 SHM-config handshake completed |
| `rss_opmode_req_status=0` | success | the synchronous RSS opmode request was answered |

Unrelated board faults may still appear in the same boot log (storage/catalog
unmounted, AIC3204/I2S not bound, display/GPU init failed, creative runtime
stopped). They are outside this BLE fix — do not fold them into a BLE verdict.

### 8.5 Decoding a saved report offline (no probe)

The decoding is pure and separated from probe I/O, so a log can be classified
without a board. `arachnid diag-decode` reads a saved report (or stdin);
`arachnid diag --explain` appends the same decoding to a live `diag` run:

```sh
.venv/bin/python tools/arachnid.py diag-decode --file /tmp/diag.log
.venv/bin/python tools/arachnid.py diag --explain   # probe run, opt-in
```

The output is `[DIAG-EXPLAIN] verdict=READY|FAIL|UNKNOWN …`, with a one-line
explanation of stage 6 (solved) or stage 3 (historical). The same logic is
available as `arachnid.parse_diag_log()` / `interpret_diag()` /
`format_diag_interpretation()` and `ble_radio_health.interpret_diag_state()`
for host-side use. `-1` means a symbol was absent, never a hardware reading.

**Hardware-only step still open:** these parsers classify a saved log; a
fresh read-only `diag` on the connected board (and the owner-gated `flash` /
`hil-test` / `ble-hil-test` gates) is the only way to confirm what is actually
flashed. Do not treat an offline decode as proof of the current image.
