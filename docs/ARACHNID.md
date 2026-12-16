# ARACHNID

The consolidated debug framework for the Apollo510D Lite — breakpoints,
watchpoints, registers, memory, trace, and the safe on-firmware CM4 probe in
one tool. One command line, one probe connection, no one-off scripts.

```
make arachnid ARGS="regs"
make arachnid ARGS="wp set s_advertising rw"
make arachnid ARGS="cm4 0x3c1552 16"
```

---

## Why

Before ARACHNID, every debug need meant a new script: GDB batch files, pylink
one-liners, ad-hoc probes. That produced three failure classes this project
hit on real hardware:

1. **Stale hardcoded addresses.** The image layout moves between builds; a
   hardcoded `s_advertising` address silently returns wrong data. ARACHNID
   resolves symbols from the linker map file — a build artifact, zero deps.
2. **Halted-context calls fault.** Calling `radio_write` from a GDB `call`
   while halted invokes a legacy-scheduler blocking call from a dead context
   (observed UsageFault on the board). The CM4 probe runs inside the
   firmware's BLE task, never from a debugger halt.
3. **The "invisible advertising" wedge.** GDB halt + mailbox READ_MEM cycles
   wedge the radio (see [BLE_RADIO_RECOVERY.md](BLE_RADIO_RECOVERY.md)). The
   safe CM4 probe never halts the M55; it arms a mailbox the firmware drains
   from its running task, then auto-recovers with SYSRESETREQ.

## Hardware

The silicon features ARACHNID uses are confirmed in
`Apollo510-Lite-Series-Datasheet.pdf` section 2.5 (Cortex-M55):

- 8× DWT data watchpoints
- 8× FPB breakpoints (flash-safe hardware breakpoints)
- ITM/SWO instrumentation trace
- ETM instruction trace, TPIU trace port
- PMU performance monitoring

Debug access is over SWD via the on-board J-Link probe (`AP510DLA-CBR`).

## Requirements

The core debug surface needs **one third-party package**:

| Package | Used for |
|---|---|
| `pylink-square` | the J-Link binding (the thin, unavoidable layer) |

Everything else is stdlib plus `tools/devtools.py` (probe connect, target
identity, symbol resolution) — ARACHNID is self-contained and does not import
the flash tool. One optional package is loaded lazily and never on import:

| Package | Used for | Loaded when |
|---|---|---|
| `bleak` | host-side BLE scan (`health` subcommand) | `ble_radio_health.ble_scan()` |

Symbol resolution reads `build/gcc-release/branchos.map` (produced by
every build) and never shells out; `arm-none-eabi-nm` is only a fallback if
the map is missing. `pyelftools` is used only by the separate flash tool, not
by ARACHNID.

ARACHNID is location-independent: it resolves the ELF/map from its own file
path, so `tools/arachnid.py` works from any working directory.

---

## Quick start

```sh
# Register dump — proves the connection and shows the core state
make arachnid ARGS="regs" PROBE=1160003512

# Is the radio actually advertising? (the wedge detector)
make arachnid ARGS="health --recover" PROBE=1160003512

# Watch a symbol change while the core runs (DWT data watchpoint)
make arachnid ARGS="wp set s_advertising rw" PROBE=1160003512

# Break on an HCI event handler (FPB hardware breakpoint)
make arachnid ARGS="bp set hciEvtProcessMsg" PROBE=1160003512

# Read a CM4-private register safely (controller advertises afterwards)
make arachnid ARGS="cm4 0x3c1552 16" PROBE=1160003512

# Stream the RTT log
make arachnid ARGS="rtt --timeout 5" PROBE=1160003512
```

`PROBE=` is optional with a single probe; pass `--serial` to the tool directly
if you prefer `tools/arachnid.py --serial 1160003512 …`.

---

## Command reference

### Execution control

| Command | Description |
|---|---|
| `halt` | stop the core |
| `go` | resume the core |
| `reset [--halt]` | SYSRESETREQ (both cores); `--halt` stops at the reset vector |
| `step [--count N]` | single-step N instructions (halts first, resumes after) |

### Breakpoints (FPB hardware, flash-safe)

| Command | Description |
|---|---|
| `bp set <addr\|sym>` | hardware breakpoint (thumb) |
| `bp soft <addr>` | software breakpoint (RAM, BKPT) |
| `bp list` | show active breakpoints |
| `bp clear <addr>` / `bp clearall` | remove |

### Watchpoints (DWT data watchpoints)

| Command | Description |
|---|---|
| `wp set <addr\|sym> [r\|w\|rw] [8\|16\|32]` | watch reads/writes/both; access size in bits (default any) |
| `wp list` | show active watchpoints |
| `wp clear <addr>` / `wp clearall` | remove |

### State & memory

