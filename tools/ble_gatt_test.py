#!/usr/bin/env python3
"""Exercise the miniBLE GATT peripheral from a host BLE adapter.

P2 parity (docs/BLE_MIGRATION.md §3 P2): the miniBLE image exposes the KDP
chunk characteristic (notify), a Device Information service, the Status
(…1001) characteristic (read, 4-byte report), and the encrypted Command
(…1002) characteristic (read/write, 20 B fixed). Accessing the Command
characteristic triggers Just Works pairing + link encryption on macOS (accept
the system pairing prompt if one appears); the write is echoed back on read.

Two ways to run, one set of results
-----------------------------------
Directly, this prints `stage=...` lines for a person to read. On macOS that
only works from a terminal whose responsible app carries a Bluetooth usage
description — from an editor or agent shell CoreBluetooth SIGABRTs the process
before a single line is written (tools/ble_host.py explains why, at length).

So `--jsonl PATH` makes every stage an event as well, which is what lets this
same script run inside the generated bundle where LaunchServices gives it no
stdout at all. `make ble-hil-test` goes through `arachnid gatt`, which picks
the bundle when it is needed and reprints these events as the very same
`stage=` lines. Nothing about the test changes between the two paths — only
who is allowed to open the radio.
"""

import argparse
import asyncio
import sys
import time

import ble_ids  # noqa: E402  (tools/ dir is sys.path[0] when run as a script)

DEVICE_NAME = ble_ids.DEVICE_NAME
SERVICE_UUID = ble_ids.KDP_SERVICE_UUID
STATUS_UUID = ble_ids.STATUS_UUID
COMMAND_UUID = ble_ids.COMMAND_UUID
KDP_UUID = ble_ids.KDP_UUID
DIS_SERVICE_UUID = ble_ids.DIS_SERVICE_UUID
# 0x2A29 Manufacturer Name — a DIS characteristic, out of the UUID_TABLE scope.
DIS_MANUFACTURER_UUID = "00002a29-0000-1000-8000-00805f9b34fb"

COMMAND_LEN = 20


class Reporter:
    """Say everything twice: once for a human, once for a machine.

    A stage that reported only one of the two would be invisible in the other
    mode — silent on the terminal, or a blank in the bundle log that
    `arachnid gatt` reprints from. Both sinks are fed from one call site so
    they cannot drift apart.
    """

    def __init__(self, emitter=None):
        self.emitter = emitter

    def _emit(self, kind, **fields):
        if self.emitter is not None:
            self.emitter.emit(kind, **fields)

    def stage(self, stage, message, **fields):
        print(f"stage={stage}: PASS {message}")
        self._emit("stage", stage=stage, ok=True, message=message, **fields)

    def note(self, message, **fields):
        print(message)
        self._emit("note", message=message, **fields)

    def services(self, table):
        print("  -- discovered services --")
        for svc in table:
            print(f"    svc {svc['uuid']} handle={svc['handle']}")
            for ch in svc["characteristics"]:
                print(f"      ch {ch['uuid']} handle={ch['handle']} props={ch['properties']}")
        self._emit("services", services=table)

    def summary(self, message, **fields):
        print(message)
        self._emit("summary", message=message, **fields)

    def failure(self, message):
        print(f"BLE GATT test: FAIL: {message}", file=sys.stderr)
        self._emit("error", message=message)

    def no_att_response(self, elapsed_ms, timeout, message):
        """The labelled event for a bounded-discovery timeout (scout §5.1).

        Bleak's connect() has no timeout on its discovery half, so a stack
        that accepts the LL link but never drives ATT used to hang until the
        device's 20 s watchdog. The caller still raises afterwards so the
        failure path prints the message and emits the `error` event too.
        """
        self._emit(
            "no-ATT-response",
            elapsed_ms=round(elapsed_ms, 1),
            timeout=timeout,
            message=message,
        )


def service_table(client):
    """Every discovered service/characteristic — the evidence you want when a
    stage fails (wrong image flashed, UUID byte-order broken, ...)."""
    return [
        {
            "uuid": svc.uuid,
            "handle": svc.handle,
            "characteristics": [
                {"uuid": ch.uuid, "handle": ch.handle, "properties": list(ch.properties)}
                for ch in svc.characteristics
            ],
        }
        for svc in client.services
    ]


