#!/usr/bin/env python3
"""BLE radio health check + auto-recovery.

The "invisible advertising" wedge (docs/BLE_RADIO_RECOVERY.md) is a silent TX
failure inside the CM4 controller's link layer: the host reports "BLE
advertising started", but no host scanner sees the device. The M55-side state
is byte-identical healthy vs wedged, so the ONLY reliable detector is an
actual RF scan from a host BLE adapter.

This tool:
  1. checks the M55-side bring-up state (safe J-Link SRAM reads),
  2. scans for the device over BLE (bleak),
  3. reports HEALTHY / WEDGED / NOT_ADVERTISING,
  4. with --recover, SYSRESETREQs and re-verifies when wedged.

Usage:
    tools/ble_radio_health.py                  # check only
    tools/ble_radio_health.py --recover        # check + SYSRESETREQ if wedged
    tools/ble_radio_health.py --watch 10       # poll every 10 s, recover on wedge
"""

import argparse
import asyncio
import pathlib
import sys
import time

import pylink

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from devtools import connect_debug, default_elf, find_jlink_library, symbol_address

DEVICE_NAMES = ("KIN Media", "AP510DL-BLE")
SERVICE_UUID = "19b10000-0000-537e-4f6c-d104768a1214"
AIRCR = 0xE000ED0C
SYSRESETREQ = 0x05FA0004
# Set from --elf so symbol resolution always matches the flashed image layout.
ELF = None


def verdict(host_advertising, on_air):
    """Classify the radio state (pure, testable).

    host_advertising: the M55 host's s_advertising flag (1 = host believes it
    is advertising). on_air: whether a host BLE scan found the device.
    """
    if host_advertising != 1:
        return "NOT_ADVERTISING"
    if on_air:
        return "HEALTHY"
    return "WEDGED"


def m55_state(jlink):
    """Safe M55 SRAM reads: returns the host-side bring-up state."""
    try:
        adv = jlink.memory_read(symbol_address(ELF, "s_advertising"), 1)[0]
    except Exception:
        adv = -1
    try:
        stage = jlink.memory_read(symbol_address(ELF, "s_ble_diag_stage"), 4)[0]
    except Exception:
        stage = -1
    try:
        stats = bytes(jlink.memory_read(symbol_address(ELF, "hciEvtStats"), 24))
        cmd_cmpl = int.from_bytes(stats[6:8], "little")
        le_meta = int.from_bytes(stats[18:20], "little")
    except Exception:
        cmd_cmpl = le_meta = -1
    return {"advertising": adv, "diag_stage": stage, "cmd_cmpl": cmd_cmpl, "le_meta": le_meta}


def ble_scan(timeout=8.0):
    """Scan for the device; returns (name, rssi, svcs) or None."""
    from bleak import BleakScanner

    devices = asyncio.run(BleakScanner.discover(timeout=timeout, return_adv=True))
    for _addr, (dev, adv) in devices.items():
        name = dev.name or ""
        svcs = [s.lower() for s in (getattr(adv, "service_uuids", None) or [])]
        if name in DEVICE_NAMES or SERVICE_UUID.lower() in svcs:
            return (name, adv.rssi, svcs)
    return None


def reset(jlink, serial):
    """SYSRESETREQ (the proven recovery), wait for boot."""
    try:
        jlink.halt()
    except Exception:
        pass
    jlink.memory_write32(AIRCR, [SYSRESETREQ])
    time.sleep(6)
    jlink.connect("Cortex-M55", speed=8000)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial", type=int, default=1160003512)
    parser.add_argument(
        "--elf",
        default=None,
        help="Firmware ELF for symbol resolution (default: devtools.default_elf(), "
        "which prefers build/gcc-release — pass the build you actually flashed, "
        "e.g. --elf build/gcc-debug/ap510dl_template, so s_advertising etc. "
        "resolve against the right image layout)",
    )
    parser.add_argument(
        "--recover", action="store_true", help="SYSRESETREQ and re-verify if the device is wedged"
    )
    parser.add_argument(
        "--watch",
        type=float,
        default=0,
        help="poll every N seconds; recover on wedge (0 = run once)",
    )
    args = parser.parse_args()
    if args.elf:
        global ELF
        ELF = str(args.elf)
    else:
        ELF = str(default_elf())

    jlink = pylink.JLink(lib=pylink.library.Library(str(find_jlink_library())))
    connect_debug(jlink, args.serial)

    while True:
        state = m55_state(jlink)
        seen = ble_scan(timeout=6.0)

        v = verdict(state["advertising"], seen is not None)
        if v == "HEALTHY":
            assert seen is not None
            verdict_label = f"HEALTHY ({seen[0]}, rssi={seen[1]})"
        else:
            verdict_label = v

        print(
            f"[{time.strftime('%H:%M:%S')}] {verdict_label} | "
            f"host_adv={state['advertising']} diag_stage={state['diag_stage']} "
            f"cmd_cmpl={state['cmd_cmpl']} le_meta={state['le_meta']}"
        )

        if verdict_label.startswith("WEDGED") and args.recover:
            print("  -> recovering with SYSRESETREQ...")
            reset(jlink, args.serial)
            time.sleep(3)
            state2 = m55_state(jlink)
            seen2 = ble_scan(timeout=6.0)
            print(
                f"  -> after reset: host_adv={state2['advertising']} "
                f"on_air={'YES' if seen2 else 'NO'}"
            )
            if not seen2:
                print("  !! still invisible after SYSRESETREQ — physical power-cycle needed")

        if args.watch <= 0:
            break
        time.sleep(args.watch)

    jlink.close()


if __name__ == "__main__":
    main()
