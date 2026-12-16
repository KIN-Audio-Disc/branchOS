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

The boot-init decoders (`parse_mini_health`, `interpret_diag_state`) are pure:
they need no probe and can classify a saved `m55_state()` dict offline. The
solved bring-up state is stage=6 ready (radio=0, opmode=0, advertising=1,
ipc_sync_responses>=1); stage=3 was the historical A870 bind-timeout failure,
not the expected result.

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
import ble_ids  # noqa: E402
from devtools import (
    connect_debug,
    default_elf,
    find_jlink_library,
    symbol_address,
    timestamp_prefix,
)

DEVICE_NAMES = ble_ids.DEVICE_NAMES
SERVICE_UUID = ble_ids.KDP_SERVICE_UUID
AIRCR = 0xE000ED0C
SYSRESETREQ = 0x05FA0004
# Set from --elf so symbol resolution always matches the flashed image layout.
ELF = None


# g_mini_ble_health layout (ports/miniBLE/hci_mini.h). The first 8 u32 are the
# original struct; the recovery counters were appended after adv_belief so both
# directions of version skew degrade gracefully — an old tool reading a new
# image still decodes the prefix, and this parser tolerates a 32-byte image
# from before the recovery work by reporting those counters as 0.
MINI_HEALTH_BASE_WORDS = 8
MINI_HEALTH_FULL_WORDS = 13
MINI_HEALTH_BASE_BYTES = MINI_HEALTH_BASE_WORDS * 4
MINI_HEALTH_FULL_BYTES = MINI_HEALTH_FULL_WORDS * 4

# Boot-init diagnostics exported by ble_mini_host.c. A missing symbol (older
# image or --gc-sections) reads as -1, never as a plausible zero.
DIAG_GLOBALS = (
    ("diag_stage", "g_ble_mini_diag_stage"),
    ("diag_status", "g_ble_mini_diag_status"),
    ("diag_radio_status", "g_ble_mini_diag_radio_status"),
    ("diag_opmode_status", "g_ble_mini_diag_opmode_status"),
)


def read_diag_globals(jlink):
    """Read the four boot-diagnostic globals with a -1 fallback per field.

    Safe SRAM reads only: no halt, no reset, no radio scan. Used by the
    human-readable health line; the verdict logic never consults these.
    """
    values = {key: -1 for key, _name in DIAG_GLOBALS}
    for key, name in DIAG_GLOBALS:
        try:
            address = symbol_address(ELF, name)
            values[key] = jlink.memory_read32(address, 1)[0]
        except Exception:
            pass
    return values


def parse_mini_health(raw):
    """Decode the miniBLE g_mini_ble_health struct (13 x u32 LE). Pure, testable.

    Returns the same dict keys m55_state() emits for the Cordio image, plus
    the miniBLE-specific counters (hci_err / evt_dropped / hci_events / ltk)
    so the report line shows them. host_kind tells the caller which image the
    state came from.

    The recovery counters (conn_streak / conn_resets / stale_resets /
    hci_wedges) come from src/ble_recovery.c via src/ble_mini_host.c. They read
    as 0 against a pre-recovery 32-byte image rather than raising, so the tool
    still runs against an older flash.
    """
    if len(raw) < MINI_HEALTH_BASE_BYTES:
        raise ValueError(
            f"mini health struct is {len(raw)} bytes, expected at least {MINI_HEALTH_BASE_BYTES}"
        )
    evt, cmpl, err, dropped, ltk, opens, drops, adv = [
        int.from_bytes(raw[i * 4 : i * 4 + 4], "little") for i in range(MINI_HEALTH_BASE_WORDS)
    ]

    if len(raw) >= MINI_HEALTH_FULL_BYTES:
        unusable, resets, stale, wedges, streak = [
            int.from_bytes(raw[i * 4 : i * 4 + 4], "little")
            for i in range(MINI_HEALTH_BASE_WORDS, MINI_HEALTH_FULL_WORDS)
        ]
    else:
        unusable = resets = stale = wedges = streak = 0

    return {
        "advertising": adv,
        "diag_stage": 0,
        "cmd_cmpl": cmpl,
        "le_meta": 0,
        # The Cordio s_conn_drops counts connections that closed WITHOUT ever
        # becoming usable, not every disconnect. Report the same thing here so
        # the two hosts' "conn_drops" mean the same thing; the raw disconnect
        # total stays available as disconnects.
        "conn_drops": unusable,
        "disconnects": drops,
        "conn_streak": streak,
        "conn_resets": resets,
        "connections": max(opens - drops, 0),
        "stale_resets": stale,
        "hci_wedges": wedges,
        "hci_events": evt,
        "hci_err": err,
        "evt_dropped": dropped,
        "ltk": ltk,
        "host_kind": "miniBLE",
    }


