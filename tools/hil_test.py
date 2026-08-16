#!/usr/bin/env python3
"""Require a passing firmware heartbeat from a connected board over SEGGER RTT."""

import argparse
import sys
import time

import pylink
from devtools import default_elf, rtt_cb_address
from hil_markers import BLE_ADV_STARTED, CMSIS_NN_PASS
from pylink.enums import JLinkInterfaces

REQUIRED_MARKERS = frozenset(("application", "bluetooth"))
FAILURE_PREFIX = "[HIL] FAIL:"


def update_pass_markers(line, seen):
    if CMSIS_NN_PASS in line or "CMSIS-NN smoke test: PASS" in line:
        seen.add("application")
    if BLE_ADV_STARTED in line:
        seen.add("bluetooth")
    return REQUIRED_MARKERS.issubset(seen)


def failure_from_line(line):
    marker = line.find(FAILURE_PREFIX)
    if marker < 0:
        return None
    return line[marker + len(FAILURE_PREFIX) :].strip() or "firmware reported failure"


def process_output_line(line, seen_markers):
    sys.stdout.write(line)
    sys.stdout.flush()
    failure = failure_from_line(line)
    if failure is not None:
        raise RuntimeError(f"firmware reported: {failure}")
    return update_pass_markers(line, seen_markers)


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
    parser.add_argument("--timeout", type=float, default=30.0)
    args = parser.parse_args()

    jlink = pylink.JLink()
    serials = sorted(int(info.SerialNumber) for info in jlink.connected_emulators())
    if args.probe_serial is not None:
        args.probe_serial = int(args.probe_serial)
        if args.probe_serial not in serials:
            raise RuntimeError(f"probe {args.probe_serial} not connected; available: {serials}")
        selected = args.probe_serial
    elif len(serials) == 1:
        selected = serials[0]
    elif not serials:
        raise RuntimeError("no USB J-Link probe is connected")
    else:
        raise RuntimeError(f"multiple J-Link probes connected ({serials}); pass --probe-serial")

    jlink.open(selected)
    jlink.set_tif(JLinkInterfaces.SWD)
    jlink.connect(args.device, speed=8000)

    # Locate the RTT control block while the (already-booted) firmware is
    # running; after a reset the scan can be unreliable on this probe.
    rtt_block = rtt_cb_address(args.elf, jlink)

    # pylink's reset() can confuse this EVB's core (generic Cortex-M55 mode
    # cannot drive the reset pin reliably). Use the same SYSRESETREQ the flash
    # tool uses, which restarts both cores together.
    jlink.memory_write32(0xE000ED0C, [0x05FA0004])
    time.sleep(0.5)

    # Start RTT — the firmware writes to channel 0 via SEGGER_RTT_Write().
    # Pass the control block address explicitly (J-Link's default search does
    # not always find the custom .rtt_cb section).
    jlink.rtt_start(block_address=rtt_block)
    time.sleep(0.2)

    seen_markers = set()
    pending = ""
    deadline = time.monotonic() + args.timeout

    try:
        while time.monotonic() < deadline:
            try:
                data = jlink.rtt_read(0, num_bytes=4096)
            except Exception:
                time.sleep(0.1)
                continue

            if data:
                chunk = bytes(data).decode(errors="replace")
                pending += chunk
                while "\n" in pending:
                    line, pending = pending.split("\n", 1)
                    sys.stdout.write(line + "\n")
                    sys.stdout.flush()
                    failure = failure_from_line(line)
                    if failure is not None:
                        raise RuntimeError(f"firmware reported: {failure}")
                    if update_pass_markers(line, seen_markers):
                        print("Hardware smoke test: PASS (application and Bluetooth initialized)")
                        return
            else:
                time.sleep(0.05)

        # Check any remaining data
        if pending:
            sys.stdout.write(pending)
            sys.stdout.flush()
            failure = failure_from_line(pending)
            if failure is not None:
                raise RuntimeError(f"firmware reported: {failure}")
            update_pass_markers(pending, seen_markers)

        missing = ", ".join(sorted(REQUIRED_MARKERS - seen_markers))
        raise TimeoutError(f"missing RTT success markers: {missing}")
    finally:
        try:
            jlink.rtt_stop()
        except Exception:
            pass
        jlink.close()


if __name__ == "__main__":
    try:
        main()
    except (FileNotFoundError, RuntimeError, TimeoutError) as error:
        print(f"Hardware smoke test: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
