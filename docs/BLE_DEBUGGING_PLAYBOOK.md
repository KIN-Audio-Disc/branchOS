# BLE Debugging Playbook — the consolidated HIL diagnostic procedure

Status: 2026-08-16. Consolidates the procedures that finally cracked the P2
connect blocker (three sessions of red herrings). **Read before any BLE HIL
investigation.** The orchestrator owns the gates (`flash`, `hil-test`,
`ble-hil-test`); the diagnostics below are the *observation* layer — the
procedures any agent or session uses to gather evidence.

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
| `tools/arachnid.py` | J-Link control + rtt-send + bp/wp; `gatt` (bleak+bundle — AVOID for diagnosis) | `rtt-send "crash"`, `bp set ADDR` |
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
