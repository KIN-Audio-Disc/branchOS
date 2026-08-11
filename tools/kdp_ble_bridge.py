#!/usr/bin/env python3
"""KDP BLE bridge for the KIN Sync desktop Mirror tab.

Owns the BLE connection to the device (CoreBluetooth via bleak), subscribes
to the KDP notify characteristic (…1003), and forwards every chunk plus a
diagnostics line over a local Unix socket that the raylib app reads. This is
the seam between the C11 desktop app and macOS's BLE stack: the app never
touches CoreBluetooth, the bridge never touches the renderer.

Architecture: all BLE work (discovery, connect, notify, RSSI) lives in ONE
asyncio event loop; the Unix socket server runs in a background thread and
hands accepted connections + incoming client messages into the loop via
call_soon_threadsafe. This avoids macOS CoreBluetooth's event-loop coupling
issues (a socket-accept in the BLE loop deadlocks discovery).

Wire protocol (one message per send()):
  byte 0 = 0x4B ('K')  -> KDP chunk: bytes [1..] are a transport chunk
                         ([seq][idx][count][flags] + payload) to feed
                         kin_mirror_feed_chunk() verbatim.
  byte 0 = 0x44 ('D')  -> diagnostics line: bytes [1..] are UTF-8 text,
                         e.g. "STATE connected rssi=-61 mtu=247".

Usage:
    tools/kdp_ble_bridge.py [--socket /tmp/kin-kdp.sock] [--scan-timeout 15]

The socket path is advertised via stdout: the first line printed is
"SOCKET <path>".
"""

import argparse
import asyncio
import json
import pathlib
import socket
import sys
import threading

SERVICE_UUID = "19b10000-0000-537e-4f6c-d104768a1214"
KDP_UUID = "19b10000-1003-537e-4f6c-d104768a1214"
DEVICE_NAMES = ("KIN Media", "AP510DL-BLE")

MSG_KDP = 0x4B  # 'K'
MSG_DIAG = 0x44  # 'D'


def encode_msg(msg_type, payload):
    """Encode one bridge wire message (pure, testable)."""
    return bytes([msg_type]) + payload


def decode_msg(buf):
    """Decode one bridge message from a buffer. Returns (msg_type, payload,
    consumed) or (None, None, 0) if incomplete (pure, testable).

    Messages are type byte + payload; KDP chunks are one send, diagnostics
    lines are newline-terminated but the consumer can treat payload as the
    rest of the message. This decoder only needs the type byte and expects
    the caller to have read a whole message (the C reader reads exact
    lengths; this helper is for tests/validation)."""
    if not buf:
        return None, None, 0
    return buf[0], buf[1:], len(buf)


class Bridge:
    def __init__(self, args):
        self.args = args
        self.conn = None
        self.loop = None
        self.server_thread = None

    # ── socket server (background thread) ────────────────────────────────

    def _server_main(self):
        """Accept one Unix socket client; the loop picks it up."""
        server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            server.bind(self.args.socket)
        except OSError as error:
            print(f"kdp_ble_bridge: cannot bind {self.args.socket}: {error}")
            return
        server.listen(1)
        server.settimeout(self.args.accept_timeout)
        try:
            conn, _ = server.accept()
        except TimeoutError:
            print("kdp_ble_bridge: no client connected before accept timeout")
            return
        server.close()
        # Hand the accepted socket to the event loop.
        self.loop.call_soon_threadsafe(self._on_client, conn)

    def _on_client(self, conn):
        self.conn = conn
        self.send_diag("STATE bridge-connected")
        print("kdp_ble_bridge: client connected")

    def start_server(self):
        self.server_thread = threading.Thread(target=self._server_main, daemon=True)
        self.server_thread.start()

    # ── outbound ─────────────────────────────────────────────────────────

    def send_msg(self, msg_type, payload):
        conn = self.conn
        if conn is None:
            return
        try:
            conn.sendall(encode_msg(msg_type, payload))
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass

    def send_diag(self, line):
        self.send_msg(MSG_DIAG, line.encode())

    # ── BLE (event loop) ─────────────────────────────────────────────────

    async def find_device(self):
        from bleak import BleakScanner

        for attempt in range(self.args.scan_retries):
            scanned = await BleakScanner.discover(timeout=self.args.scan_timeout, return_adv=True)
            for _addr, (dev, adv) in scanned.items():
                name = getattr(dev, "name", None) or ""
                svcs = [s.lower() for s in (getattr(adv, "service_uuids", None) or [])]
                if name in DEVICE_NAMES or SERVICE_UUID.lower() in svcs:
                    return dev
            print(f"kdp_ble_bridge: scan attempt {attempt + 1} found nothing; retrying…")
        return None

    async def run(self):
        from bleak import BleakClient

        self.loop = asyncio.get_running_loop()
        self.start_server()

        device = await self.find_device()
        if device is None:
            self.send_diag("STATE discovery-failed")
            print("kdp_ble_bridge: did not discover the device")
            return

        self.send_diag(f"STATE connecting addr={device.address}")
        try:
            async with BleakClient(device, timeout=self.args.operation_timeout) as client:
                if not client.is_connected:
                    self.send_diag("STATE connect-failed")
                    return

                service = client.services.get_service(SERVICE_UUID)
                if service is None or service.get_characteristic(KDP_UUID) is None:
                    self.send_diag("STATE no-kdp-char")
                    return

                mtu = getattr(client, "mtu_size", None) or 23
                self.send_diag(f"STATE connected mtu={mtu}")

                def on_notification(_characteristic, data):
                    self.send_msg(MSG_KDP, bytes(data))

                await client.start_notify(KDP_UUID, on_notification)

                while True:
                    try:
                        rssi = await client.get_rssi()
                        self.send_diag("STATE " + json.dumps({"rssi": rssi, "mtu": mtu}))
                    except Exception:
                        pass
                    await asyncio.sleep(self.args.diag_interval)
        except asyncio.CancelledError:
            pass
        except Exception as error:
            self.send_diag(f"STATE error {error}")
            print(f"kdp_ble_bridge: connection error: {error}")
        finally:
            if self.conn is not None:
                try:
                    self.conn.close()
                except OSError:
                    pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--socket", default="/tmp/kin-kdp.sock", help="Unix socket path the desktop app connects to"
    )
    parser.add_argument("--scan-timeout", type=float, default=10.0)
    parser.add_argument("--scan-retries", type=int, default=3)
    parser.add_argument("--operation-timeout", type=float, default=20.0)
    parser.add_argument("--accept-timeout", type=float, default=60.0)
    parser.add_argument("--diag-interval", type=float, default=2.0)
    args = parser.parse_args()

    socket_path = pathlib.Path(args.socket)
    if socket_path.exists():
        try:
            socket_path.unlink()
        except OSError:
            pass

    print(f"SOCKET {args.socket}")
    sys.stdout.flush()

    try:
        asyncio.run(Bridge(args).run())
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
