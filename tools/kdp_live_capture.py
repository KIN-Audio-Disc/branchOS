#!/usr/bin/env python3
"""Live KDP panel capture from the branchOS device over BLE.

Subscribes to the device's KDP notify characteristic (…1003), feeds each
244-byte chunk through the *same* C decoder the desktop app uses
(desktop/kin_mirror.c via ctypes — byte-exact by construction), and saves the
presented 240x240 RGB565 canvas as integer-scaled PNG captures.

Usage:
    tools/kdp_live_capture.py                 # stream; Ctrl-C to stop
    tools/kdp_live_capture.py --snapshots 3   # save 3 frames then exit
    tools/kdp_live_capture.py --out /tmp/kdp  # write PNGs to a directory

The Mirror tab in KIN Sync.app is the interactive 240x240 (integer-scaled)
viewer; this tool is the headless capture that proves the device's live KDP
stream decodes correctly and lets you diff what the panel drew.
"""

import argparse
import asyncio
import ctypes
import pathlib
import shutil
import struct
import subprocess
import sys

import ble_ids  # noqa: E402  (tools/ dir is sys.path[0] when run as a script)

DEVICE_NAME = ble_ids.DEVICE_NAME
SERVICE_UUID = ble_ids.KDP_SERVICE_UUID
KDP_UUID = ble_ids.KDP_UUID

WIDTH = 240
HEIGHT = 240
PIXELS = WIDTH * HEIGHT
KDP_CHUNK_HEADER_SIZE = 4
# No FINAL flag exists: bit 0 of a chunk header's flags byte is the codec
# DIALECT (KDP_FLAG_EXTENSIONS), and completeness is chunk_index + 1 ==
# chunk_count. src/kdp_transport.c no longer stamps bit 0 on last chunks.

# kin_mirror_event_t (must match desktop/kin_mirror.h)
EV_FRAME_RENDERED = 1
EV_FRAME_INCOMPLETE = 2
EV_FRAME_DECODE_ERR = 3
EV_FRAME_TOO_COMPLEX = 4
EV_STALE_DROPPED = 5
EV_BAD_INPUT = 6


class MirrorStats(ctypes.Structure):
    """kin_mirror_stats_t from desktop/kin_mirror.h - keep in sync."""

    _fields_ = [
        ("chunks_received", ctypes.c_uint64),
        ("frames_presented", ctypes.c_uint64),
        ("frames_incomplete", ctypes.c_uint64),
        ("frames_decode_err", ctypes.c_uint64),
        ("frames_too_complex", ctypes.c_uint64),
        ("stale_dropped", ctypes.c_uint64),
        ("bad_inputs", ctypes.c_uint64),
        ("ops_decoded", ctypes.c_uint64),
        ("ops_skipped_extension", ctypes.c_uint64),
        ("text_runs", ctypes.c_uint64),
        ("blits_drawn", ctypes.c_uint64),
        ("blits_missed", ctypes.c_uint64),
        ("blits_undecoded", ctypes.c_uint64),
        ("resources_committed", ctypes.c_uint64),
        ("crc_mismatches", ctypes.c_uint64),
        ("font_faces", ctypes.c_uint64),
    ]


class MirrorShim:
    """The C mirror compiled to a shared object, driven via ctypes."""

    def __init__(self, so_path):
        self.lib = ctypes.CDLL(so_path)
        self.lib.kin_mirror_init.argtypes = [ctypes.c_void_p]
        self.lib.kin_mirror_feed_chunk.argtypes = [
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        self.lib.kin_mirror_feed_chunk.restype = ctypes.c_int
        self.lib.kin_mirror_canvas.argtypes = [ctypes.c_void_p]
        self.lib.kin_mirror_canvas.restype = ctypes.c_void_p
        self.lib.kin_mirror_stats.argtypes = [ctypes.c_void_p]
        self.lib.kin_mirror_stats.restype = ctypes.POINTER(MirrorStats)
        self.lib.kin_mirror_sizeof.restype = ctypes.c_size_t
        self._size = self.lib.kin_mirror_sizeof()
        self.mirror = ctypes.create_string_buffer(self._size)
        self.lib.kin_mirror_init(ctypes.byref(self.mirror))

    def feed_chunk(self, chunk: bytes) -> int:
        buf = ctypes.create_string_buffer(chunk, len(chunk))
        return self.lib.kin_mirror_feed_chunk(
            ctypes.byref(self.mirror), ctypes.byref(buf), len(chunk)
        )

    def stats(self) -> dict:
        ptr = self.lib.kin_mirror_stats(ctypes.byref(self.mirror))
        if not ptr:
            return {}
        return {name: getattr(ptr.contents, name) for name, _ in MirrorStats._fields_}

    def canvas_rgb(self) -> bytes:
        """The presented canvas as RGB888 bytes (row-major, 240x240)."""
        ptr = self.lib.kin_mirror_canvas(ctypes.byref(self.mirror))
        if not ptr:
            return b""
        raw = ctypes.string_at(ptr, PIXELS * 2)
        out = bytearray(PIXELS * 3)
        for i in range(PIXELS):
            p = raw[2 * i] | (raw[2 * i + 1] << 8)
            out[3 * i + 0] = ((p >> 11) & 0x1F) * 255 // 31
            out[3 * i + 1] = ((p >> 5) & 0x3F) * 255 // 63
            out[3 * i + 2] = (p & 0x1F) * 255 // 31
        return bytes(out)


def build_shim(repo_root: pathlib.Path, build_dir: pathlib.Path) -> pathlib.Path:
    """Compile desktop/kin_mirror.c (which includes the src/ wire sources)
    into a shared object, same as kdp_replay.py does."""
    cc = shutil.which("cc") or shutil.which("clang")
    if not cc:
        sys.exit("kdp_live_capture: no C compiler found; cannot build the decoder shim")
    build_dir.mkdir(parents=True, exist_ok=True)
    so_path = build_dir / ("kin_mirror.dylib" if sys.platform == "darwin" else "kin_mirror.so")
    if so_path.exists():
        return so_path
    src = repo_root / "desktop" / "kin_mirror.c"
    cmd = [
        cc,
        "-O2",
        "-std=c11",
        "-fPIC",
        "-shared",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
        "-Werror",
        "-I",
        str(repo_root / "src"),
        "-I",
        str(repo_root / "third_party" / "dr_libs"),
        str(src),
        "-o",
        str(so_path),
    ]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f"kdp_live_capture: shim build failed:\n{result.stderr}")
    return so_path


