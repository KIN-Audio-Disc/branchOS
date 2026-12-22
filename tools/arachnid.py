#!/usr/bin/env python3
"""ARACHNID — the consolidated J-Link debug framework for Apollo510D Lite.

One tool for the whole debugging arsenal, instead of one-off scripts. Uses the
silicon features confirmed in Apollo510-Lite-Series-Datasheet.pdf section 2.5
(Cortex-M55: 8x DWT data watchpoints, 8x FPB breakpoints, ITM/SWO, ETM, TPIU).

Like a spider's web, every strand is connected: execution control, breakpoints,
watchpoints, registers, memory, trace, and the on-firmware CM4 probe all hang
off one tool. Nothing is a one-off script.

Subcommands:
  connect            list probes / verify connection
  halt / go          stop / resume the core
  reset [--halt]     reset (SYSRESETREQ by default; --halt stops at reset)
  step [--count N]   single-step N instructions
  regs               dump core registers (R0-R15, SP, LR, PC, XPSR, PRIMASK...)
  reg get <name>     read one register
  reg set <name> <v> write one register
  mem <addr> [len]   hex dump memory (any address, --w 8/32)
  mem32 <addr>       read one 32-bit word
  wr32 <addr> <v>    write one 32-bit word
  bp set <addr>      hardware breakpoint (flash/ROM safe, FPB)
  bp soft <addr>     software breakpoint (RAM, BKPT)
  bp list / bp clear [addr] / bp clearall
  wp set <addr> [r|w|rw] [size]  DWT data watchpoint
  wp list / wp clear [addr] / wp clearall
  vcatch [num]       set vector catch (e.g. 6=hardfault; list if no arg)
  rtt [--timeout N]  stream RTT channel 0 (the boot/diag log)
  capture           one bounded RTT session (LLM/CI friendly): --timeout,
                    --wait-for REGEX, --out FILE, --json NDJSON events
  rtt-send LINE     write a line to the RTT down channel (console input)
  health [--recover] BLE radio health check (delegates to ble_radio_health.py)
  diag [--timeout N] [--tail N] [--explain]
                    non-halting BLE boot diagnostics: safe SRAM reads of the
                    exported [DIAG] stage/status globals, health + IPC counters
                    and a bounded RTT boot tail (no halt, bp, wp or BLE scan).
                    --explain appends a pure, offline decoding of the state.
  diag-decode [--file FILE]
                    decode a saved `diag` report / RTT log offline; no probe,
                    no ELF, no hardware (reads FILE or stdin)
  ble [--duration N] Mac-side link test: connection, speed, packet integrity
                     (no J-Link needed; runs via the TCC bundle, see ble_host)
  cm4 <addr> [size]  safe CM4 read via the on-firmware probe service
  live <addr> [w] [--rate HZ]  poll a memory location while running

All subcommands share one connection. Use --serial to pick a probe.

Examples:
  tools/arachnid.py halt
  tools/arachnid.py regs
  tools/arachnid.py wp set s_advertising rw 1   # watch the advertising flag
  tools/arachnid.py bp set hciEvtProcessMsg      # symbol names resolve too
  tools/arachnid.py vcatch 6                     # catch HardFault
  tools/arachnid.py rtt --timeout 5
  tools/arachnid.py capture --timeout 10 --wait-for 'boot complete' --out log.txt
  tools/arachnid.py capture --timeout 5 --json   # NDJSON events for CI/LLM
  tools/arachnid.py rtt-send 'help'              # host -> target console input
  tools/arachnid.py health --recover
  tools/arachnid.py diag --timeout 2 --tail 20
  tools/arachnid.py diag-decode --file /tmp/diag.log  # offline, no probe
  tools/arachnid.py ble --duration 8            # link test from the Mac side
  tools/arachnid.py cm4 0x3c1552 16
  tools/arachnid.py live s_advertising 1 --rate 2
"""

import argparse
import json
import pathlib
import re
import sys
import time

import pylink

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import arachnid_diag  # noqa: E402
import ble_ids  # noqa: E402
import devtools
from arachnid_diag import (  # noqa: E402
    DIAG_GLOBAL_NAMES,
    DIAG_HEALTH_KEYS,
    IPC_DIAG_NAMES,
    TickRebootDetector,
    classify_capture_line,
    format_ble_event,
    format_diag_interpretation,
    format_diag_report,
    format_gatt_event,
    guard_decision,
    health_verdict_line,
    interpret_diag,
    is_ble_image,  # noqa: F401  (re-exported for callers/tests)
    parse_diag_log,
)
from devtools import (
    connect_debug,
    default_elf,
    find_jlink_library,
    select_probe,
    symbol_address,
    timestamp_prefix,
)

# The one diagnostics check that touches a build artifact (the linker map via
# devtools.symbol_address) receives its resolver here; arachnid_diag stays free
# of J-Link / probe imports. Late-bound so patching symbol_address still works.
arachnid_diag.set_symbol_resolver(lambda elf, name: symbol_address(elf, name))


AIRCR = 0xE000ED0C


