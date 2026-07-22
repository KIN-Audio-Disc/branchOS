#!/usr/bin/env python3
"""Require a passing firmware heartbeat from a connected board over SWO."""

import argparse
import selectors
import subprocess
import sys
import time

from devtools import find_jlink_executable


def heartbeat_passed(line):
    return "CMSIS-NN=PASS" in line or "CMSIS-NN smoke test: PASS" in line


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

    command = [
        viewer,
        "-device",
        args.device,
        "-cpufreq",
        args.cpu_frequency,
        "-swofreq",
        args.swo_frequency,
        "-itmport",
        "0",
    ]
    if args.probe_serial:
        command.extend(["-SelectEmuBySN", args.probe_serial])

    process = subprocess.Popen(
        command,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )
    deadline = time.monotonic() + args.timeout
    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)
    try:
        while time.monotonic() < deadline:
            remaining = max(0.0, deadline - time.monotonic())
            events = selector.select(timeout=min(0.5, remaining))
            line = process.stdout.readline() if events else ""
            if line:
                sys.stdout.write(line)
                if heartbeat_passed(line):
                    print("Hardware smoke test: PASS")
                    return
            elif process.poll() is not None:
                raise RuntimeError(f"SWO viewer exited with {process.returncode}")
        raise TimeoutError("no passing firmware heartbeat received over SWO")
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
