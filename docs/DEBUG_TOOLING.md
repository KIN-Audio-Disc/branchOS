# ARACHNID — Consolidated Debug Framework

ARACHNID (`tools/arachnid.py`) is the single debug tool for the Apollo510D
Lite, replacing one-off scripts. It wraps the J-Link/pylink surface behind one
CLI and adds the safe on-firmware CM4 probe.

The silicon features it uses are confirmed in
`Apollo510-Lite-Series-Datasheet.pdf` section 2.5 (Cortex-M55):
8x DWT data watchpoints, 8x FPB breakpoints, ITM/SWO, ETM, TPIU, PMU.

## RTT transport and the debug console

All console output goes to SEGGER RTT channel 0 (`src/segger_rtt.c` — a
hand-rolled BSD-3 minimal RTT, no SEGGER code). The control block lives in a
dedicated `.rtt_cb` NOLOAD SRAM section with the 16-byte `"SEGGER RTT\0..."`
signature intact, so the J-Link's RTT client can find it.

**Unified control-block discovery — `devtools.rtt_cb_address(elf, jlink)`**
(`tools/devtools.py`). Every tool that needs the RTT control block goes
through this one helper — there are no per-tool scan copies anymore
(`tools/rtt_log.py`, `tools/hil_test.py`, and the ARACHNID `rtt` subcommand
all use it). Strategy, in order:

1. Resolve `s_rtt_cb` from the ELF symbol table (exact, build-matched).
2. Verify the 16-byte signature at that address by reading SRAM through the
   probe — a stale map file can resolve the right name at the wrong address.
3. Fall back to a brute-force SRAM signature scan over `RTT_SCAN_RANGES`
   only if symbol resolution fails.

The same rule as ARACHNID's watchpoints applies: never hardcode the control
block address — the `.rtt_cb` section moves between builds.

**Ring semantics (up buffer).** `Flags = 0` = `SEGGER_RTT_MODE_NO_BLOCK_SKIP`:
a write that does not fully fit in the free space drops the entire block — it
never wraps mid-block and never overwrites unread data. The ring reserves one
slot so `WrOff == RdOff` unambiguously means "empty". `WrOff`/`RdOff` are
32-bit aligned (`uint32_t`) because the J-Link polls them non-atomically over
SWD, and `WrOff` is published only after the payload bytes are in the buffer
(the host reads `WrOff`, then reads the buffer — advancing `WrOff` first
would expose stale bytes).

**Down channel (console input).** There is one down buffer
(`MaxNumDownBuffers = 1`, same 16 KB size as the up buffer);
`SEGGER_RTT_Read()` consumes host → target input with NO_BLOCK semantics
(returns what is available, never blocks). `rtt_console_poll()`
(`src/segger_rtt.c`) drains the down channel, frames lines (`\n` terminated,
CR ignored, backspace supported), and handles a minimal command set; replies
are printed to RTT channel 0 prefixed `[RTT-CONSOLE]`:

- `help` — lists the commands
- `status` — uptime from the weak clock hook `rtt_console_uptime_ms()`
  (overridden in `src/app_runtime.c` with the legacy scheduler tick); with no clock
  source it prints RTT buffer statistics (sizes, WrOff/RdOff) instead
- `echo <text>` — repeats `<text>`
- `pk` — prints `pong`

`rtt_console_poll()` is wired into the periodic path of the one image through
`system_tasks_ble_housekeeping()` (`src/system_tasks.c`), which the RTIC STimer
library task calls every 250 ms. The console is polled from the always-live
task loop, not a scheduler hook.

## Arachnid Speak (state language on RTT)

Arachnid Speak is the device's tiny state language: nine integer state keys
(`ble status radio opmode adv ipc sync ui kdp`), twelve verbs, and one line per
state transition on RTT channel 0:

```
A0 branchos/apollo510d w1
S ble=0 status=0 radio=0 opmode=0 adv=0 ipc=0 sync=0 ui=0 kdp=0
#1+7 try ble=3
#2+3 fail opmode=-1 ~1
#3+0 fail status=-1 ~2
#4+10 fail ui=0 ~3
```

`src/arachnid_speak.c` owns a fixed 32-fact history ring (512 B, no heap) and
the RTT writer; `src/ble_mini_host.c` emits the BLE init stage facts and
`src/main.c` emits `ipc`, `sync` and the `ui` outcome. Queries written to the
down channel are dispatched by `rtt_console_dispatch()` when the line starts
with `?`:

- `?s` — current state (`=S ...`)
- `?a <seq> <n>` — facts around a seq
- `?c <seq> <depth>` — causal chain over `~cause` links
- `?r <key|*> <from> <to>` — facts by key and range
- `?h` — help

Replies start with `=` and the batch ends with `=.`; errors start with `!`.
The host bridge `tools/arachnid_speak_bridge.py` filters Speak lines from RTT
channel 0 to stdout and forwards `?` lines from stdin to the down channel. It
attaches read/query only (no reset, halt or write beyond the query line) and is
owner-run; `--replay <file>` filters a saved RTT log offline.