def write_png(path: pathlib.Path, rgb: bytes, scale: int) -> None:
    """Minimal PNG writer (no zlib dependency beyond the stdlib)."""
    import zlib

    def chunk(tag: bytes, data: bytes) -> bytes:
        payload = tag + data
        return (
            struct.pack(">I", len(data))
            + payload
            + struct.pack(">I", zlib.crc32(payload) & 0xFFFFFFFF)
        )

    sw, sh = WIDTH * scale, HEIGHT * scale
    raw = bytearray()
    for y in range(sh):
        raw.append(0)  # filter: None
        for x in range(sw):
            src = (y // scale) * WIDTH + (x // scale)
            raw.extend(rgb[src * 3 : src * 3 + 3])
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", sw, sh, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )
    path.write_bytes(png)


async def run(args: argparse.Namespace) -> None:
    from bleak import BleakClient, BleakScanner

    repo_root = pathlib.Path(__file__).resolve().parent.parent
    shim = MirrorShim(build_shim(repo_root, repo_root / "build" / "kdp-live"))
    out_dir = pathlib.Path(args.out)
    if args.snapshots:
        out_dir.mkdir(parents=True, exist_ok=True)

    # Match by name OR by the custom service UUID: on macOS CoreBluetooth the
    # device's name is in the scan-response and sometimes arrives late, but the
    # service UUID is in the ADV packet itself.
    def _matches(device, adv) -> bool:
        name = getattr(device, "name", None) or ""
        if DEVICE_NAME.lower() in name.lower():
            return True
        svcs = [s.lower() for s in (getattr(adv, "service_uuids", None) or [])]
        return SERVICE_UUID.lower() in svcs

    print(f"scanning for {DEVICE_NAME} (or service {SERVICE_UUID})…")
    device = None
    scanned = await BleakScanner.discover(timeout=args.scan_timeout, return_adv=True)
    for _addr, (dev, adv) in scanned.items():
        if _matches(dev, adv):
            device = dev
            break
    if device is None:
        sys.exit(f"kdp_live_capture: did not discover {DEVICE_NAME!r}")

    frames_captured = 0

    def on_notification(_characteristic, data):
        nonlocal frames_captured
        if len(data) < KDP_CHUNK_HEADER_SIZE:
            return
        event = shim.feed_chunk(bytes(data))
        if event == EV_FRAME_RENDERED:
            frames_captured += 1
            if args.verbose or args.snapshots:
                frame_index = shim.stats().get("frames_presented", 0)
                print(f"frame {frame_index} rendered")
            if args.snapshots and frames_captured <= args.snapshots:
                path = out_dir / f"kdp_live_{frames_captured:04d}.png"
                write_png(path, shim.canvas_rgb(), args.scale)
                print(f"saved {path}")

    async with BleakClient(device, timeout=args.operation_timeout) as client:
        if not client.is_connected:
            sys.exit("kdp_live_capture: BLE client did not connect")
        service = client.services.get_service(SERVICE_UUID)
        if service is None:
            sys.exit(f"kdp_live_capture: custom service {SERVICE_UUID} is missing")
        characteristic = service.get_characteristic(KDP_UUID)
        if characteristic is None:
            sys.exit(f"kdp_live_capture: KDP characteristic {KDP_UUID} is missing")

        await client.start_notify(KDP_UUID, on_notification)
        print(f"capturing KDP from {DEVICE_NAME} (…1003 notify)… Ctrl-C to stop")
        try:
            while frames_captured < (args.snapshots or 10**9):
                await asyncio.sleep(0.2)
        except asyncio.CancelledError:
            pass
        await client.stop_notify(KDP_UUID)

    stats = shim.stats()
    print(
        f"chunks={stats['chunks_received']} frames={stats['frames_presented']} "
        f"incomplete={stats['frames_incomplete']} decode_err={stats['frames_decode_err']} "
        f"too_complex={stats['frames_too_complex']} stale={stats['stale_dropped']} "
        f"ops={stats['ops_decoded']} blits={stats['blits_drawn']}"
    )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scan-timeout", type=float, default=10.0)
    parser.add_argument("--operation-timeout", type=float, default=15.0)
    parser.add_argument(
        "--snapshots",
        type=int,
        default=0,
        help="capture N frames to PNG then exit (0 = stream forever)",
    )
    parser.add_argument("--out", default="/tmp/kdp_live", help="PNG output directory")
    parser.add_argument(
        "--scale", type=int, default=4, help="integer upscale for saved PNGs (default 4x = 960x960)"
    )
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
