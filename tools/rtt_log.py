#!/usr/bin/env python3
"""Stream SEGGER RTT channel 0 output from a connected board.

Replaces the old SWO/ITM console (`make view` / `make run`). RTT is a
circular buffer in SRAM that the J-Link reads directly — no ITM/TPIU/SWO
pin or debug-power-domain configuration needed.

Usage:
    tools/rtt_log.py [--probe-serial SN] [--timeout SECS] [--filter RE]
    tools/rtt_log.py --fail-fast --timeout 60          # exit 2 on FAIL/ERROR
    tools/rtt_log.py --wait-for 'boot complete'        # exit 0 on match
    tools/rtt_log.py --reboots --timeout 60            # report tick rebounds
"""

import argparse
import re
import sys
import time

import pylink
from devtools import default_elf, rtt_cb_address, rtt_unblock_up0, timestamp_prefix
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


# RTT control block discovery is unified in devtools.rtt_cb_address():
# ELF symbol first (s_rtt_cb), signature-verified over SWD, with a SRAM
# signature scan as fallback. No per-tool scan copies anymore.
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--device", default="Cortex-M55")
    parser.add_argument("--probe-serial")
    parser.add_argument(
        "--elf",
        default=str(default_elf()),
        help="firmware ELF used to resolve the RTT control block symbol "
        "(default: current build image)",
    )
    parser.add_argument(
        "--wait-for",
        metavar="MARKER",
        action="append",
        default=[],
        help="regex: print the matching line and exit 0 as soon as it streams "
        "(repeatable; positive inverse of --fail-fast; bounded by --timeout, "
        "which then exits 1 if the marker never appears)",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=None,
        help="exit after SECS (default: stream forever). Without --wait-for a "
        "clean timeout exits 0; with --wait-for it exits 1 if no marker matched",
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
    parser.add_argument(
        "--no-timestamps",
        action="store_true",
        help="do not prefix each emitted line with a host-side [HH:MM:SS.mmm] "
        "timestamp (default: timestamps on)",
    )
    args = parser.parse_args()

    def line_prefix():
        """Host-side wall-clock prefix applied per emitted line."""
        return "" if args.no_timestamps else timestamp_prefix()

    filt = re.compile(args.filter) if args.filter else None
    fail_fast = re.compile(args.fail_fast_pattern)
    wait_for = [re.compile(marker) for marker in args.wait_for]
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
    # search does not always find the custom .rtt_cb section. The same
    # address feeds the RdOff sync below.
    cb_addr = rtt_cb_address(args.elf, jlink)
    jlink.rtt_start(block_address=cb_addr)
    time.sleep(0.2)

    deadline = time.monotonic() + args.timeout if args.timeout else None
    pending = ""

    # Host-side liveness watchdog: the historical silent-blackout failure (the
    # device's SKIP-mode ring filled unattended and every subsequent write was
    # dropped forever — WrOff frozen, RdOff never advanced). With TRIM + the
    # per-loop RdOff sync this should not trigger, but if the stream goes
    # quiet we want a loud marker, not another hour of silent confusion.
    silent_warn_s = 10.0
    if args.timeout is not None:
        silent_warn_s = max(min(args.timeout / 3.0, 10.0), 2.0)
    last_rx, silent_warned = time.monotonic(), False

    def note_rx():
        nonlocal last_rx, silent_warned
        last_rx = time.monotonic()
        silent_warned = False

    def note_silence():
        nonlocal last_rx, silent_warned
        if time.monotonic() - last_rx >= silent_warn_s and not silent_warned:
            print(
                f"[RTT-DETECT] no console bytes for {silent_warn_s:.0f}s — device print "
                "path silent? (check CB WrOff/RdOff, or re-attach)",
                file=sys.stderr,
            )
            silent_warned = True
            last_rx = time.monotonic()

    sys.stderr.write(
        f"rtt_log: attached; will warn if the stream is silent >{silent_warn_s:.0f}s\n"
    )
    sys.stderr.flush()

    def handle_line(line):
        """Emit one complete line; apply --fail-fast then --wait-for."""
        nonlocal tick_prev, tick_seen
        if filt and not filt.search(line):
            return
        sys.stdout.write(line_prefix() + line + "\n")
        sys.stdout.flush()
        if args.fail_fast and fail_fast.search(line):
            print(f"rtt_log: FAIL-FAST matched: {line[:160]}", file=sys.stderr)
            sys.exit(2)
        if wait_for and any(pattern.search(line) for pattern in wait_for):
            sys.exit(0)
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

    def process_batch(data):
        """Decode one rtt_read batch and emit its complete lines."""
        nonlocal pending
        pending += bytes(data).decode(errors="replace")
        while "\n" in pending:
            line, pending = pending.split("\n", 1)
            handle_line(line)

    def sync_up_ring():
        """Mirror the device's aUp[0].RdOff to its WrOff so the write path
        never wedges on a full ring. The J-Link drains its own copy but never
        writes RdOff back; any failure degrades to the current behavior."""
        try:
            rtt_unblock_up0(jlink, cb_addr)
        except Exception:
            pass

    # Attach: drain whatever the J-Link has already copied (stale ring
    # content from before this session), then sync the up ring so the device
    # never believes the ring is full. Bounded: a live device keeps producing,
    # so stop draining after 16 batches (64 KiB) and sync anyway.
    for _ in range(16):
        try:
            stale = jlink.rtt_read(0, num_bytes=4096)
        except Exception:
            break
        if not stale:
            break
        process_batch(stale)
        note_rx()
    sync_up_ring()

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
                note_rx()
                process_batch(data)
            else:
                note_silence()
                time.sleep(0.05)
            # Cheap sync after each batch: keeps the device's up ring from
            # ever looking full (the J-Link never writes RdOff back).
            sync_up_ring()
        # Flush any partial line on timeout. With --wait-for the partial line
        # may carry the marker (match → exit 0); without markers keep the
        # historical behavior: print the partial line and exit 0 cleanly.
        if pending:
            if wait_for:
                handle_line(pending)
            elif not filt or filt.search(pending):
                sys.stdout.write(line_prefix() + pending)
                sys.stdout.flush()
        if wait_for:
            print(
                "rtt_log: timed out waiting for --wait-for marker(s): " + ", ".join(args.wait_for),
                file=sys.stderr,
            )
            sys.exit(1)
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
