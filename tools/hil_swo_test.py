#!/usr/bin/env python3
"""Require a passing firmware heartbeat from a connected board over SWO."""

import argparse
import os
import selectors
import subprocess
import sys
import time

from devtools import find_jlink_executable

REQUIRED_MARKERS = frozenset(("application", "bluetooth"))
FAILURE_PREFIX = "[HIL] FAIL:"


def viewer_command(viewer, device, cpu_frequency, swo_frequency, probe_serial=None):
    command = [
        viewer,
        "-device",
        device,
        "-cpufreq",
        cpu_frequency,
        "-swofreq",
        swo_frequency,
        "-swoattach",
        "1",
        "-itmport",
        "0",
    ]
    if probe_serial:
        command.extend(["-SelectEmuBySN", probe_serial])
    return command


def update_pass_markers(line, seen):
    if "CMSIS-NN=PASS" in line or "CMSIS-NN smoke test: PASS" in line:
        seen.add("application")
    if "BLE advertising started as AP510DL-BLE (bare metal)" in line:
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


def reset_target(probe_serial=None):
    """Reset the target over SWD so the SWO viewer (already attached) catches
    the whole boot, including the app's SWO/ITM enable and success markers."""
    import pylink
    from pylink.enums import JLinkInterfaces

    jlink = pylink.JLink()
    serials = sorted(int(info.SerialNumber) for info in jlink.connected_emulators())
    if probe_serial is not None:
        if probe_serial not in serials:
            raise RuntimeError(f"probe {probe_serial} not connected; available: {serials}")
        selected = probe_serial
    elif len(serials) == 1:
        selected = serials[0]
    elif not serials:
        raise RuntimeError("no USB J-Link probe is connected")
    else:
        raise RuntimeError(
            f"multiple J-Link probes connected ({serials}); pass --probe-serial"
        )
    jlink.open(selected)
    jlink.set_tif(JLinkInterfaces.SWD)
    jlink.connect("Cortex-M55", speed=4000)
    try:
        jlink.reset()
    finally:
        jlink.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--viewer")
    parser.add_argument("--device", default="Cortex-M55")
    parser.add_argument("--cpu-frequency", default="48000000")
    parser.add_argument("--swo-frequency", default="1000000")
    parser.add_argument("--probe-serial")
    parser.add_argument("--timeout", type=float, default=20.0)
    args = parser.parse_args()

    viewer = args.viewer or str(find_jlink_executable("swo"))

    # Reset the board *before* launching the SWO viewer. The bootloader takes
    # ~2 s to validate, then the app's am_bsp_low_power_init() adds another
    # 2 s before its SWO/ITM enable, so the viewer (starting within a second)
    # attaches while the app is still booting and captures the full trace:
    # "CMSIS-NN smoke test: PASS" / "BLE advertising started" on ITM port 0.
    # Resetting after the viewer is impossible: the viewer holds the probe
    # exclusively, so a second pylink connection is rejected.
    reset_target(args.probe_serial)

    command = viewer_command(
        viewer,
        args.device,
        args.cpu_frequency,
        args.swo_frequency,
        args.probe_serial,
    )

    process = subprocess.Popen(
        command,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        bufsize=0,
    )
    deadline = time.monotonic() + args.timeout

    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)
    seen_markers = set()
    pending = ""
    try:
        while time.monotonic() < deadline:
            remaining = max(0.0, deadline - time.monotonic())
            events = selector.select(timeout=min(0.5, remaining))
            chunk = os.read(process.stdout.fileno(), 4096) if events else b""
            if chunk:
                pending += chunk.decode(errors="replace")
                while "\n" in pending:
                    line, pending = pending.split("\n", 1)
                    if process_output_line(line + "\n", seen_markers):
                        print("Hardware smoke test: PASS (application and Bluetooth initialized)")
                        return
            elif process.poll() is not None:
                if pending and process_output_line(pending, seen_markers):
                    print("Hardware smoke test: PASS (application and Bluetooth initialized)")
                    return
                raise RuntimeError(f"SWO viewer exited with {process.returncode}")
        if pending:
            process_output_line(pending, seen_markers)
        missing = ", ".join(sorted(REQUIRED_MARKERS - seen_markers))
        raise TimeoutError(f"missing SWO success markers: {missing}")
    finally:
        selector.close()
        process.terminate()
        try:
            process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            process.kill()


if __name__ == "__main__":
    try:
        main()
    except (FileNotFoundError, RuntimeError, TimeoutError) as error:
        print(f"Hardware smoke test: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
