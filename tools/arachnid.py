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
  health [--recover] BLE radio health check (delegates to ble_radio_health.py)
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
  tools/arachnid.py health --recover
  tools/arachnid.py ble --duration 8            # link test from the Mac side
  tools/arachnid.py cm4 0x3c1552 16
  tools/arachnid.py live s_advertising 1 --rate 2
"""

import argparse
import pathlib
import sys
import time

import pylink

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from devtools import connect_debug, default_elf, find_jlink_library, symbol_address

DEFAULT_SERIAL = 1160003512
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


def rtt_cb_address():
    """s_rtt_cb resolved from the current ELF, with a signature self-check.

    Returns (address, ok) where ok is False when the control block does not
    carry the SEGGER RTT magic at that address (wrong symbol, missing build,
    or the firmware never called SEGGER_RTT_Init).
    """
    try:
        addr = symbol_address(current_elf(), "s_rtt_cb")
        if addr is not None:
            return addr, True
    except Exception:
        pass
    return LEGACY_RTT_CB, False


def open_jlink(serial):
    j = pylink.JLink(lib=pylink.library.Library(str(find_jlink_library())))
    return connect_debug(j, serial)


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


def cmd_rtt(j, timeout, filt=None, fail_fast=False, reboots=False, reset_margin_ms=3000):
    """Stream RTT channel 0 with optional regex filter, fail-fast exit and
    device-reboot (tick rebound) detection. Exit code 2 on a fail-fast match.
    """
    import re

    fail_re = re.compile(r"FAIL|\[ERROR\]|HardFault|ASSERT|WEDGED")
    filt_re = re.compile(filt) if filt else None
    tick_prev, tick_seen = None, 0
    addr, resolved = rtt_cb_address()
    if not resolved:
        print(
            f"[rtt] WARNING: s_rtt_cb not found in ELF; falling back to legacy "
            f"0x{LEGACY_RTT_CB:08X}. If nothing streams, the control block "
            f"moved (resolve it: arachnid resolves from the .map at runtime)."
        )
    # Read the 16-byte SEGGER RTT magic at the control block before trusting it.
    try:
        magic = j.memory_read(addr, 16)
        if bytes(magic) != b"SEGGER RTT\x00\x00\x00\x00\x00\x00":
            print(
                f"[rtt] ERROR: 0x{addr:08X} does not hold 'SEGGER RTT' "
                f"(got {bytes(magic)!r}). The firmware never ran SEGGER_RTT_Init "
                f"or this is the wrong address. Nothing below is boot output."
            )
    except Exception as exc:
        print(f"[rtt] ERROR: cannot read RTT control block at 0x{addr:08X}: {exc}")
    j.rtt_start(block_address=addr)
    time.sleep(0.2)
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
                sys.stdout.write(line + "\n")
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
    the gate's host half with full diagnostics. Runs through uv --with bleak
    exactly like the Makefile ble-hil-test target, so it works in any env.
    """
    import os
    import subprocess

    proj = str(pathlib.Path(__file__).resolve().parent.parent)
    script = os.path.join(proj, "tools", "ble_gatt_test.py")
    cmd = [
        "uv",
        "run",
        "--no-project",
        "--with",
        "bleak==3.0.2",
        "python",
        script,
        "--name",
        args.name,
        "--scan-timeout",
        str(args.scan_timeout),
        "--operation-timeout",
        str(args.operation_timeout),
    ]
    if args.dump:
        cmd.append("--dump")
    if args.scan_only:
        cmd.append("--scan-only")
    if args.pair:
        cmd.append("--pair")
    env = dict(os.environ)
    env.setdefault("UV_CACHE_DIR", os.path.join(proj, "build", "uv-cache"))
    print(f"[gatt] {' '.join(cmd)}")
    return subprocess.call(cmd, env=env)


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