def verdict(host_advertising, on_air, connectable=None, connections=0):
    """Classify the radio state (pure, testable).

    host_advertising: the M55 host's s_advertising flag (1 = host believes it
    is advertising). on_air: whether a host BLE scan found the device.
    connectable: optional tri-state (True/False/None) from a real GATT
    connect+discover attempt. When the device is on air but a connection drops
    mid-discovery ("disconnected"), that is a wedge class the visibility-only
    check misses — advertising stays up while incoming connections fail.
    connections: the M55 host's s_connections. A device that is invisible
    while it still believes a connection is open is the HALF-OPEN form of the
    wedge (docs/BLE_RADIO_RECOVERY.md §6.3): the peer went away, the
    controller never emitted DM_CONN_CLOSE_IND, so advertising was never
    re-armed and nothing on the M55 side ever noticed. It is reported
    separately from a plain WEDGED because the cause and the recovery differ —
    the connection-stale watchdog should clear it within ~30 s on its own.
    """
    if connections and on_air is not True:
        return "HALF_OPEN"
    if host_advertising != 1:
        return "NOT_ADVERTISING"
    if on_air is False:
        return "WEDGED"
    if on_air is True and connectable is False:
        return "CONN_DROP"  # on air, but connections fail — needs recovery
    if on_air is True:
        return "HEALTHY"
    return "WEDGED"


def m55_state(jlink):
    """Safe M55 SRAM read of the miniBLE host's exported g_mini_ble_health
    struct (present in every miniBLE build), plus the boot-init diagnostics.
    The Cordio-era fallback (s_advertising / hciEvtStats / s_conn_*) was
    removed with the legacy host (P3, 2026-08-16); an image without a symbol
    is reported as an all-minus state rather than crashed on.
    """
    try:
        raw = bytes(
            jlink.memory_read(symbol_address(ELF, "g_mini_ble_health"), MINI_HEALTH_FULL_BYTES)
        )
        state = parse_mini_health(raw)
    except Exception:
        state = {
            "advertising": -1,
            "diag_stage": -1,
            "cmd_cmpl": -1,
            "le_meta": -1,
            "conn_drops": -1,
            "disconnects": -1,
            "conn_streak": -1,
            "conn_resets": -1,
            "connections": -1,
            "stale_resets": -1,
            "hci_wedges": -1,
            "hci_events": -1,
            "hci_err": -1,
            "evt_dropped": -1,
            "ltk": -1,
            "opens": -1,
            "drops": -1,
            "host_kind": "miniBLE",
        }
    # The boot-stage globals may resolve even when the health struct does not
    # (or vice versa); merge them independently, each with its own -1 fallback.
    state.update(read_diag_globals(jlink))
    return state


DIAG_READY_STAGE = 6
DIAG_STAGE_NAMES = {
    0: "pre-init",
    1: "bond-store-init",
    2: "mb_init",
    3: "mini_ble_init",
    4: "tx-power",
    5: "adv_start",
    6: "ready",
}


