# ARACHNID — Consolidated Debug Framework

ARACHNID (`tools/arachnid.py`) is the single debug tool for the Apollo510D
Lite, replacing one-off scripts. It wraps the J-Link/pylink surface behind one
CLI and adds the safe on-firmware CM4 probe.

The silicon features it uses are confirmed in
`Apollo510-Lite-Series-Datasheet.pdf` section 2.5 (Cortex-M55):
8x DWT data watchpoints, 8x FPB breakpoints, ITM/SWO, ETM, TPIU, PMU.

## Why a framework, not scripts

Every debug need used to be a new script (GDB batch files, pylink one-liners).
That produced three failure classes this project hit:

1. **Stale hardcoded addresses** — the image layout moves between builds, and
   a hardcoded `s_advertising` address silently returns wrong data. ARACHNID
   resolves symbols from the ELF (`devtools.symbol_address`).
2. **Halted-context calls fault** — calling `radio_write` from a GDB
   `call` while halted invokes a FreeRTOS blocking call from a dead context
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

`g_ap510_cm4_probe` (struct in `ble_peripheral.c`) is a RAM mailbox that the
host tool fills with `{seq, op, addr, size}`. `ap510_ble_poll()` drains it
from the BLE task and performs the CM4 system-request read (READ_MEM /
READ_REG) exactly like HCI traffic — no debugger halt, no wedge. Results
print to RTT as `[CM4RD]` + the driver's data dump; the tool parses them and
auto-recovers with SYSRESETREQ.

## Safety rules

- The probe is single-writer: `pkill -f JLinkGDBServer` before a new client.
- Never GDB-halt + mailbox-probe a healthy device (re-wedges the radio).
- Symbol-resolve addresses; never hardcode image offsets in new tools.
- If a new debug need arises, add a subcommand to ARACHNID — don't write a
  new one-off script.