async def connect_bounded(client, timeout, report):
    """BleakClient.connect() with the tool's own deadline on the whole thing.

    Bleak 3.0.2 awaits the LL connect and then unconditionally runs the full
    GATT discovery with no timeout of its own (client.py:139-142,
    PeripheralDelegate.py:342-352 bare await) — the silent window of the P2
    wedge. Bounding connect() turns "stack accepted the LL link but never
    drove ATT" into a labelled no-ATT-response event after `timeout` seconds
    instead of a hang until the device's 20 s CONN_STALE watchdog tears the
    link down.
    """
    began = time.monotonic()
    try:
        async with asyncio.timeout(timeout):
            await client.connect()
    except TimeoutError:
        elapsed_ms = (time.monotonic() - began) * 1000.0
        message = (
            f"no-ATT-response: connect() (LL link + GATT discovery) did not "
            f"complete within {timeout:g}s (elapsed {elapsed_ms:.0f} ms); the "
            f"stack accepted the LL link but never drove ATT"
        )
        report.no_att_response(elapsed_ms, timeout, message)
        try:
            await client.disconnect()
        except Exception:
            pass
        raise RuntimeError(message) from None


async def exercise(
    name, scan_timeout, operation_timeout, dump=False, scan_only=False, pair=False, report=None
):
    report = report or Reporter()
    try:
        from bleak import BleakClient, BleakScanner
    except ImportError as error:
        raise RuntimeError("Bleak is missing; run make dev-tools") from error

    device = await BleakScanner.find_device_by_name(name, timeout=scan_timeout)
    if device is None:
        raise RuntimeError(
            f"stage=scan: did not discover {name!r} within {scan_timeout:g}s "
            "(device not advertising, or the flashed image advertises a "
            'different name — check the boot log for "BLE advertising started")'
        )
    report.stage("scan", f"found {device.address}", address=device.address)
    if scan_only:
        report.note("scan-only: device is on air")
        return

    notification = asyncio.Event()
    notification_value = None

    def on_notification(_characteristic, data):
        nonlocal notification_value
        notification_value = bytes(data)
        notification.set()

    client = BleakClient(device, pair=pair, timeout=operation_timeout)
    connected = False
    try:
        await connect_bounded(client, operation_timeout, report)
        connected = True
        if not client.is_connected:
            raise RuntimeError(
                "stage=connect: BLE client did not connect "
                "(controller never completed the link; the CM4 "
                "dispatcher shift can leave adv non-connectable)"
            )
        report.stage(
            "connect",
            f"mtu={getattr(client, 'mtu_size', '?')}",
            mtu=getattr(client, "mtu_size", None),
        )
        # Post-discovery liveness (scout §5.2/5.7) — informational only:
        # discovery has already completed inside connect(), so this documents
        # the negotiated link for the log and does NOT diagnose the
        # pre-discovery stall.
        mtu = getattr(client, "mtu_size", None)
        try:
            rssi = await asyncio.wait_for(client.get_rssi(), timeout=5.0)
            report.note(f"liveness: mtu={mtu} rssi={rssi} dBm", mtu=mtu, rssi=rssi)
        except Exception as error:
            report.note(f"liveness: mtu={mtu} rssi=unavailable ({error})", mtu=mtu, rssi=None)
        service = client.services.get_service(SERVICE_UUID)
        if service is None:
            if dump:
                report.services(service_table(client))
            raise RuntimeError(
                f"stage=discover: custom service {SERVICE_UUID} is missing "
                "(wrong image flashed, or the GATT table UUID byte order broke "
                "client-side matching; --dump shows what the device actually "
                "exposes)"
            )
        report.stage("discover", "custom service present")
        if dump:
            report.services(service_table(client))

        # KDP chunk …1003: subscribe and receive one notification (the device
        # streams KDP frames at 30 Hz, so a chunk arrives within a few frames).
        kdp_char = service.get_characteristic(KDP_UUID)
        if kdp_char is None:
            raise RuntimeError(f"stage=kdp: characteristic {KDP_UUID} is missing")
        await client.start_notify(KDP_UUID, on_notification)
        await asyncio.wait_for(notification.wait(), timeout=operation_timeout)
        await client.stop_notify(KDP_UUID)
        if notification_value is None or len(notification_value) == 0:
            raise RuntimeError(
                "stage=kdp: KDP notification was empty "
                "(notify framing or CCCD gate problem on the device)"
            )
        report.stage("kdp", f"notified {len(notification_value)}B", bytes=len(notification_value))

        # Device Information service (0x180A) is present and readable.
        dis_service = client.services.get_service(DIS_SERVICE_UUID)
        if dis_service is None:
            raise RuntimeError(
                f"stage=dis: Device Information service {DIS_SERVICE_UUID} is missing"
            )
        manufacturer = bytes(await client.read_gatt_char(DIS_MANUFACTURER_UUID))
        if len(manufacturer) == 0:
            raise RuntimeError("stage=dis: manufacturer name is empty")
        report.stage(
            "dis",
            f"manufacturer={manufacturer.decode('utf-8', 'replace')}",
            manufacturer=manufacturer.decode("utf-8", "replace"),
        )

        # Status …1001: read the 4-byte kin_input report.
        status = bytes(await client.read_gatt_char(STATUS_UUID))
        if len(status) != 4:
            raise RuntimeError(
                f"stage=status: Status …1001 read {len(status)} bytes, expected 4 "
                f"({status[:16].hex()}; a length mismatch usually means the client "
                "hit a different characteristic than the UUID implies — dump the "
                "table with --dump)"
            )
        report.stage("status", f"{len(status)}B", bytes=len(status))

        # Command …1002: write 20 bytes, then read back the echo. The write
        # triggers Just Works pairing + encryption; the readback must equal the
        # write (the echo contract) and proves encrypted access succeeds.
        command = bytes(range(COMMAND_LEN))
        await client.write_gatt_char(COMMAND_UUID, command, response=True)
        echo = bytes(await client.read_gatt_char(COMMAND_UUID))
        if len(echo) != len(command):
            raise RuntimeError(
                f"stage=command: readback {len(echo)} bytes expected {len(command)} "
                "(value truncated or wrong characteristic)"
            )
        if echo != command:
            raise RuntimeError("stage=command: readback did not equal the write (echo contract)")
        report.stage(
            "command",
            f"echo {len(echo)}B" + (" (paired+encrypted)" if pair else ""),
            bytes=len(echo),
            paired=bool(pair),
        )

        mtu = getattr(client, "mtu_size", None)
        report.summary(
            f"BLE GATT test: PASS device={name} mtu={mtu} "
            f"kdp={len(notification_value)}B status={len(status)}B "
            f"command={len(echo)}B manufacturer={manufacturer.decode('utf-8', 'replace')}",
            device=name,
            mtu=mtu,
            kdp_bytes=len(notification_value),
            status_bytes=len(status),
            command_bytes=len(echo),
            manufacturer=manufacturer.decode("utf-8", "replace"),
        )
    finally:
        if connected:
            try:
                await client.disconnect()
            except Exception:
                pass


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", default=DEVICE_NAME)
    parser.add_argument("--scan-timeout", type=float, default=20.0)
    parser.add_argument("--operation-timeout", type=float, default=15.0)
    parser.add_argument("--dump", action="store_true", help="print the discovered service table")
    parser.add_argument("--scan-only", action="store_true", help="scan; do not connect")
    parser.add_argument(
        "--pair", action="store_true", help="connect with pairing (macOS prompt may appear)"
    )
    parser.add_argument(
        "--jsonl",
        default=None,
        help="also write NDJSON events here (required when run inside the "
        "tools/ble_host.py bundle, which has no stdout)",
    )
    args = parser.parse_args(argv)

    emitter = None
    if args.jsonl:
        # sys.path[0] is this script's directory, so ble_host imports whether we
        # were started by the venv, by uv, or by LaunchServices.
        from ble_host import Emitter

        emitter = Emitter(args.jsonl)
    report = Reporter(emitter)

    code = 1
    try:
        asyncio.run(
            exercise(
                args.name,
                args.scan_timeout,
                args.operation_timeout,
                dump=args.dump,
                scan_only=args.scan_only,
                pair=args.pair,
                report=report,
            )
        )
        code = 0
    except (RuntimeError, TimeoutError, asyncio.TimeoutError) as error:
        report.failure(str(error))
    except Exception as error:  # a crash must still terminate the caller's tail
        report.failure(repr(error))
    finally:
        # Unconditional: run_via_bundle tails the log until a `done` arrives, so
        # skipping it on the failure path would turn every failure into a
        # timeout and lose the error we just wrote.
        if emitter is not None:
            emitter.emit("done", rc=code)
    return code


if __name__ == "__main__":
    sys.exit(main())