def format_ble_event(event):
    """One probe event as a human line, or None to stay quiet.

    Pure so the unit suite can pin the report format without a radio.
    """
    kind = event.get("event")
    if kind == "scan":
        if not event.get("found"):
            return f"scan     NOT FOUND after {event.get('elapsed_ms', 0):.0f} ms\n" + (
                f"         {event['hint']}" if event.get("hint") else ""
            )
        rssi = event.get("rssi")
        rssi_text = f", rssi {rssi} dBm" if rssi is not None else ""
        return (
            f"scan     found {event.get('name')!r} in "
            f"{event.get('elapsed_ms', 0):.0f} ms{rssi_text}"
        )
    if kind == "connect":
        if not event.get("ok"):
            return (
                f"connect  FAILED after {event.get('elapsed_ms', 0):.0f} ms: {event.get('error')}"
            )
        return f"connect  ok in {event.get('elapsed_ms', 0):.0f} ms, ATT MTU {event.get('mtu')}"
    if kind == "gatt":
        return (
            f"gatt     service={event.get('service_present')} "
            f"kdp(1003)={event.get('kdp_notify')} "
            f"uplink(1004)={event.get('uplink_write')} "
            f"chars={event.get('characteristics')}"
        )
    if kind == "subscribe":
        return f"notify   subscribed in {event.get('elapsed_ms', 0):.0f} ms"
    if kind == "speed":
        return (
            f"speed    {event.get('verdict')}: {event.get('notifications_per_s')}/s "
            f"of {event.get('ceiling_per_s')}/s ceiling, "
            f"{event.get('kbytes_per_s')} kB/s over {event.get('duration_s')} s\n"
            f"         gaps median {event.get('gap_median_ms')} ms, "
            f"p95 {event.get('gap_p95_ms')} ms, worst {event.get('gap_max_ms')} ms "
            f"(stalled {100.0 * (event.get('stalled_fraction') or 0.0):.1f}% of the time)"
        )
    if kind == "packets":
        return (
            f"packets  {event.get('verdict')}: {event.get('frames_complete')} frames "
            f"({event.get('checkpoints')} checkpoints) from {event.get('chunks')} chunks, "
            f"{event.get('bytes')} B\n"
            f"         incomplete={event.get('frames_incomplete')} "
            f"crc={event.get('frames_crc_mismatch')} "
            f"gaps={event.get('gaps_detected')} "
            f"chunk_gaps={event.get('chunk_gaps')} "
            f"stale={event.get('stale_dropped')} "
            f"(worst run {event.get('worst_stale_streak')}) "
            f"superseded={event.get('frames_superseded')}"
        )
    if kind == "latency":
        if event.get("write_failed"):
            return (
                f"latency  UPLINK REFUSED: {event.get('error')}\n"
                f"         the mirror can receive but not be controlled "
                f"(…1004 requires encryption)"
            )
        if not event.get("probes"):
            return f"latency  no round trip ({event.get('note', 'unknown')})"
        return (
            f"latency  resync->checkpoint min {event.get('min_ms')} ms, "
            f"median {event.get('median_ms')} ms, max {event.get('max_ms')} ms "
            f"({event.get('probes')} probes)"
        )
    if kind == "error":
        return f"ERROR    {event.get('message')}"
    return None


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
    p.add_argument("--serial", type=int, default=DEFAULT_SERIAL)
    p.add_argument(
        "--elf",
        default=None,
        help="Firmware ELF for symbol resolution (default: devtools.default_elf(), "
        "which prefers build/gcc-release — pass the build you actually flashed, "
        "e.g. --elf build/gcc-debug/ap510dl_template, so s_rtt_cb etc. resolve "
        "against the right image layout)",
    )
    sub = p.add_subparsers(dest="cmd", required=True)

    sub.add_parser("connect")
    sub.add_parser("halt")
    sub.add_parser("go")
    r = sub.add_parser("reset")
    r.add_argument("--halt", action="store_true")
    s = sub.add_parser("step")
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
    bp.add_argument("action", choices=("set", "soft", "cond", "list", "clear", "clearall"))
    bp.add_argument("addr", nargs="?")
    bp.add_argument("cond", nargs="?")
    wp = sub.add_parser("wp")
    wp.add_argument("action", choices=("set", "list", "clear", "clearall"))
    wp.add_argument("addr", nargs="?")
    wp.add_argument("mode", nargs="?", default="rw", choices=("r", "w", "rw"))
    wp.add_argument(
        "size", nargs="?", type=int, default=None, help="access size in bits (8/16/32; default any)"
    )
    vc = sub.add_parser("vcatch")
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
    gt = sub.add_parser(
        "gatt",
        help="host-side GATT probe: scan -> connect -> discover -> read (no J-Link)",
    )
    gt.add_argument("--name", default="KIN Media")
    gt.add_argument("--scan-timeout", type=float, default=20.0)
    gt.add_argument("--operation-timeout", type=float, default=15.0)
    gt.add_argument("--dump", action="store_true", help="always print the discovered service table")
    gt.add_argument("--scan-only", action="store_true", help="scan only; do not connect")
    gt.add_argument("--pair", action="store_true", help="also exercise pairing + encrypted command")
    sub.add_parser("health")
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
            )
        elif cmd == "health":
            import ble_radio_health as h

            if j.opened():
                j.close()
            sys.argv = ["ble_radio_health.py", "--serial", str(args.serial)]
            if ELF_OVERRIDE:
                # Keep the ELF the caller picked (FIXME: without this the
                # health tool read the wrong image's symbols and misreported
                # the host state as Cordio on miniBLE images).
                sys.argv += ["--elf", ELF_OVERRIDE]
            h.main()
        elif cmd == "cm4":
            import cm4_readmem as cr

            if j.opened():
                j.close()
            sys.argv = [
                "cm4_readmem.py",
                "--serial",
                str(args.serial),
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