> **Security note:** RTT down-channel input is NOT wired into a security
> boundary. The console commands are debug-only diagnostics (`help`, `status`,
> `echo`, `pk`), plus `pawr adv|scan|off|status` which starts/stops the
> diagnostic PAwR radio train; they never touch storage or bonding state, but
> the channel itself is unauthenticated host → target memory traffic over SWD —
> same trust level as the debug probe. Do not add commands that mutate device
> state, and treat the down channel as a debug port, not an input surface.

**StreetPass PAwR console (owner-run board proof):**

```
pawr adv                              # start PAwR periodic train with local Avatar chunks
pawr status                           # mode/synced/sync handle/chunks/counters/encounters
pawr scan aa:bb:cc:dd:ee:ff [sid]     # sync to a peer train and answer response slots
pawr off                              # stop broadcast/scan
```

`pawr adv` prints `[PAWR] adv start err=0 …`; the controller then emits
`[PAWR] data_request …` events as each periodic subevent schedules. A second
PAwR-capable peer is only needed for `pawr scan` / two-device exchange; the
advertiser-side proof runs on one board. RTT console polling runs in
`system_tasks_ble_housekeeping()` once the runtime starts; if NemaGFX init
fails the software fallback keeps that task and the KDP stream alive.

**Streaming logs — `tools/rtt_log.py`:**

```
tools/rtt_log.py --timeout 60                    # stream; clean timeout exits 0
tools/rtt_log.py --fail-fast --timeout 60        # exit 2 on FAIL/ERROR lines
tools/rtt_log.py --wait-for 'BLE advertising'    # exit 0 the moment the line streams
tools/rtt_log.py --wait-for A --wait-for B --timeout 30  # any marker, bounded; exit 1 if none
```

- `--wait-for MARKER` (repeatable) is the positive inverse of `--fail-fast`:
  print the matching line and exit 0. Bounded by `--timeout` — if the marker
  never streams, exit 1. With no `--wait-for`, a clean `--timeout` exit is 0.
- `--no-reset` skips the SYSRESETREQ on attach. `make view` passes
  `--no-reset` (view = observe a live device without clobbering it); `make
  run` keeps the reset-on-attach because it freshly flashed the image.
- Control-block discovery goes through `devtools.rtt_cb_address()` with the
  ELF passed via `--elf` (the Makefile passes `build/gcc-debug`'s ELF).

**HIL gate — `tools/hil_test.py`** uses the same unified discovery
(`devtools.rtt_cb_address`), preserving its heartbeat counting and fail-marker
gate exactly.

## Why a framework, not scripts

Every debug need used to be a new script (GDB batch files, pylink one-liners).
That produced three failure classes this project hit:

1. **Stale hardcoded addresses** — the image layout moves between builds, and
   a hardcoded `s_advertising` address silently returns wrong data. ARACHNID
   resolves symbols from the ELF (`devtools.symbol_address`).
2. **Halted-context calls fault** — calling `radio_write` from a GDB
   `call` while halted invokes a legacy-scheduler blocking call from a dead context
   (observed UsageFault). The CM4 probe runs inside the firmware's BLE task,
   not from a debugger halt.
3. **The "invisible advertising" wedge** — GDB halt + mailbox READ_MEM cycles
   wedge the radio (see `BLE_RADIO_RECOVERY.md`). The safe CM4 probe never
   halts the M55; it arms a mailbox the firmware drains from its running task,
   then auto-recovers with SYSRESETREQ.

## Usage

```
make arachnid ARGS="regs"                    # or tools/arachnid.py ...
make arachnid ARGS="wp set s_advertising rw" # DWT watchpoint, symbol-resolved
make arachnid ARGS="bp set hciEvtProcessMsg" # FPB breakpoint
make arachnid ARGS="health --recover"        # BLE radio health + auto-recover
make arachnid ARGS="cm4 0x3c1552 16"         # safe CM4 read
```

Full command surface in `tools/arachnid.py`'s docstring.

## The on-firmware CM4 probe

`g_ap510_cm4_probe` (struct in `src/ble_mini_host.c`) is a RAM mailbox that the
host tool fills with `{seq, op, addr, size}`. `ap510_ble_poll_cm4_probe()` drains
it from the BLE task and performs the CM4 system-request read (READ_MEM /
READ_REG) exactly like HCI traffic — no debugger halt, no wedge. Results
print to RTT as `[CM4RD]` + the driver's data dump; the tool parses them and
auto-recovers with SYSRESETREQ.

## Safety rules

- The probe is single-writer: `pkill -f JLinkGDBServer` before a new client.
- Never GDB-halt + mailbox-probe a healthy device (re-wedges the radio).
- Symbol-resolve addresses; never hardcode image offsets in new tools.
- If a new debug need arises, add a subcommand to ARACHNID — don't write a
  new one-off script.