def interpret_diag_state(state):
    """Decode the boot-init fields of an `m55_state()` dict offline (pure).

    No J-Link, no BLE: -1 means a symbol was absent (unknown, not a reading),
    and 0xFFFFFFFF in the opmode/rss fields means the driver never reached the
    request. The A870 evidence is the ipc_notify/sync counters plus a zero
    rss_opmode_req_status; pass those keys in when the caller has read them.
    """

    def number(key):
        try:
            return int(state.get(key, -1))
        except (TypeError, ValueError):
            return -1

    stage = number("diag_stage")
    status = number("diag_status")
    radio = number("diag_radio_status")
    opmode = number("diag_opmode_status")
    adv = number("advertising")
    notify = number("ipc_notify_calls")
    sync = number("ipc_sync_responses")
    opmode_req = number("rss_opmode_req_status")

    # stage=6 already means "init returned 0"; status=-1 means the field
    # was not captured, not a board failure.
    init_ready = stage == DIAG_READY_STAGE and status in (0, -1)
    radio_ok = radio == 0
    opmode_ok = opmode == 0
    advertising_ok = adv == 1
    a870_configured = None
    if all(value >= 0 for value in (notify, sync, opmode_req)):
        a870_configured = notify >= 1 and sync >= 1 and opmode_req == 0

    if init_ready and radio_ok and opmode_ok and advertising_ok and a870_configured is not False:
        verdict = "READY"
    elif (
        stage == 3
        or (status != -1 and status != 0)
        or (radio != -1 and radio != 0)
        or (opmode != -1 and opmode != 0)
        or (adv != -1 and adv != 1)
        or a870_configured is False
    ):
        verdict = "FAIL"
    else:
        verdict = "UNKNOWN"

    return {
        "stage": stage,
        "stage_name": DIAG_STAGE_NAMES.get(stage, "unknown"),
        "status": status,
        "radio_status": radio,
        "opmode_status": opmode,
        "advertising": adv,
        "ipc_notify_calls": notify,
        "ipc_sync_responses": sync,
        "rss_opmode_req_status": opmode_req,
        "init_ready": init_ready,
        "radio_ok": radio_ok,
        "opmode_ok": opmode_ok,
        "advertising_ok": advertising_ok,
        "a870_configured": a870_configured,
        "verdict": verdict,
    }


def format_diag_state_hint(info):
    """One-line offline summary of `interpret_diag_state()` (pure)."""
    a870 = {True: "observed", False: "absent", None: "unknown"}[info["a870_configured"]]
    return (
        f"[DIAG-STATE] {info['verdict']} stage={info['stage']}({info['stage_name']}) "
        f"radio={info['radio_status']} opmode={info['opmode_status']} "
        f"adv={info['advertising']} a870={a870}"
    )


def ble_scan(timeout=8.0):
    """Scan for the device; returns (name, rssi, svcs) or None.

    Runs out-of-process inside the TCC bundle when this process would be killed
    for touching CoreBluetooth (tools/ble_host.py explains why that is not a
    permission the user can grant). Without this the whole tool dies with
    SIGABRT before printing a single line, which is how it spent this session
    reporting nothing at all.
    """
    import ble_host

    if ble_host.direct_bluetooth_would_abort():
        scan, _ = ble_host.scan_via_bundle(scan_timeout=timeout)
        if scan is None or not scan.get("found"):
            return None
        return (scan.get("name") or "", scan.get("rssi"), scan.get("services") or [])

    from bleak import BleakScanner

    devices = asyncio.run(BleakScanner.discover(timeout=timeout, return_adv=True))
    for _addr, (dev, adv) in devices.items():
        name = dev.name or ""
        svcs = [s.lower() for s in (getattr(adv, "service_uuids", None) or [])]
        if name in DEVICE_NAMES or SERVICE_UUID.lower() in svcs:
            return (name, adv.rssi, svcs)
    return None