SYSRESETREQ = 0x05FA0004
# s_rtt_cb lives in a linker section that MOVES between builds (it landed at
# 0x200018EC for the Gyrfalcon build, 0x2000186C for an older one). A stale
# hardcoded address silently streams nothing. Resolve it from the ELF symbols
# at runtime; verify the "SEGGER RTT" signature before trusting it.


LEGACY_RTT_CB = 0x2000186C
# Set from --elf so symbol resolution always matches the flashed image layout.


ELF_OVERRIDE = None


def current_elf():
    return ELF_OVERRIDE if ELF_OVERRIDE else default_elf()


def rtt_cb_address(jlink):
    """RTT control block address via the shared devtools helper.

    Delegates to devtools.rtt_cb_address() — ELF symbol first, signature
    self-check over SWD, SRAM scan fallback — the canonical resolution every
    tool (rtt_log, hil_test, arachnid) shares. Returns (address, ok); ok is
    False only when the shared resolution failed and we fell back to the
    unvalidated legacy address for pre-symbol builds.
    """
    shared = getattr(devtools, "rtt_cb_address", None)
    if shared is not None:
        try:
            return shared(current_elf(), jlink), True
        except RuntimeError:
            return LEGACY_RTT_CB, False
    # Historical local resolution, kept only if the shared helper is absent.
    try:
        addr = symbol_address(current_elf(), "s_rtt_cb")
        if addr is not None:
            return addr, True
    except Exception:
        pass
    return LEGACY_RTT_CB, False


def open_jlink(serial):
    j = pylink.JLink(lib=pylink.library.Library(str(find_jlink_library())))
    try:
        return connect_debug(j, serial)
    except RuntimeError as error:
        raise SystemExit(f"arachnid: {error}") from error


def probe_serial(serial):
    """Concrete probe serial for sub-tool delegation (health/cm4).

    Auto-detects the unique connected probe when --serial was not given, and
    fails with an explicit list of available serials on zero/multiple probes
    (devtools.select_probe, the same logic rtt_log uses).
    """
    if serial is not None:
        return serial
    j = pylink.JLink(lib=pylink.library.Library(str(find_jlink_library())))
    try:
        return select_probe(j, None)
    except RuntimeError as error:
        raise SystemExit(f"arachnid: {error}") from error


def resolve(value):
    """Resolve a value that may be a symbol name or a hex/decimal number."""
    try:
        return int(value, 0)
    except ValueError:
        pass
    try:
        return symbol_address(current_elf(), value)
    except RuntimeError as error:
        raise SystemExit(f"cannot resolve {value!r} as number or symbol") from error


REG_NAMES = {
    "r0": 0,
    "r1": 1,
    "r2": 2,
    "r3": 3,
    "r4": 4,
    "r5": 5,
    "r6": 6,
    "r7": 7,
    "r8": 8,
    "r9": 9,
    "r10": 10,
    "r11": 11,
    "r12": 12,
    "sp": 13,
    "lr": 14,
    "pc": 15,
    "xpsr": 16,
    "msp": 17,
    "psp": 18,
    "primask": 24,
    "control": 27,
}


def cmd_regs(j):
    j.halt()
    names = [
        "R0",
        "R1",
        "R2",
        "R3",
        "R4",
        "R5",
        "R6",
        "R7",
        "R8",
        "R9",
        "R10",
        "R11",
        "R12",
        "SP",
        "LR",
        "PC",
        "XPSR",
    ]
    vals = j.register_read_multiple(list(range(17)))
    for n, v in zip(names, vals, strict=True):
        print(f"{n:5s} = 0x{v:08x}")
    j.restart()


