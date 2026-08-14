#!/usr/bin/env python3
"""Exercise the miniBLE GATT peripheral from a host BLE adapter.

P2 parity (docs/BLE_MIGRATION.md §3 P2): the miniBLE image exposes the KDP
chunk characteristic (notify), a Device Information service, the Status
(…1001) characteristic (read, 4-byte report), and the encrypted Command
(…1002) characteristic (read/write, 20 B fixed). Accessing the Command
characteristic triggers Just Works pairing + link encryption on macOS (accept
the system pairing prompt if one appears); the write is echoed back on read.
"""

import argparse
import asyncio
import sys

DEVICE_NAME = "KIN Media"
SERVICE_UUID = "19b10000-0000-537e-4f6c-d104768a1214"
STATUS_UUID = "19b10000-1001-537e-4f6c-d104768a1214"
COMMAND_UUID = "19b10000-1002-537e-4f6c-d104768a1214"
KDP_UUID = "19b10000-1003-537e-4f6c-d104768a1214"
DIS_SERVICE_UUID = "0000180a-0000-1000-8000-00805f9b34fb"
DIS_MANUFACTURER_UUID = "00002a29-0000-1000-8000-00805f9b34fb"

COMMAND_LEN = 20


async def exercise(name, scan_timeout, operation_timeout):
    try:
        from bleak import BleakClient, BleakScanner
    except ImportError as error:
        raise RuntimeError("Bleak is missing; run make dev-tools") from error

    device = await BleakScanner.find_device_by_name(name, timeout=scan_timeout)
    if device is None:
        raise RuntimeError(f"did not discover {name!r} within {scan_timeout:g} seconds")

    notification = asyncio.Event()
    notification_value = None

    def on_notification(_characteristic, data):
        nonlocal notification_value
        notification_value = bytes(data)
        notification.set()

    async with BleakClient(device, pair=False, timeout=operation_timeout) as client:
        if not client.is_connected:
            raise RuntimeError("BLE client did not connect")
        service = client.services.get_service(SERVICE_UUID)
        if service is None:
            raise RuntimeError(f"custom service {SERVICE_UUID} is missing")

        # KDP chunk …1003: subscribe and receive one notification (the device
        # streams KDP frames at 30 Hz, so a chunk arrives within a few frames).
        kdp_char = service.get_characteristic(KDP_UUID)
        if kdp_char is None:
            raise RuntimeError(f"KDP chunk characteristic {KDP_UUID} is missing")
        await client.start_notify(KDP_UUID, on_notification)
        await asyncio.wait_for(notification.wait(), timeout=operation_timeout)
        await client.stop_notify(KDP_UUID)
        if notification_value is None or len(notification_value) == 0:
            raise RuntimeError("KDP notification was empty")

        # Device Information service (0x180A) is present and readable.
        dis_service = client.services.get_service(DIS_SERVICE_UUID)
        if dis_service is None:
            raise RuntimeError(f"Device Information service {DIS_SERVICE_UUID} is missing")
        manufacturer = bytes(await client.read_gatt_char(DIS_MANUFACTURER_UUID))
        if len(manufacturer) == 0:
            raise RuntimeError("manufacturer name is empty")

        # Status …1001: read the 4-byte kin_input report.
        status = bytes(await client.read_gatt_char(STATUS_UUID))
        if len(status) != 4:
            raise RuntimeError(f"Status …1001 read {len(status)} bytes, expected 4")

        # Command …1002: write 20 bytes, then read back the echo. The write
        # triggers Just Works pairing + encryption; the readback must equal the
        # write (the echo contract) and proves encrypted access succeeds.
        command = bytes(range(COMMAND_LEN))
        await client.write_gatt_char(COMMAND_UUID, command, response=True)
        echo = bytes(await client.read_gatt_char(COMMAND_UUID))
        if echo != command:
            raise RuntimeError("Command …1002 readback did not equal the write (echo contract)")

        mtu = getattr(client, "mtu_size", None)
        print(
            f"BLE GATT test: PASS device={name} mtu={mtu} "
            f"kdp={len(notification_value)}B status={len(status)}B "
            f"command={len(echo)}B manufacturer={manufacturer.decode('utf-8', 'replace')}"
        )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--name", default=DEVICE_NAME)
    parser.add_argument("--scan-timeout", type=float, default=20.0)
    parser.add_argument("--operation-timeout", type=float, default=15.0)
    args = parser.parse_args()
    asyncio.run(exercise(args.name, args.scan_timeout, args.operation_timeout))


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, TimeoutError, asyncio.TimeoutError) as error:
        print(f"BLE GATT test: FAIL: {error}", file=sys.stderr)
        raise SystemExit(1) from error
