#!/usr/bin/env python3
"""
KIN Media Sync — "like iPod + iTunes" for AP510DL over USB.

Usage:
  python tools/kin_sync.py <volume_path> [--serial /dev/tty.usbmodem*]
  python tools/kin_sync.py /Volumes/KIN  --serial /dev/cu.usbmodem101

What it does:
  1. Scans <volume_path>/MUSIC/ for MP3 files.
  2. Reads ID3v2 tags (title, artist, album, year, track, duration).
  3. Opens the CDC serial port and syncs the catalog.
  4. Reports what was added, removed, or changed.

Requires: pip install mutagen pyserial (or use --dry-run to inspect only).
"""

import argparse
import os
import struct
import sys
import time

# CDC line protocol constants + PUT field grammar. Single source of truth in
# tools/cdc_protocol.py (docs/AUDIT_ARCH_DRAFT.md finding F-08), shared with
# src/cdc_protocol_ids.h and the desktop app. The INFO reply version must be
# asserted against this module, and PUT lines must be built with
# build_put_command so the client can never emit a line the firmware's
# handle_put grammar rejects.
import cdc_protocol
from catalog_format import (
    HDR_RECORD_BYTES_OFFSET,
    HDR_RECORD_COUNT_OFFSET,
    HDR_VERSION_OFFSET,
    MAGIC_BYTES,
    REC_ALBUM_OFFSET,
    REC_ARTIST_OFFSET,
    REC_DURATION_MS_OFFSET,
    REC_ID_OFFSET,
    REC_PATH_OFFSET,
    REC_TITLE_OFFSET,
    REC_TRACK_NUMBER_OFFSET,
    REC_YEAR_OFFSET,
)

# Catalog on-disk layout: single source of truth in tools/catalog_format.py,
# shared with src/kin_catalog_format.h/.c and the desktop tooling. The magic,
# header/record sizes and field offsets must not be re-hardcoded here.
from catalog_format import (
    HEADER_BYTES as CATALOG_HEADER_BYTES,
)
from catalog_format import (
    MAGIC as CATALOG_MAGIC,
)
from catalog_format import (
    PATH_BYTES as CATALOG_PATH_BYTES,
)
from catalog_format import (
    RECORD_BYTES as CATALOG_RECORD_BYTES,
)
from catalog_format import (
    TEXT_BYTES as CATALOG_TEXT_BYTES,
)
from catalog_format import (
    VERSION as CATALOG_VERSION,
)
from cdc_protocol import (
    CMD_COUNT,
    CMD_DEL,
    CMD_INFO,
    CMD_PING,
    build_put_command,
    parse_info_reply,
)

KIN_VID = 0xCAFE
KIN_PID = 0x4002

try:
    import mutagen
    import mutagen.mp3

    HAVE_MUTAGEN = True
except ImportError:
    HAVE_MUTAGEN = False

try:
    import serial

    HAVE_SERIAL = True
except ImportError:
    HAVE_SERIAL = False


MUSIC_DIR = "MUSIC"
CATALOG_PATH = ".kin/catalog.bin"


def read_u32(buf, off):
    return struct.unpack_from("<I", buf, off)[0]


def read_u16(buf, off):
    return struct.unpack_from("<H", buf, off)[0]


def get_text(buf, off, size):
    end = buf.find(b"\0", off, off + size)
    return buf[off:end].decode("utf-8", errors="replace") if end > off else ""


def scan_mp3_files(volume_root):
    music_dir = os.path.join(volume_root, MUSIC_DIR)
    if not os.path.isdir(music_dir):
        print(f"[KIN] no {MUSIC_DIR}/ directory found at {volume_root}")
        return []

    mp3s = []
    for root, _dirs, files in os.walk(music_dir):
        for f in sorted(files):
            if f.lower().endswith(".mp3"):
                full = os.path.join(root, f)
                rel = "/" + os.path.relpath(full, volume_root).replace("\\", "/")
                mp3s.append((rel, full))
    return mp3s


def read_id3_metadata(filepath):
    """Extract ID3 tags using mutagen."""
    if not HAVE_MUTAGEN:
        return None
    try:
        mp3 = mutagen.mp3.MP3(filepath)
        tags = mp3.tags
        title = str(tags.get("TIT2", "")) if tags else ""
        artist = str(tags.get("TPE1", "")) if tags else ""
        album = str(tags.get("TALB", "")) if tags else ""
        year = 0
        try:
            yr = str(tags.get("TDRC", tags.get("TYER", "0"))) if tags else "0"
            year = int(yr[:4])
        except (ValueError, IndexError):
            pass
        track = 0
        try:
            trk = str(tags.get("TRCK", "0")) if tags else "0"
            track = int(trk.split("/")[0])
        except (ValueError, IndexError):
            pass
        duration_ms = int(mp3.info.length * 1000) if mp3.info else 0
        return {
            "title": title,
            "artist": artist,
            "album": album,
            "year": year,
            "track_number": track,
            "duration_ms": duration_ms,
        }
    except Exception as e:
        print(f"[KIN]   warning: mutagen error for {filepath}: {e}")
        return None


