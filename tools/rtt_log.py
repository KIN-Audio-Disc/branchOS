#!/usr/bin/env python3
"""Stream SEGGER RTT channel 0 output from a connected board.

Replaces the old SWO/ITM console (`make view` / `make run`). RTT is a
circular buffer in SRAM that the J-Link reads directly — no ITM/TPIU/SWO
pin or debug-power-domain configuration needed.

Usage:
    tools/rtt_log.py [--probe-serial SN] [--timeout SECS]
"""

import argparse
import sys
import time

import pylink
from pylink.enums import JLinkInterfaces


def select_probe(jlink, probe_serial):
    serials = sorted(int(info.SerialNumber) for info in jlink.connected_emulators())
    if probe_serial is not None:
        if probe_serial not in serials:
            raise RuntimeError(f"probe {probe_serial} not connected; available: {serials}")
        return probe_serial
    if len(serials) == 1:
        return serials[0]
    if not serials:
        raise RuntimeError("no USB J-Link probe is connected")
    raise RuntimeError(f"multiple J-Link probes connected ({serials}); pass --probe-serial")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--device", default="Cortex-M55")
    parser.add_argument("--probe-serial")
    parser.add_argument(
        "--timeout", type=float, default=None, help="exit after SECS (default: stream forever)"
    )
    args = parser.parse_args()

    jlink = pylink.JLink()
    jlink.open(select_probe(jlink, args.probe_serial))
    jlink.set_tif(JLinkInterfaces.SWD)
    jlink.connect(args.device, speed=4000)

    # Reset and let the app boot so its boot markers flow through RTT.
    jlink.reset()
    time.sleep(0.5)
    jlink.rtt_start()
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
                    sys.stdout.write(line + "\n")
                    sys.stdout.flush()
            else:
                time.sleep(0.05)
        if pending:
            sys.stdout.write(pending)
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
