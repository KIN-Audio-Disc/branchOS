#!/usr/bin/env python3
"""Exercise the AP510DL example GATT peripheral from a host BLE adapter."""

import argparse
import asyncio
import sys

DEVICE_NAME = "KIN Media"
SERVICE_UUID = "19b10000-0000-537e-4f6c-d104768a1214"
STATUS_UUID = "19b10000-1001-537e-4f6c-d104768a1214"
COMMAND_UUID = "19b10000-1002-537e-4f6c-d104768a1214"
COMMAND_LENGTH = 20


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

    async with BleakClient(device, pair=True, timeout=operation_timeout) as client:
        if not client.is_connected:
            raise RuntimeError("BLE client did not connect")
        service = client.services.get_service(SERVICE_UUID)
        if service is None:
            raise RuntimeError(f"custom service {SERVICE_UUID} is missing")
        for uuid in (STATUS_UUID, COMMAND_UUID):
            if service.get_characteristic(uuid) is None:
                raise RuntimeError(f"characteristic {uuid} is missing")

        initial_status = bytes(await client.read_gatt_char(STATUS_UUID))
        # KDP v2 input report (docs/KDP_V2.md §3.5 / src/kin_input.h):
        # last_seq(1) + encoder_position(4) + selection(2) + pressed(1) = 8 bytes.
        if len(initial_status) != 8:
            raise RuntimeError(f"status length is {len(initial_status)}, expected 8")

        await client.start_notify(STATUS_UUID, on_notification)
        await asyncio.wait_for(notification.wait(), timeout=operation_timeout)
        await client.stop_notify(STATUS_UUID)
        if notification_value is None or len(notification_value) != 8:
            raise RuntimeError("status notification did not contain eight bytes")

        command = bytes(range(COMMAND_LENGTH))
        await client.write_gatt_char(COMMAND_UUID, command, response=True)
        echoed = bytes(await client.read_gatt_char(COMMAND_UUID))
        if echoed != command:
            raise RuntimeError(f"encrypted command readback mismatch: {echoed.hex()}")

        mtu = getattr(client, "mtu_size", None)
        print(
            f"BLE GATT test: PASS device={name} mtu={mtu} "
            f"status={notification_value.hex()} command={echoed.hex()}"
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