def cmd_mem(j, addr, length, width):
    j.halt()
    addr = resolve(addr)
    if width == 8:
        data = bytes(j.memory_read(addr, length))
        for off in range(0, len(data), 16):
            chunk = data[off : off + 16]
            hexs = " ".join(f"{b:02x}" for b in chunk)
            asc = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
            print(f"{addr + off:08x}  {hexs:<48}  {asc}")
    elif width == 32:
        n = max(1, length // 4)
        vals = j.memory_read32(addr, n)
        for i, v in enumerate(vals):
            print(f"{addr + 4 * i:08x}  {v:08x}")
    else:
        raise SystemExit("--w supports 8 or 32")
    j.restart()


def cmd_watchpoint(j, action, addr, mode, size):
    if action == "list":
        for i in range(8):
            try:
                info = j.watchpoint_info(i)
                print(f"wp[{i}]: {info}")
            except Exception:
                pass
        return
    if action == "clearall":
        j.watchpoint_clear_all()
        print("all watchpoints cleared")
        return
    addr = resolve(addr)
    if action == "set":
        # access_size is in BITS: 8/16/32, or None for any size.
        j.watchpoint_set(
            addr, access_size=size, read=(mode in ("r", "rw")), write=(mode in ("w", "rw"))
        )
        size_label = "any" if size is None else f"{size}-bit"
        print(f"watchpoint set on 0x{addr:08x} ({mode}, {size_label})")
    elif action == "clear":
        j.watchpoint_clear(addr)
        print(f"watchpoint cleared on 0x{addr:08x}")


def cmd_breakpoint(j, action, addr, cond):
    if action == "list":
        for i in range(j.num_available_breakpoints()):
            try:
                print(f"bp[{i}]: {j.breakpoint_info(i)}")
            except Exception:
                pass
        return
    if action == "clearall":
        j.breakpoint_clear_all()
        print("all breakpoints cleared")
        return
    addr = resolve(addr)
    if action == "set":
        j.hardware_breakpoint_set(addr, thumb=True)
        print(f"hardware breakpoint at 0x{addr:08x}")
    elif action == "soft":
        j.software_breakpoint_set(addr)
        print(f"software breakpoint at 0x{addr:08x}")
    elif action == "cond":
        j.hardware_breakpoint_set(addr, thumb=True)
        cond_note = "evaluate in the debugger session"
        print(f"conditional breakpoint at 0x{addr:08x} (condition: {cond}; {cond_note})")
    elif action == "clear":
        try:
            j.breakpoint_clear(addr)
            print(f"breakpoint cleared at 0x{addr:08x}")
        except Exception as e:
            print(f"could not clear: {e}")


def cmd_reset(j, halt):
    j.reset(halt=halt)
    print("reset issued" + (" (halted at reset vector)" if halt else ""))


def cmd_vcatch(j, num):
    if num is None:
        vc_help = "1=reset, 2=halt, 4=stackerr, 6=hardfault, 0xffffffff=all"
        print(f"vector catch: set with e.g. {vc_help}")
        return
    j.set_vector_catch(int(num, 0))
    print(f"vector catch set to 0x{int(num, 0):x}")


def diag_read_u32(elf, jlink, name):
    """Read one exported u32 from SRAM; -1 when symbol or read is absent.

    Pure with respect to the core: memory_read32 only, never halt/reset.
    """
    try:
        address = symbol_address(elf, name)
        return jlink.memory_read32(address, 1)[0]
    except Exception:
        return -1


def cmd_diag_decode(args):
    """Offline half of `diag`: classify a saved log without touching hardware."""
    if args.file:
        text = pathlib.Path(args.file).read_text(encoding="utf-8", errors="replace")
    else:
        text = sys.stdin.read()
    fields = parse_diag_log(text)
    if not fields:
        print("diag-decode: no [ARACHNID-DIAG]/[DIAG] lines found", file=sys.stderr)
        return 1
    print(format_diag_interpretation(interpret_diag(fields)))
    return 0


def _sysresetreq(j):
    """SYSRESETREQ — the reset rtt_log and the flash tool use (both cores)."""
    j.memory_write32(AIRCR, [SYSRESETREQ])
    time.sleep(0.5)


def resolve_rtt_block(j, label):
    """RTT control block address for rtt/capture/rtt-send.

    Delegates to devtools.rtt_cb_address() — ELF symbol, signature self-check,
    SRAM scan (the canonical shared resolution). Falls back to the legacy
    address with a warning when no control block can be located.
    """
    addr, resolved = rtt_cb_address(j)
    if not resolved:
        print(
            f"[{label}] WARNING: no RTT control block found via the ELF symbol "
            f"or a SRAM signature scan; falling back to legacy "
            f"0x{LEGACY_RTT_CB:08X}. If nothing streams, the firmware is not "
            f"running or the control block moved (resolve it: arachnid "
            f"resolves from the .map at runtime)."
        )
    return addr


def rtt_start_checked(j, addr, label):
    """Start RTT channel 0 at a verified control block address."""
    j.rtt_start(block_address=addr)
    time.sleep(0.2)


def _emit_json(event):
    sys.stdout.write(json.dumps(event) + "\n")
    sys.stdout.flush()


def _stamped(line, ts):
    return timestamp_prefix(ts) + line


def _capture_line(line, wait_res, reboot, out, json_mode, ts):
    """Handle one streamed line; returns True when --wait-for matched."""
    if any(w.search(line) for w in wait_res):
        sys.stdout.write(line + "\n")
        sys.stdout.flush()
        if out is not None:
            out.write(_stamped(line, ts) + "\n")
            out.flush()
        return True
    regression = reboot.feed(line)
    if regression is not None:
        note = f"[RTT-DETECT] device rebooted: tick {regression[0]}ms -> {regression[1]}ms"
        if json_mode:
            _emit_json({"ts": round(ts, 3), "kind": "reboot", "line": note})
        else:
            print(note, file=sys.stderr)
    if json_mode:
        _emit_json({"ts": round(ts, 3), "kind": classify_capture_line(line), "line": line})
    else:
        sys.stdout.write(line + "\n")
        sys.stdout.flush()
    if out is not None:
        out.write(_stamped(line, ts) + "\n")
        out.flush()
    return False


def cmd_capture(j, args):
    """One bounded RTT session for LLM/CI use.

    Defaults to --no-reset so attaching never clobbers a running device;
    --reset opts into the SYSRESETREQ rtt_log issues. --json emits NDJSON
    events {ts, kind, line} (heartbeat/[CM4RD]/[RTT-CONSOLE]/log + reboot);
    --out tees a [HH:MM:SS.mmm]-prefixed copy; --wait-for prints the matching
    line and exits 0.
    """
    if args.reset:
        _sysresetreq(j)
    addr = resolve_rtt_block(j, "capture")
    rtt_start_checked(j, addr, "capture")
    deadline = time.monotonic() + (args.timeout if args.timeout else 10.0)
    pending = ""
    wait_res = [re.compile(w) for w in (args.wait_for or [])]
    reboot = TickRebootDetector(reset_margin_ms=args.reset_margin_ms)
    out = open(args.out, "w", encoding="utf-8") if args.out else None
    try:
        while time.monotonic() < deadline:
            try:
                data = j.rtt_read(0, 4096)
            except Exception:
                time.sleep(0.1)
                continue
            if not data:
                time.sleep(0.05)
                continue
            pending += bytes(data).decode(errors="replace")
            while "\n" in pending:
                line, pending = pending.split("\n", 1)
                if _capture_line(line, wait_res, reboot, out, args.json, time.time()):
                    return
        if pending:
            _capture_line(pending, wait_res, reboot, out, args.json, time.time())
    finally:
        if out is not None:
            out.close()
        try:
            j.rtt_stop()
        except Exception:
            pass


def cmd_rtt_send(j, args):
    """Write one line to the RTT down channel (host -> target console input)."""
    if args.reset:
        _sysresetreq(j)
    addr = resolve_rtt_block(j, "rtt-send")
    rtt_start_checked(j, addr, "rtt-send")
    payload = args.line.encode("utf-8") + b"\n"
    try:
        written = j.rtt_write(0, payload)
    except Exception as exc:
        raise SystemExit(
            f"[rtt-send] FAIL: the J-Link refused the RTT down-channel write "
            f"({exc}). The flashed firmware lacks the RTT down channel "
            f"(console input): SEGGER_RTT_Init leaves MaxNumDownBuffers=0 and "
            f"nothing calls SEGGER_RTT_Read in images flashed before the "
            f"console-input support. Flash a newer image and retry — this tool "
            f"never modifies the firmware."
        ) from exc
    if not written:
        raise SystemExit(
            "[rtt-send] FAIL: wrote 0 bytes — the down buffer is full or the "
            "flashed firmware never armed it (MaxNumDownBuffers=0)."
        )
    print(f"[rtt-send] sent {written} bytes to RTT channel 0: {args.line!r}")


def cmd_rtt(
    j, timeout, filt=None, fail_fast=False, reboots=False, reset_margin_ms=3000, no_timestamps=False
):
    """Stream RTT channel 0 with optional regex filter, fail-fast exit and
    device-reboot (tick rebound) detection. Exit code 2 on a fail-fast match.
    Lines are prefixed with a host-side [HH:MM:SS.mmm] timestamp unless
    --no-timestamps.
    """
    fail_re = re.compile(r"FAIL|\[ERROR\]|HardFault|ASSERT|WEDGED")
    filt_re = re.compile(filt) if filt else None
    tick_prev, tick_seen = None, 0
    rtt_start_checked(j, resolve_rtt_block(j, "rtt"), "rtt")
    deadline = time.monotonic() + (timeout if timeout else 5.0)
    pending = ""
    while time.monotonic() < deadline:
        try:
            data = j.rtt_read(0, 4096)
        except Exception:
            time.sleep(0.1)
            continue
        if data:
            pending += bytes(data).decode(errors="replace")
            while "\n" in pending:
                line, pending = pending.split("\n", 1)
                if filt_re and not filt_re.search(line):
                    continue
                if fail_fast and fail_re.search(line):
                    print(f"arachnid rtt: FAIL-FAST matched: {line[:160]}", file=sys.stderr)
                    raise SystemExit(2)
                if no_timestamps:
                    sys.stdout.write(line + "\n")
                else:
                    sys.stdout.write(_stamped(line, time.time()) + "\n")
                sys.stdout.flush()
                if reboots:
                    m = re.search(r"tick (\d+) ms", line)
                    if m:
                        new_tick = int(m.group(1))
                        tick_seen += 1
                        if (
                            tick_prev is not None
                            and tick_prev - new_tick > reset_margin_ms
                            and tick_seen > 1
                        ):
                            print(
                                f"[RTT-DETECT] device rebooted: tick {tick_prev}ms -> {new_tick}ms",
                                file=sys.stderr,
                            )
                        tick_prev = new_tick
        else:
            time.sleep(0.05)
    if pending:
        if not filt_re or filt_re.search(pending):
            sys.stdout.write(pending)
        sys.stdout.flush()
    try:
        j.rtt_stop()
    except Exception:
        pass


def cmd_gatt(args):
    """Host-side GATT probe: scan -> connect -> discover -> read (no J-Link).

    Delegates to tools/ble_gatt_test.py (the P2 HIL gate's host script) with
    the same stage naming, so `make arachnid ARGS="gatt --dump"` reproduces
    the gate's host half with full diagnostics.

    On macOS the script runs inside the tools/ble_host.py bundle, because
    CoreBluetooth SIGABRTs any process whose responsible app has no Bluetooth
    usage description — which is every editor and agent shell, and was how this
    command used to fail: exit 134, no output, no traceback. Elsewhere there is
    no TCC and the script runs directly. Either way bleak is provisioned by
    `uv run --with`, unchanged.
    """
    import os
    import subprocess

    import ble_host

    proj = pathlib.Path(__file__).resolve().parent.parent
    script = proj / "tools" / "ble_gatt_test.py"
    argv = [
        "--name",
        args.name,
        "--scan-timeout",
        str(args.scan_timeout),
        "--operation-timeout",
        str(args.operation_timeout),
    ]
    if args.dump:
        argv.append("--dump")
    if args.scan_only:
        argv.append("--scan-only")
    if args.pair:
        argv.append("--pair")

    command = ble_host.uv_command(script, "bleak==3.0.2")

    if sys.platform != "darwin":
        print(f"[gatt] {' '.join(command + argv)}")
        return subprocess.call(command + argv, env=dict(os.environ))

    bundle = ble_host.responsible_bundle()
    if bundle is not None and ble_host.bluetooth_usage_description(bundle) is None:
        print(
            f"note     {bundle.name} has no NSBluetoothAlwaysUsageDescription, so an\n"
            f"         in-process CoreBluetooth call would be SIGABRTed by TCC.\n"
            f"         Running inside the generated bundle instead."
        )

    events, timed_out = ble_host.run_via_bundle(
        argv,
        command=command,
        # The device may need the full scan window before a single stage runs,
        # and pairing can wait on a user prompt, so the budget is the script's
        # own timeouts plus room for both.
        timeout=args.scan_timeout + args.operation_timeout + 60.0,
        on_event=lambda event: print(line) if (line := format_gatt_event(event)) else None,
    )
    if timed_out:
        print(
            "ERROR    GATT test did not finish; the bundle may be waiting on a "
            "TCC or pairing prompt"
        )
        return 1
    done = events[-1] if events else {}
    return int(done.get("rc", 1))


def cmd_diag(j, args):
    """Non-halting BLE boot diagnostics: safe SRAM reads + bounded RTT tail.

    Reuses connect_debug's target-identity constants, ap510l_radio's INFO1
    decoder and ble_radio_health's health decoder. No halt, no break/watchpoint,
    no reset and no BLE scan — the safe-SWD guard does not apply here.
    """
    import ap510l_radio
    import ble_radio_health as h

    elf = current_elf()
    try:
        chippn = j.memory_read32(devtools.MCUCTRL_CHIPPN, 1)[0]
        vendor_id = j.memory_read32(devtools.MCUCTRL_VENDORID, 1)[0]
        sku = j.memory_read32(devtools.MCUCTRL_SKU, 1)[0]
        target = f"CHIPPN=0x{chippn:08x} SKU=0x{sku:08x} VENDORID=0x{vendor_id:08x}"
    except Exception as exc:
        target = f"unreadable ({exc})"

    # Controller image status: four INFO1 words, read-only. The radio tool's
    # decoder/validator is the single source of the BLE-image compatibility
    # rule; failures are reported, never provisioned around.
    try:
        words = j.memory_read32(ap510l_radio.INFO1_EXTIMG_ADDR, ap510l_radio.INFO1_WORD_COUNT)
        info = ap510l_radio.decode_radio_info(words)
        ap510l_radio.validate_radio_info(words)
        controller = (
            f"OK type={info['type']} version=0x{info['version']:08x} "
            f"range=0x{info['start']:08x}..0x{info['end']:08x}"
        )
    except Exception as exc:
        controller = f"unreadable ({exc})"

    report = {"elf": str(elf), "target": target, "controller": controller}
    for key, name in DIAG_GLOBAL_NAMES:
        report[key] = diag_read_u32(elf, j, name)
    report["ipc"] = {key: diag_read_u32(elf, j, name) for key, name in IPC_DIAG_NAMES}
    try:
        raw = bytes(
            j.memory_read(symbol_address(elf, "g_mini_ble_health"), h.MINI_HEALTH_FULL_BYTES)
        )
        report["health"] = h.parse_mini_health(raw)
    except Exception:
        report["health"] = dict.fromkeys(DIAG_HEALTH_KEYS, -1)

    # Bounded RTT tail through the capture helpers; attaching RTT neither
    # halts the M55 nor resets the CM4. Stop at the first full tail so the
    # command stays short even on a chatty boot log.
    tail = []
    try:
        rtt_start_checked(j, resolve_rtt_block(j, "diag"), "diag")
        deadline = time.monotonic() + (args.timeout if args.timeout else 1.0)
        pending = ""
        while time.monotonic() < deadline and len(tail) < args.tail:
            try:
                data = j.rtt_read(0, 4096)
            except Exception:
                time.sleep(0.1)
                continue
            if not data:
                time.sleep(0.05)
                continue
            pending += bytes(data).decode(errors="replace")
            while "\n" in pending:
                line, pending = pending.split("\n", 1)
                tail.append(line.rstrip("\r"))
        if pending:
            tail.append(pending.rstrip("\r"))
    finally:
        try:
            j.rtt_stop()
        except Exception:
            pass

    print(format_diag_report(report, tail[-args.tail :] if args.tail > 0 else []))
    # Opt-in only: the default diag output stays byte-for-byte unchanged.
    if getattr(args, "explain", False):
        print(format_diag_interpretation(interpret_diag(report)))


def cmd_live(j, addr, width, rate, count):
    addr = resolve(addr)
    print(f"live polling 0x{addr:08x} ({width}B) at {rate} Hz; Ctrl-C to stop")
    deadline = time.monotonic() + (count / rate if count else 3600)
    while time.monotonic() < deadline:
        try:
            if width == 1:
                v = j.memory_read(addr, 1)[0]
            elif width == 4:
                v = j.memory_read32(addr, 1)[0]
            else:
                v = int.from_bytes(bytes(j.memory_read(addr, width)), "little")
            print(f"{time.strftime('%H:%M:%S')}  0x{v:0{width * 2}x}")
        except Exception as e:
            print(f"read failed: {e}")
        time.sleep(1.0 / rate)


def cmd_ble(args):
    """Mac-side link test. Needs no J-Link — this is the other end of the wire."""
    import ble_host
    import ble_probe  # noqa: F401  (imported to fail early if the module is broken)

    tools = pathlib.Path(__file__).resolve().parent
    bundle = ble_host.responsible_bundle()
    if bundle is not None and ble_host.bluetooth_usage_description(bundle) is None:
        print(
            f"note     {bundle.name} has no NSBluetoothAlwaysUsageDescription, so an\n"
            f"         in-process CoreBluetooth call would be SIGABRTed by TCC.\n"
            f"         Running inside the generated bundle instead."
        )

    events, timed_out = ble_host.run_via_bundle(
        [
            "--duration",
            str(args.duration),
            "--scan-timeout",
            str(args.scan_timeout),
            "--latency-probes",
            str(args.latency_probes),
        ],
        python=sys.executable,
        script=str(tools / "ble_probe.py"),
        timeout=args.duration + args.scan_timeout + 45.0,
        on_event=lambda event: print(line) if (line := format_ble_event(event)) else None,
    )
    if timed_out:
        print("ERROR    probe did not finish; the bundle may be waiting on a TCC prompt")
        return 1
    done = events[-1] if events else {}
    return int(done.get("rc", 1))


def main():
    p = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    p.add_argument(
        "--serial",
        type=int,
        default=None,
        help="J-Link probe serial (default: auto-detect the unique connected "
        "probe; fails listing available serials when zero or multiple are "
        "connected)",
    )
    p.add_argument(
        "--elf",
        default=None,
        help="Firmware ELF for symbol resolution (default: devtools.default_elf(), "
        "which prefers build/gcc-release — pass the build you actually flashed, "
        "e.g. --elf build/gcc-debug/branchos, so s_rtt_cb etc. resolve "
        "against the right image layout)",
    )
    sub = p.add_subparsers(dest="cmd", required=True)

    def add_guard_flags(parser):
        parser.add_argument(
            "--force",
            action="store_true",
            help="override the safe-SWD guard on the BLE image (you accept the "
            "radio-wedge risk; see docs/BLE_RADIO_RECOVERY.md)",
        )
        parser.add_argument(
            "--health-checked",
            action="store_true",
            help="you ran `arachnid health` and it printed ARACHNID-HEALTH: OK",
        )

    sub.add_parser("connect")
    halt_p = sub.add_parser("halt")
    add_guard_flags(halt_p)
    sub.add_parser("go")
    r = sub.add_parser("reset")
    r.add_argument("--halt", action="store_true")
    s = sub.add_parser("step")
    add_guard_flags(s)
    s.add_argument("--count", type=int, default=1)
    sub.add_parser("regs")
    rg = sub.add_parser("reg")
    rg.add_argument("action", choices=("get", "set"))
    rg.add_argument("name")
    rg.add_argument("value", nargs="?")
    m = sub.add_parser("mem")
    m.add_argument("addr")
    m.add_argument("length", type=int, nargs="?", default=64)
    m.add_argument("--w", type=int, choices=(8, 32), default=8)
    m32 = sub.add_parser("mem32")
    m32.add_argument("addr")
    wr = sub.add_parser("wr32")
    wr.add_argument("addr")
    wr.add_argument("value", type=lambda s: int(s, 0))
    bp = sub.add_parser("bp")
    add_guard_flags(bp)
    bp.add_argument("action", choices=("set", "soft", "cond", "list", "clear", "clearall"))
    bp.add_argument("addr", nargs="?")
    bp.add_argument("cond", nargs="?")
    wp = sub.add_parser("wp")
    add_guard_flags(wp)
    wp.add_argument("action", choices=("set", "list", "clear", "clearall"))
    wp.add_argument("addr", nargs="?")
    wp.add_argument("mode", nargs="?", default="rw", choices=("r", "w", "rw"))
    wp.add_argument(
        "size", nargs="?", type=int, default=None, help="access size in bits (8/16/32; default any)"
    )
    vc = sub.add_parser("vcatch")
    add_guard_flags(vc)
    vc.add_argument("num", nargs="?")
    rt = sub.add_parser("rtt")
    rt.add_argument("--timeout", type=float)
    rt.add_argument("--filter", metavar="RE", default=None, help="only print matching lines")
    rt.add_argument(
        "--fail-fast",
        action="store_true",
        help="exit 2 on first line matching FAIL/[ERROR]/HardFault/ASSERT/WEDGED",
    )
    rt.add_argument(
        "--reboots",
        action="store_true",
        help="report tick rebounds in the frame heartbeat (device self-reset)",
    )
    rt.add_argument("--reset-margin-ms", type=int, default=3000)
    rt.add_argument(
        "--no-timestamps",
        action="store_true",
        help="do not prefix each line with a host-side [HH:MM:SS.mmm] timestamp",
    )
    cap = sub.add_parser(
        "capture",
        help="one bounded RTT session (LLM/CI friendly): --timeout, --wait-for, --out, --json",
    )
    cap.add_argument(
        "--timeout",
        type=float,
        default=10.0,
        help="exit after SECS (default 10; capture is always bounded)",
    )
    cap.add_argument(
        "--wait-for",
        metavar="RE",
        action="append",
        default=None,
        help="repeatable: print the matching line and exit 0 as soon as it streams",
    )
    cap.add_argument(
        "--out",
        metavar="FILE",
        default=None,
        help="also tee a [HH:MM:SS.mmm]-prefixed copy of the stream to FILE",
    )
    cap.add_argument(
        "--json",
        action="store_true",
        help="emit NDJSON events {ts, kind, line} instead of raw lines "
        "(kind: heartbeat/[CM4RD]/[RTT-CONSOLE]/log + reboot)",
    )
    cap_reset = cap.add_mutually_exclusive_group()
    cap_reset.add_argument(
        "--reset", action="store_true", help="SYSRESETREQ before attaching (default: no reset)"
    )
    cap_reset.add_argument(
        "--no-reset",
        action="store_true",
        help="do not reset before attaching (default; attaching never clobbers a running device)",
    )
    cap.add_argument(
        "--reset-margin-ms",
        type=int,
        default=3000,
        help="tick drop larger than this emits a reboot event (default 3000)",
    )
    rs = sub.add_parser(
        "rtt-send",
        help="write a line to the RTT down channel (host -> target console input)",
    )
    rs.add_argument("line", help="the line to send (a newline is appended)")
    rs_reset = rs.add_mutually_exclusive_group()
    rs_reset.add_argument(
        "--reset", action="store_true", help="SYSRESETREQ before attaching (default: no reset)"
    )
    rs_reset.add_argument(
        "--no-reset",
        action="store_true",
        help="do not reset before attaching (default)",
    )
    gt = sub.add_parser(
        "gatt",
        help="host-side GATT probe: scan -> connect -> discover -> read (no J-Link)",
    )
    gt.add_argument("--name", default=ble_ids.DEVICE_NAME)
    gt.add_argument("--scan-timeout", type=float, default=20.0)
    gt.add_argument("--operation-timeout", type=float, default=15.0)
    gt.add_argument("--dump", action="store_true", help="always print the discovered service table")
    gt.add_argument("--scan-only", action="store_true", help="scan only; do not connect")
    gt.add_argument("--pair", action="store_true", help="also exercise pairing + encrypted command")
    sub.add_parser("health")
    dg = sub.add_parser(
        "diag",
        help="non-halting BLE boot diagnostics: safe SRAM reads + bounded RTT tail",
    )
    dg.add_argument(
        "--timeout",
        type=float,
        default=1.0,
        help="RTT boot-tail capture seconds (default 1; bounded)",
    )
    dg.add_argument(
        "--tail",
        type=int,
        default=12,
        help="last N RTT lines to print (default 12)",
    )
    dg.add_argument(
        "--explain",
        action="store_true",
        help="append a pure offline decoding of the stage/ipc state (no extra probe I/O)",
    )
    dd = sub.add_parser(
        "diag-decode",
        help="decode a saved `diag` report / RTT log offline; no probe, ELF or hardware",
    )
    dd.add_argument(
        "--file",
        default=None,
        help="saved diag log (default: stdin)",
    )
    bl = sub.add_parser("ble")
    bl.add_argument("--duration", type=float, default=5.0, help="capture seconds")
    bl.add_argument("--scan-timeout", type=float, default=12.0)
    bl.add_argument("--latency-probes", type=int, default=5)
    cm = sub.add_parser("cm4")
    cm.add_argument("addr", type=lambda s: int(s, 0))
    cm.add_argument("size", type=int, nargs="?", default=16)
    lv = sub.add_parser("live")
    lv.add_argument("addr")
    lv.add_argument("width", type=int, nargs="?", default=1)
    lv.add_argument("--rate", type=float, default=1.0)
    lv.add_argument("--count", type=int, default=0)

    args = p.parse_args()
    global ELF_OVERRIDE
    if args.elf:
        ELF_OVERRIDE = args.elf
    cmd = args.cmd

    # Safe-SWD guard: halting the M55 on the BLE image wedges the CM4 radio.
    # Refuse halt/step/bp-set/wp-set/vcatch there unless the user proved the
    # radio is healthy (--health-checked) or explicitly accepts the risk
    # (--force). The creative image and bookkeeping actions pass through.
    refused, reason = guard_decision(
        cmd,
        getattr(args, "action", None),
        current_elf(),
        getattr(args, "force", False),
        getattr(args, "health_checked", False),
    )
    if refused:
        print(f"arachnid: {reason}", file=sys.stderr)
        raise SystemExit(1)

    if cmd == "connect":
        j = pylink.JLink(lib=pylink.library.Library(str(find_jlink_library())))
        print("probes:", j.connected_emulators())
        return

    # The BLE/GATT probes look at the link from the Mac side; opening the
    # probe here would demand hardware they never touch.
    if cmd == "ble":
        raise SystemExit(cmd_ble(args))
    if cmd == "gatt":
        raise SystemExit(cmd_gatt(args))
    # Pure decoding needs neither a probe nor an ELF — never open J-Link here.
    if cmd == "diag-decode":
        raise SystemExit(cmd_diag_decode(args))

    j = open_jlink(args.serial)
    try:
        if cmd == "halt":
            j.halt()
            print("halted")
        elif cmd == "go":
            j.restart()
            print("running")
        elif cmd == "reset":
            cmd_reset(j, args.halt)
        elif cmd == "step":
            j.halt()
            for _ in range(args.count):
                j.step()
            pc = j.register_read(15) & 0xFFFFFFFF
            print(f"stepped {args.count} instruction(s); PC=0x{pc:08x}")
        elif cmd == "regs":
            cmd_regs(j)
        elif cmd == "reg":
            reg = REG_NAMES[args.name.lower()]
            if args.action == "get":
                j.halt()
                val = j.register_read(reg) & 0xFFFFFFFF
                print(f"{args.name} = 0x{val:08x}")
                j.restart()
            else:
                j.halt()
                j.register_write(reg, int(args.value, 0))
                print(f"{args.name} = {args.value}")
                j.restart()
        elif cmd == "mem":
            cmd_mem(j, args.addr, args.length, args.w)
        elif cmd == "mem32":
            j.halt()
            val = j.memory_read32(resolve(args.addr), 1)[0]
            print(f"0x{resolve(args.addr):08x} = 0x{val:08x}")
            j.restart()
        elif cmd == "wr32":
            j.halt()
            j.memory_write32(resolve(args.addr), [args.value])
            print(f"wrote 0x{args.value:x}")
            j.restart()
        elif cmd == "bp":
            cmd_breakpoint(j, args.action, args.addr, args.cond)
        elif cmd == "wp":
            cmd_watchpoint(j, args.action, args.addr, args.mode, args.size)
        elif cmd == "vcatch":
            cmd_vcatch(j, args.num)
        elif cmd == "rtt":
            cmd_rtt(
                j,
                args.timeout,
                filt=args.filter,
                fail_fast=args.fail_fast,
                reboots=args.reboots,
                reset_margin_ms=args.reset_margin_ms,
                no_timestamps=args.no_timestamps,
            )
        elif cmd == "capture":
            cmd_capture(j, args)
        elif cmd == "rtt-send":
            cmd_rtt_send(j, args)
        elif cmd == "diag":
            cmd_diag(j, args)
        elif cmd == "health":
            import contextlib
            import io

            import ble_radio_health as h

            if j.opened():
                j.close()
            serial = probe_serial(args.serial)
            sys.argv = ["ble_radio_health.py", "--serial", str(serial)]
            if ELF_OVERRIDE:
                # Keep the ELF the caller picked (FIXME: without this the
                # health tool read the wrong image's symbols and misreported
                # the host state as Cordio on miniBLE images).
                sys.argv += ["--elf", ELF_OVERRIDE]
            report = io.StringIO()
            with contextlib.redirect_stdout(report):
                h.main()
            sys.stdout.write(report.getvalue())
            sys.stdout.flush()
            # Machine-readable verdict line CI / --health-checked key off.
            print(health_verdict_line(report.getvalue()))
        elif cmd == "cm4":
            import cm4_readmem as cr

            if j.opened():
                j.close()
            serial = probe_serial(args.serial)
            sys.argv = [
                "cm4_readmem.py",
                "--serial",
                str(serial),
                "--addr",
                hex(args.addr),
                "--size",
                str(args.size),
            ]
            cr.main()
        elif cmd == "live":
            cmd_live(j, args.addr, args.width, args.rate, args.count)
    finally:
        if j.opened():
            j.close()


if __name__ == "__main__":
    main()
