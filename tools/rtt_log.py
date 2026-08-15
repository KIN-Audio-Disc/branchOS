#!/usr/bin/env python3
"""Stream SEGGER RTT channel 0 output from a connected board.

Replaces the old SWO/ITM console (`make view` / `make run`). RTT is a
circular buffer in SRAM that the J-Link reads directly — no ITM/TPIU/SWO
pin or debug-power-domain configuration needed.

Usage:
    tools/rtt_log.py [--probe-serial SN] [--timeout SECS] [--filter RE]
    tools/rtt_log.py --fail-fast --timeout 60          # exit 2 on FAIL/ERROR
    tools/rtt_log.py --reboots --timeout 60            # report tick rebounds
"""

import argparse
import re
import sys
import time

import pylink
from pylink.enums import JLinkInterfaces

# Lines matching these substrings make --fail-fast exit non-zero (default set;
# use --fail-fast-pattern to override).
FAIL_FAST_DEFAULTS = ("FAIL", "[ERROR]", "HardFault", "ASSERT", "assert", "UNHANDLED", "WEDGED")


def select_probe(jlink, probe_serial):
    serials = sorted(int(info.SerialNumber) for info in jlink.connected_emulators())
    if probe_serial is not None:
        probe_serial = int(probe_serial)
        if probe_serial not in serials:
            raise RuntimeError(f"probe {probe_serial} not connected; available: {serials}")
        return probe_serial
    if len(serials) == 1:
        return serials[0]
    if not serials:
        raise RuntimeError("no USB J-Link probe is connected")
    raise RuntimeError(f"multiple J-Link probes connected ({serials}); pass --probe-serial")


# The firmware's RTT control block is a file-static in a dedicated linker
# section (src/segger_rtt.c, .rtt_cb), so its address is not exported. J-Link's
# default RTT search does not always find it; scan the SRAM ranges ourselves
# for the 16-byte "SEGGER RTT" signature and give the address to rtt_start().
RTT_SIGNATURE = b"SEGGER RTT\x00\x00\x00\x00\x00\x00"
RTT_SCAN_RANGES = (
    (0x20000000, 0x20040000),  # MCU_TCM (current .rtt_cb home)
    (0x20080000, 0x20200000),  # SHARED_SRAM (prior layout)
)


def find_rtt_block(jlink):
    for base, size in RTT_SCAN_RANGES:
        addr = base
        while addr < base + size:
            try:
                chunk = bytes(jlink.memory_read(addr, 4096))
            except Exception:
                chunk = b""
            offset = chunk.find(RTT_SIGNATURE)
            if offset >= 0:
                return addr + offset
            addr += max(len(chunk), 4)
    raise RuntimeError("RTT control block not found in SRAM (is the firmware running?)")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--device", default="Cortex-M55")
    parser.add_argument("--probe-serial")
    parser.add_argument(
        "--timeout", type=float, default=None, help="exit after SECS (default: stream forever)"
    )
    parser.add_argument(
        "--no-reset",
        action="store_true",
        help="do not reset the core; just stream whatever is in the RTT buffer",
    )
    parser.add_argument(
        "--filter",
        metavar="RE",
        default=None,
        help="only print lines matching this regex (boot log, health, HCI lines)",
    )
    parser.add_argument(
        "--fail-fast",
        action="store_true",
        help="exit 2 as soon as a line matches --fail-fast-pattern (CI gates)",
    )
    parser.add_argument(
        "--fail-fast-pattern",
        metavar="RE",
        default="(" + "|".join(re.escape(d) for d in FAIL_FAST_DEFAULTS) + ")",
        help="regex that triggers --fail-fast (default: FAIL/[ERROR]/HardFault/ASSERT/WEDGED)",
    )
    parser.add_argument(
        "--reboots",
        action="store_true",
        help="detect and report tick rebounds in the frame heartbeat line "
        "(a value falling by more than RESET_MARGIN_MS with fresh lines either "
        "side means the device reset itself)",
    )
    parser.add_argument(
        "--reset-margin-ms",
        type=int,
        default=3000,
        help="tick drop larger than this reports a reboot (default 3000)",
    )
    args = parser.parse_args()

    filt = re.compile(args.filter) if args.filter else None
    fail_fast = re.compile(args.fail_fast_pattern)
    # tick_* is both the reset detector's state and today's "last tick" for
    # detecting a jump *backward* across a reset boundary.
    tick_prev, tick_seen = None, 0

    jlink = pylink.JLink()
    jlink.open(select_probe(jlink, args.probe_serial))
    jlink.set_tif(JLinkInterfaces.SWD)
    # 8000 kHz matches the flash tool (ap510l_flash.py); lower speeds can fail
    # on this on-board probe.
    jlink.connect(args.device, speed=8000)

    if not args.no_reset:
        # pylink's reset() can confuse this EVB's core (generic Cortex-M55
        # mode cannot drive the reset pin reliably). Use the same SYSRESETREQ
        # the flash tool uses, which restarts both cores together.
        jlink.memory_write32(0xE000ED0C, [0x05FA0004])
        time.sleep(0.5)

    # Give the J-Link the RTT control block address explicitly — its default
    # search does not always find the custom .rtt_cb section.
    jlink.rtt_start(block_address=find_rtt_block(jlink))
    time.sleep(0.2)

    deadline = time.monotonic() + args.timeout if args.timeout else None
    pending = ""
    try:
        while True:
            if deadline is not None and time.monotonic() >= deadline:
                break
            try:
                data = jlink.rtt_read(0, num_bytes=4096)
            except Exception:
                time.sleep(0.1)
                continue
            if data:
                pending += bytes(data).decode(errors="replace")
                while "\n" in pending:
                    line, pending = pending.split("\n", 1)
                    if filt and not filt.search(line):
                        continue
                    sys.stdout.write(line + "\n")
                    sys.stdout.flush()
                    if args.fail_fast and fail_fast.search(line):
                        print(
                            f"rtt_log: FAIL-FAST matched: {line[:160]}",
                            file=sys.stderr,
                        )
                        sys.exit(2)
                    if args.reboots:
                        m = re.search(r"tick (\d+) ms", line)
                        if m:
                            tick_new = int(m.group(1))
                            tick_seen += 1
                            if (
                                tick_prev is not None
                                and tick_prev - tick_new > args.reset_margin_ms
                                and tick_seen > 1
                            ):
                                print(
                                    "[RTT-DETECT] device rebooted: "
                                    f"tick {tick_prev}ms -> {tick_new}ms (line {tick_seen})",
                                    file=sys.stderr,
                                )
                            tick_prev = tick_new
            else:
                time.sleep(0.05)
        if pending:
            if not filt or filt.search(pending):
                sys.stdout.write(pending)
            else:
                pending = ""
            sys.stdout.flush()
    finally:
        try:
            jlink.rtt_stop()
        except Exception:
            pass
        jlink.close()


if __name__ == "__main__":
    try:
        main()
    except (FileNotFoundError, RuntimeError) as error:
        print(f"rtt_log: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
