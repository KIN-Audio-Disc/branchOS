#!/usr/bin/env python3
"""KDP BLE bridge for the KIN Sync desktop Mirror tab.

Owns the BLE connection to the device (CoreBluetooth via bleak), subscribes
to the KDP notify characteristic (…1003), and forwards every chunk plus a
diagnostics line over a local Unix socket that the raylib app reads. This is
the seam between the C11 desktop app and macOS's BLE stack: the app never
touches CoreBluetooth, the bridge never touches the renderer.

KDP v2 wire contract (docs/KDP_V2.md):

Downlink (device -> app), one message per BLE notification:
  byte 0 = 0x4B ('K')  -> KDP v2 transport chunk: u16 LE length, then that
         many bytes of the raw chunk exactly as shipped over BLE (6-byte v2
         header + payload). The chunk bytes are forwarded unchanged; the
         length prefix lets the C reader frame variable-length chunks on a
         byte stream (the v2 header does not carry the payload length).
  byte 0 = 0x44 ('D')  -> diagnostics UTF-8 line: bytes [1..] are UTF-8
         text, newline-terminated, e.g. "STATE connected rssi=-61 mtu=247".

Uplink (app -> device), one message per write:
  byte 0 = 0x55 ('U')  -> uplink packet: u8 length, then that many bytes of
         [opcode + payload] exactly as the desktop client encoded them
         (kdp_v2_client_encode_enc_state / encode_btn_event /
         encode_resync_request). Opcodes are pinned by src/kdp_uplink.h and
         desktop/kdp_v2_decoder.h:
           0x00 RESYNC_REQUEST  (1 byte)       write-without-response
           0x01 ENC_STATE       (4 bytes)      write-without-response
           0x02 BTN_EVENT       (4 bytes)      write-with-response
         The bridge parses the opcode and writes the packet to the uplink
         write characteristic (…1004) with the matching BLE write mode
         (docs/KDP_V2.md §3.4): state/control is lossy-ok, buttons are a
         reliable, ATT-level-ACKed event stream.

When no device is found, or the …1004 characteristic is absent or not
writable, the bridge logs it (STATE diagnostics) and keeps the mirror
running downlink-only — uplink packets from the app are dropped.

Architecture: all BLE work (discovery, connect, notify, RSSI, uplink writes)
lives in ONE asyncio event loop; the Unix socket server runs in a background
thread and hands accepted connections + incoming client messages into the
loop via call_soon_threadsafe. This avoids macOS CoreBluetooth's event-loop
coupling issues (a socket-accept in the BLE loop deadlocks discovery).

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
UPLINK_UUID = "19b10000-1004-537e-4f6c-d104768a1214"
DEVICE_NAMES = ("KIN Media", "AP510DL-BLE")

MSG_KDP = 0x4B  # 'K'
MSG_DIAG = 0x44  # 'D'
MSG_UPLINK = 0x55  # 'U'

# Uplink opcodes (src/kdp_uplink.h, mirrored by desktop/kdp_v2_decoder.h).
UPLINK_RESYNC = 0x00
UPLINK_ENC_STATE = 0x01
UPLINK_BTN_EVENT = 0x02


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
        self.client = None        # BleakClient while connected
        self.uplink_char = None   # …1004 characteristic, or None (downlink-only)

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
        reader = threading.Thread(
            target=self._client_reader_main, args=(conn,), daemon=True
        )
        reader.start()

    def _client_reader_main(self, conn):
        """Read uplink packets from the app and hand them to the event loop.

        Uplink message: [type 'U'][u8 length][payload]. Length-prefixed so
        the stream framing stays exact even for future opcodes. Exits on
        EOF / protocol violation; the app's reader then sees the socket
        close and the Mirror tab shows the state change."""
        try:
            while True:
                t = conn.recv(1)
                if not t:
                    break
                if t[0] != MSG_UPLINK:
                    print(
                        f"kdp_ble_bridge: unknown client message type 0x{t[0]:02x}; "
                        "closing"
                    )
                    break
                ln = conn.recv(1)
                if not ln:
                    break
                n = ln[0]
                payload = b""
                while len(payload) < n:
                    part = conn.recv(n - len(payload))
                    if not part:
                        break
                    payload += part
                if len(payload) != n:
                    break
                self.loop.call_soon_threadsafe(self._on_uplink, payload)
        except (OSError, ConnectionResetError):
            pass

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

    def send_chunk(self, chunk):
        """Send one KDP v2 transport chunk: [type 'K'][u16 LE length][chunk].

        The chunk bytes (6-byte v2 header + payload) are forwarded unchanged
        from the notification; the u16 length is envelope framing so the C
        reader can find the next message on the byte stream."""
        conn = self.conn
        if conn is None:
            return
        msg = bytes([MSG_KDP]) + len(chunk).to_bytes(2, "little") + chunk
        try:
            conn.sendall(msg)
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass

    def send_diag(self, line):
        self.send_msg(MSG_DIAG, line.encode() + b"\n")

    # ── uplink (app -> device) ───────────────────────────────────────────

    def _on_uplink(self, payload):
        if not payload:
            return
        self.loop.create_task(self._write_uplink(payload))

    async def _write_uplink(self, payload):
        if self.client is None or self.uplink_char is None:
            return  # downlink-only: no device / no uplink char
        op = payload[0]
        if op == UPLINK_BTN_EVENT:
            # Reliable: write request, ATT-level ACK (docs/KDP_V2.md §3.4).
            response = True
        elif op in (UPLINK_ENC_STATE, UPLINK_RESYNC):
            # State-sync / control: write without response, lossy-ok.
            response = False
        else:
            print(f"kdp_ble_bridge: unknown uplink opcode 0x{op:02x}; dropping")
            return
        try:
            await self.client.write_gatt_char(self.uplink_char, payload, response=response)
        except Exception as error:
            print(f"kdp_ble_bridge: uplink write failed: {error}")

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
                self.client = client

                service = client.services.get_service(SERVICE_UUID)
                if service is None or service.get_characteristic(KDP_UUID) is None:
                    self.send_diag("STATE no-kdp-char")
                    return

                # Uplink write characteristic (…1004): optional. When absent
                # or not writable, the mirror keeps working downlink-only and
                # uplink packets from the app are dropped.
                self.uplink_char = None
                if service is not None:
                    uplink = service.get_characteristic(UPLINK_UUID)
                    props = [str(p) for p in (getattr(uplink, "properties", None) or [])]
                    if uplink is not None and ("write" in props or "write_no_response" in props):
                        self.uplink_char = uplink
                    else:
                        self.send_diag("STATE no-uplink-char (downlink-only)")
                else:
                    self.send_diag("STATE no-uplink-char (downlink-only)")

                mtu = getattr(client, "mtu_size", None) or 23
                if self.uplink_char is not None:
                    self.send_diag(f"STATE connected mtu={mtu} uplink=yes")
                else:
                    self.send_diag(f"STATE connected mtu={mtu} uplink=no")

                def on_notification(_characteristic, data):
                    self.send_chunk(bytes(data))

                await client.start_notify(KDP_UUID, on_notification)

                while True:
                    if not client.is_connected:
                        # The link is really gone (macOS dropped it, radio
                        # wedge, battery). Close the socket so the desktop
                        # app sees socket-closed and auto-reconnects
                        # (kin_mirror.c). Staying alive with a stale link is
                        # the "connected but dead" failure the user
                        # power-cycles for.
                        self.send_diag("STATE error link-lost")
                        break
                    try:
                        rssi = await client.get_rssi()
                        self.send_diag("STATE " + json.dumps({"rssi": rssi, "mtu": mtu}))
                    except Exception:
                        # macOS readRSSI is flaky even on a healthy link — a
                        # poll failure is NOT link loss. The is_connected
                        # check above is the authority; keep the mirror up.
                        pass
                    await asyncio.sleep(self.args.diag_interval)
        except asyncio.CancelledError:
            pass
        except Exception as error:
            self.send_diag(f"STATE error {error}")
            print(f"kdp_ble_bridge: connection error: {error}")
        finally:
            self.client = None
            self.uplink_char = None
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