def fnv1a(path):
    """FNV-1a hash matching kin_catalog_format.c."""
    h = 2166136261
    for b in path.encode("utf-8"):
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return h if h != 0 else 1


def read_catalog(volume_root):
    """Read the binary catalog from the volume. Returns dict {id: record}."""
    catalog_path = os.path.join(volume_root, CATALOG_PATH)
    if not os.path.isfile(catalog_path):
        return {}

    with open(catalog_path, "rb") as f:
        data = f.read()

    if len(data) < CATALOG_HEADER_BYTES:
        return {}
    if data[:MAGIC_BYTES] != CATALOG_MAGIC:
        return {}

    version = read_u16(data, HDR_VERSION_OFFSET)
    rec_bytes = read_u16(data, HDR_RECORD_BYTES_OFFSET)
    rec_count = read_u32(data, HDR_RECORD_COUNT_OFFSET)
    if version != CATALOG_VERSION or rec_bytes != CATALOG_RECORD_BYTES:
        return {}

    records = {}
    off = CATALOG_HEADER_BYTES
    for _ in range(rec_count):
        if off + CATALOG_RECORD_BYTES > len(data):
            break
        rec = data[off : off + CATALOG_RECORD_BYTES]
        id_ = read_u32(rec, REC_ID_OFFSET)
        path = get_text(rec, REC_PATH_OFFSET, CATALOG_PATH_BYTES)
        if not path:
            off += CATALOG_RECORD_BYTES
            continue
        records[id_] = {
            "id": id_,
            "path": path,
            "title": get_text(rec, REC_TITLE_OFFSET, CATALOG_TEXT_BYTES),
            "artist": get_text(rec, REC_ARTIST_OFFSET, CATALOG_TEXT_BYTES),
            "album": get_text(rec, REC_ALBUM_OFFSET, CATALOG_TEXT_BYTES),
            "duration_ms": read_u32(rec, REC_DURATION_MS_OFFSET),
            "year": read_u16(rec, REC_YEAR_OFFSET),
            "track_number": read_u16(rec, REC_TRACK_NUMBER_OFFSET),
        }
        off += CATALOG_RECORD_BYTES
    return records


def find_kin_device():
    """Auto-discover the KIN device's CDC serial port by VID/PID."""
    if not HAVE_SERIAL:
        return None
    import serial.tools.list_ports

    for port in serial.tools.list_ports.comports():
        if port.vid == KIN_VID and port.pid == KIN_PID:
            return port.device
    return None