| Command | Description |
|---|---|
| `regs` | dump R0–R15, SP, LR, PC, XPSR |
| `reg get <name>` | read one register (`r0`–`r12`, `sp`, `lr`, `pc`, `xpsr`, `msp`, `psp`, `primask`, `control`) |
| `reg set <name> <value>` | write one register |
| `mem <addr\|sym> [len] [--w 8\|32]` | hex dump |
| `mem32 <addr\|sym>` | read one 32-bit word |
| `wr32 <addr\|sym> <value>` | write one 32-bit word |
| `live <addr\|sym> [width] [--rate HZ] [--count N]` | poll a location while the core runs |

### Faults & trace

| Command | Description |
|---|---|
| `vcatch [num]` | set vector catch (`6`=HardFault, `0`=clear; see pylink docs for the bit map) |
| `rtt [--timeout N]` | stream RTT channel 0 (boot log, `[BLE-DIAG]`, HIL heartbeats) |

### Diagnostics

| Command | Description |
|---|---|
| `health [--recover] [--watch N]` | BLE radio health: host state + real RF scan; `--recover` SYSRESETREQs and re-verifies when wedged |
| `diag [--timeout N] [--tail N] [--explain]` | non-halting boot-init read: stage/status globals, health, IPC counters, bounded RTT tail; `--explain` appends an offline decoding |
| `diag-decode [--file FILE]` | decode a saved `diag` log from FILE or stdin; **no probe, ELF or hardware** |
| `cm4 <addr> [size]` | safe CM4-private read via the on-firmware probe service |

Every `addr` argument accepts a symbol name (resolved from the map file) or a
hex/decimal number. The `health` and `cm4` subcommands delegate to
[`ble_radio_health.py`](../tools/ble_radio_health.py) and
[`cm4_readmem.py`](../tools/cm4_readmem.py) respectively.

`diag` is read-only: it never halts, resets, sets break/watchpoints or scans.
The expected bring-up result is `stage=6 (ready)` with `radio_status=0`,
`opmode_status=0` and `advertising=1`, plus `ipc_sync_responses>=1` (the
five-word `0xA870` SHM-config handshake). `stage=3` was the historical
A870/bind-timeout failure, not the current baseline — see
[BLE_DEBUGGING_PLAYBOOK.md](BLE_DEBUGGING_PLAYBOOK.md) §8.4. Decoding is pure
and separable from probe I/O: `arachnid.parse_diag_log()`,
`interpret_diag()`, `format_diag_interpretation()` and
`ble_radio_health.interpret_diag_state()` classify saved outputs offline;
`diag-decode` exposes the same logic on the CLI.

---

## The on-firmware CM4 probe

The M55 debug port cannot reach CM4-private space (radio IP `0x4801xxxx`,
controller RAM `0x3cxxxx`). The controller's system-request ring
(`README` in [BLE_BRINGUP_INVESTIGATION.md](BLE_BRINGUP_INVESTIGATION.md)
section 3) can — and the risky part must run on the CM4's own terms.

`g_ap510_cm4_probe` (a `{seq, op, addr, size}` struct in `src/ble_mini_host.c`)
is a RAM mailbox. `ap510_ble_poll()` drains it **from the BLE task's running
context** and issues the READ_MEM/READ_REG system request exactly like HCI
traffic. Results print to RTT as `[CM4RD]` + the driver's data dump; the tool
parses them and auto-recovers with SYSRESETREQ.

Because the read happens in a live pre-pilot scheduler task — not a debugger halt — the
probe cannot fault the core and cannot wedge the radio.

## Safety rules

- The probe is single-writer: `pkill -f JLinkGDBServer` before a new client.
- Never GDB-halt + mailbox-probe a healthy device (re-wedges the radio).
- Symbol-resolve addresses; never hardcode image offsets in new tools.
- If a new debug need arises, add a subcommand to ARACHNID — don't write a
  new one-off script.

## Tests

```
make test-python       # includes tests/test_arachnid.py
```

The test suite is hardware-free: it exercises symbol resolution, frame
construction, argument parsing, and the wedge-detection verdict logic against
synthetic data. Live J-Link operations are intentionally not part of CI.

## More docs

- [DEBUG_TOOLING.md](DEBUG_TOOLING.md) — framework rationale and architecture
- [BLE_RADIO_RECOVERY.md](BLE_RADIO_RECOVERY.md) — the invisible-advertising
  wedge this framework prevents
- [BLE_BRINGUP_INVESTIGATION.md](BLE_BRINGUP_INVESTIGATION.md) — the full
  controller bring-up history and the CM4 system-request protocol
- [BLE_DEBUGGING_PLAYBOOK.md](BLE_DEBUGGING_PLAYBOOK.md) §8 — stage table,
  the historical stage-3 failure and the solved stage-6 state
- `tools/arachnid.py` docstring — the complete CLI surface