def ble_connect_check(timeout=10.0):
    """Try a real GATT connect+discover; returns True/False/None.

    True  = connected and discovered the custom service (fully connectable)
    False = device found but the connection dropped before discovery
            ("disconnected") — the CONN_DROP wedge class
    None  = not found / scan failed (caller should rely on ble_scan)
    """
    import ble_host

    if ble_host.direct_bluetooth_would_abort():
        scan, check = ble_host.scan_via_bundle(scan_timeout=timeout, connect_check=True)
        if scan is None or not scan.get("found"):
            return None
        return bool(check.get("connectable")) if check else False

    from bleak import BleakClient, BleakScanner

    device = asyncio.run(
        BleakScanner.find_device_by_name(lambda n: n in DEVICE_NAMES, timeout=timeout)
    )
    if device is None:
        return None
    try:
        client = BleakClient(device, timeout=timeout)
        asyncio.run(client.connect())
        try:
            if not client.is_connected:
                return False
            services = asyncio.run(client.get_services())
            ok = any(str(s.uuid).lower() == SERVICE_UUID.lower() for s in services)
            return ok
        finally:
            asyncio.run(client.disconnect())
    except Exception:
        return False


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
        "e.g. --elf build/gcc-debug/branchos, so s_advertising etc. "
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

        # A visibility-only scan misses the CONN_DROP wedge (advertising up,
        # connections failing) — probe connectability whenever the device is
        # on air so recovery can catch it.
        connectable = None
        if seen is not None:
            connectable = ble_connect_check(timeout=8.0)

        # A negative read means the symbol is missing (older image); do not let
        # that masquerade as an open connection.
        conns = state["connections"] if state["connections"] > 0 else 0
        v = verdict(state["advertising"], seen is not None, connectable, conns)
        if v == "HEALTHY":
            assert seen is not None
            verdict_label = f"HEALTHY ({seen[0]}, rssi={seen[1]})"
        else:
            verdict_label = v

        mini_extra = ""
        if state.get("hci_err") is not None:
            mini_extra = (
                f" hci_evt={state['hci_events']} hci_err={state['hci_err']} "
                f"evt_dropped={state['evt_dropped']} ltk={state['ltk']} "
                # drop= above is the unusable-connection count (Cordio
                # semantics); this is the raw disconnect total, so the two
                # together show what fraction of links never became usable.
                f"disconn={state['disconnects']}"
            )
        print(
            timestamp_prefix() + f"{verdict_label} | "
            f"host={state.get('host_kind', '?')} host_adv={state['advertising']} "
            f"diag_stage={state['diag_stage']} "
            f"diag_status={state['diag_status']} "
            f"diag_radio={state['diag_radio_status']} "
            f"diag_opmode={state['diag_opmode_status']} "
            f"cmd_cmpl={state['cmd_cmpl']} le_meta={state['le_meta']} "
            f"conns={state['connections']} "
            f"drop={state['conn_drops']} streak={state['conn_streak']} "
            f"reset={state['conn_resets']} stale={state['stale_resets']} "
            f"hciwedge={state['hci_wedges']}{mini_extra}"
        )
        if state.get("hci_err", 0):
            print(
                "  -> the host saw HCI command-completes with non-zero status; "
                "this is the controller rejecting our framing (CM4 dispatcher "
                "shift) or a misconfigured command. See [HCI-ERR]/[HCI] RTT lines."
            )
        if state.get("evt_dropped", 0):
            print(
                "  -> the host event demux dropped HCI events it does not handle "
                "(adv reports, conn/PHY/data updates); a controller state machine "
                "may be stalling invisibly."
            )
        if state["hci_wedges"] and state["hci_wedges"] != -1:
            print(
                "  -> the CM4 stopped answering HCI commands; no host-side reset "
                "recovers this form. Power cycle the device."
            )

        if verdict_label.startswith("HALF_OPEN"):
            # Do NOT SYSRESETREQ here even under --recover: the device-side
            # connection-stale watchdog clears this form itself within
            # STALE+PROBE (~30 s), and resetting from the host would destroy
            # the very evidence that it does. Watch stale= climb instead.
            print("  -> half-open connection; device-side stale watchdog should clear it (~30 s)")

        if verdict_label.startswith(("WEDGED", "CONN_DROP")) and args.recover:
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