def sync_via_cdc(volume_root, serial_port, records_to_sync, force=False):
    """Open CDC serial port and sync the catalog."""
    if not HAVE_SERIAL:
        print("[KIN] skipping CDC sync: install pyserial (`pip install pyserial`)")
        return

    try:
        ser = serial.Serial(serial_port, 115200, timeout=2)
    except serial.SerialException as e:
        print(f"[KIN] cannot open {serial_port}: {e}")
        return

    time.sleep(0.5)  # let the device finish enumerating

    def cmd(c):
        ser.write(c.encode() + b"\n")
        resp = ser.readline().strip()
        if not resp:
            print(f"[KIN]   WARNING: empty response (timeout) for: {c}")
        return resp

    # Check device is alive
    ping = cmd(CMD_PING)
    if ping != b"OK":
        print(f"[KIN] device not responding on {serial_port}: got {ping!r}")
        ser.close()
        return

    # Assert the CDC protocol version from the INFO reply against the
    # single-sourced constant (tools/cdc_protocol.py -> src/cdc_protocol_ids.h).
    # A firmware/tool protocol split must fail loudly, not be guessed past.
    info = cmd(CMD_INFO)
    version = parse_info_reply(info)
    print(f"[KIN] device: {info.decode(errors='replace')} (CDC protocol v{version})")

    # Read existing catalog from device
    print("[KIN] reading existing device catalog...")
    existing = {}
    resp = cmd(CMD_COUNT)
    if resp and resp != b"OK" and resp != b"ERR unknown command":
        try:
            count = int(resp)
        except ValueError:
            count = 0
        for _ in range(count):
            resp = ser.readline().strip()
            if resp:
                try:
                    existing[int(resp)] = True
                except ValueError:
                    pass

    new_ids = set(records_to_sync.keys())
    existing_ids = set(existing.keys())

    if force:
        to_add = new_ids
        to_remove = existing_ids
        to_update = set()
    else:
        to_add = new_ids - existing_ids
        to_remove = existing_ids - new_ids
        to_update = {
            i
            for i in new_ids & existing_ids
            if records_to_sync[i] != read_catalog(volume_root).get(i)
        }

    print(f"[KIN] +{len(to_add)} add  -{len(to_remove)} remove  ~{len(to_update)} update")

    for rid in sorted(to_remove):
        resp = cmd(f"{CMD_DEL}{rid}")
        if resp != b"OK":
            print(f"[KIN]   FAIL remove id={rid}: {resp!r}")
        else:
            print(f"[KIN]   removed id={rid}")

    errors = 0
    total = len(to_add | to_update)
    items = sorted(to_add | to_update)
    for idx, rid in enumerate(items):
        r = records_to_sync[rid]
        put_cmd = build_put_command(r)
        print(f"[KIN]   [{idx + 1}/{total}] {r['title']}")
        resp = cmd(put_cmd)
        if resp != b"OK":
            print(f"[KIN]   FAIL id={rid}: {resp!r}")
            errors += 1

    if not errors:
        print(f"[KIN]   synced {total} track(s)")

    ser.close()
    if errors:
        print(f"[KIN] sync completed with {errors} error(s); re-run to retry")
    else:
        print("[KIN] sync complete")


def main():
    parser = argparse.ArgumentParser(description="KIN Media Sync")
    parser.add_argument(
        "volume",
        help="Path to the mounted KIN volume (e.g. /Volumes/KIN)",
    )
    parser.add_argument(
        "--serial",
        "-s",
        default=None,
        help="CDC serial port (e.g. /dev/cu.usbmodem101). Auto-detected if omitted.",
    )
    parser.add_argument(
        "--dry-run",
        "-n",
        action="store_true",
        help="Only scan and report, don't write anything.",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Re-PUT every record even if unchanged (useful after a device catalog reset).",
    )
    args = parser.parse_args()

    if not os.path.isdir(args.volume):
        print(f"[KIN] error: {args.volume} is not a directory")
        sys.exit(1)

    print(f"[KIN] scanning {args.volume}/{MUSIC_DIR}/ for MP3 files...")
    mp3s = scan_mp3_files(args.volume)
    if not mp3s:
        print("[KIN] no MP3 files found")
        sys.exit(0)

    print(f"[KIN] found {len(mp3s)} MP3 file(s)")

    existing = read_catalog(args.volume)
    print(f"[KIN] existing catalog has {len(existing)} record(s)")

    new_records = {}
    for rel_path, full_path in mp3s:
        rid = fnv1a(rel_path)
        meta = read_id3_metadata(full_path)
        if meta:
            meta["id"] = rid
            meta["path"] = rel_path
            new_records[rid] = meta
            print(f"  {rid:08x}  {meta['title'] or os.path.basename(full_path)}")
        else:
            new_records[rid] = {
                "id": rid,
                "path": rel_path,
                "title": os.path.splitext(os.path.basename(full_path))[0],
                "artist": "",
                "album": "",
                "duration_ms": 0,
                "year": 0,
                "track_number": 0,
            }
            print(f"  {rid:08x}  {os.path.basename(full_path)} [no tags]")

    added = set(new_records.keys()) - set(existing.keys())
    removed = set(existing.keys()) - set(new_records.keys())
    print(f"\n[KIN] summary: +{len(added)}  -{len(removed)}  ={len(new_records)} total")

    if args.dry_run:
        print("[KIN] dry-run; no changes written")
        return

    serial_port = args.serial
    if serial_port is None:
        serial_port = find_kin_device()

    if serial_port:
        try:
            sync_via_cdc(args.volume, serial_port, new_records, force=args.force)
        except cdc_protocol.CdcProtocolError as exc:
            # Version/header mismatch with the single-sourced protocol:
            # refuse to guess past it (docs/CDC_PROTOCOL.md version assert).
            print(f"[KIN] FATAL: {exc}")
            sys.exit(1)
    else:
        print(
            "[KIN] device not found over CDC - skip sync (files will be indexed on next disconnect)"
        )
        print("[KIN]   (the device now has on-device ID3 scanning; dragging MP3s")
        print("[KIN]    to the volume and unplugging is the complete workflow)")


if __name__ == "__main__":
    main()
