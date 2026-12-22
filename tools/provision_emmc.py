#!/usr/bin/env python3
"""Put a provisioned littlefs image onto the board's MSC LUN, in one command.

Why this exists
---------------
``tools/kin_provision.py --mode image`` builds the littlefs image the firmware
mounts: the pica pack at ``/catalog.pica``, the manifest at ``/audio.index`` and
the audio for every entry. It ends at a file on the host, and until this tool
existed nothing in the tree could put that file on the card — ``docs/ASSETS.md``
§4 said so in as many words ("there is no raw block writer over SDIO and no MSC
export in this template").

There is now. ``AP510_ENABLE_USB_MSC=ON`` exports the littlefs PARTITION as a USB
mass-storage drive (``src/usb_msc.h``), so the image crosses to the board as raw
blocks on a device macOS already knows how to open. macOS cannot mount littlefs —
it never will — so raw blocks are the whole protocol: LUN block 0 is the
partition's first block, and the region after the partition is not addressable
through the LUN at all (``src/usb_medium.h``).

The geometry is not restated here
---------------------------------
Every number comes from ``<build>/emmc_geometry.json``, which ``CMakeLists.txt``
writes from ``src/storage_emmc.h`` at configure time — the same values the build
compiles in. This tool never invents a page size or a partition length; it reads
what the firmware will mount. If the image it builds is not exactly that many
bytes, or the target is too small, or the write does not read back to the same
sha256, it stops with a named reason and exit 2.

What a run prints
-----------------
The geometry and where it came from, the sha256 of the image, the byte count and
offset written, and the sha256 read back off the medium. A provisioning pass is
auditable afterwards: the same digest appears on the host image and on the
medium.

Usage (defaults are the pinned fixtures, so this is the one command):

    .venv/bin/python tools/provision_emmc.py --device /dev/rdisk4

    # no board attached: build and verify the image, write nothing
    .venv/bin/python tools/provision_emmc.py --dry-run

    # exercise the write path against a file that stands in for the raw LUN
    .venv/bin/python tools/provision_emmc.py --device build/provision-demo/lun.img

Nothing here erases the medium: the littlefs image IS the whole partition, so
writing it overwrites every block of it. The first blocks (the superblock
region) are additionally overwritten with 0xFF first, which is what makes a
re-provisioning pass start from an unmistakably blank metadata pair rather than
from whatever the previous image left there. Nothing outside the partition is
touched.
"""

import argparse
import hashlib
import json
import os
import pathlib
import subprocess
import sys

import kin_provision

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent
KIN_PROVISION = HERE / "kin_provision.py"

# The pinned fixtures. The pack and the manifest are pica's, vendored into the
# sibling kin-engines tree; the audio is the fixture set those ten entries name.
# They are defaults rather than arguments because "which content" has exactly
# one answer in this tree, and a provisioning run that quietly used other
# content would produce an image the firmware has never been tested against.
FIXTURES = REPO.parent / "kin-engines" / "pica" / "fixtures"
DEFAULT_PACK = FIXTURES / "catalog.seed.pack"
DEFAULT_MANIFEST = FIXTURES / "catalog.assets.json"
DEFAULT_AUDIO = FIXTURES / "audio" / "mp3"

DEFAULT_GEOMETRY = REPO / "build" / "gcc-debug" / "emmc_geometry.json"
DEFAULT_IMAGE = REPO / "build" / "provision-demo" / "catalog.img"

# How many medium blocks at the start of the partition are blanked to 0xFF
# before the image is written. 32 blocks is 16 KiB — far more than the two
# metadata pairs littlefs keeps at the front, and small enough that this is a
# wipe of the superblock region rather than a scrub of the medium.
DEFAULT_ERASE_BLOCKS = 32
ERASE_BYTE = 0xFF
CHUNK = 1 << 20


class ProvisionError(Exception):
    """A refusal: something the run will not do, with the reason named."""


def refuse(message):
    raise ProvisionError(message)


# ---- the geometry the firmware will mount ----


def load_geometry(path):
    """Read <build>/emmc_geometry.json and check it is self-consistent.

    The file is written by CMakeLists.txt, so it describes the build — not what
    a particular board holds. Its own internal arithmetic is verified here
    because a hand-edited or half-written file is exactly the case where a
    provisioning pass would produce an image the firmware refuses to mount.
    """
    if not path.is_file():
        refuse(
            f"no geometry at {path} — configure a build first "
            "(cmake --preset gcc-debug), or pass --geometry"
        )
    try:
        geometry = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        refuse(f"cannot read the geometry at {path}: {exc}")

    required = {
        "medium_block_bytes": int,
        "lfs_block_bytes": int,
        "partition_first_block": int,
        "partition_bytes": int,
    }
    for key, kind in required.items():
        if key not in geometry or not isinstance(geometry[key], kind):
            refuse(f"{path}: '{key}' is missing or not a {kind.__name__}")

    page = geometry["medium_block_bytes"]
    block = geometry["lfs_block_bytes"]
    first = geometry["partition_first_block"]
    total = geometry["partition_bytes"]

    if page <= 0 or block <= 0 or total <= 0:
        refuse(f"{path}: page/block/partition must be positive (page {page}, block {block})")
    if block % page:
        refuse(f"{path}: littlefs block {block} is not a whole number of {page}-byte pages")
    if total % block:
        refuse(
            f"{path}: partition {total} B is not a whole number of {block}-byte littlefs "
            f"blocks; the firmware would round it down and the image would not match"
        )
    offset = first * page
    if geometry.get("partition_offset_bytes", offset) != offset:
        refuse(
            f"{path}: partition_offset_bytes disagrees with "
            f"partition_first_block({first}) * medium_block_bytes({page}) = {offset}"
        )
    geometry["partition_offset_bytes"] = offset
    geometry["partition_lfs_blocks"] = total // block
    geometry["source"] = str(path)
    return geometry


# ---- the image ----


def validate_manifest(path):
    """Validate the manifest's asset keys against the ADR 0007 §2 extension set."""
    try:
        return kin_provision.load_manifest(path)
    except kin_provision.ProvisionError as exc:
        refuse(f"manifest {path}: {exc}")


def build_image(geometry, args):
    """Build the image with tools/kin_provision.py, then hold it to the geometry."""
    command = [
        sys.executable,
        str(KIN_PROVISION),
        "--pack",
        str(args.pack),
        "--manifest",
        str(args.manifest),
        "--audio",
        str(args.audio),
        "--out",
        str(args.image),
        "--mode",
        "image",
        # The three numbers littlefs is configured with, passed from the build's
        # own geometry file so the image cannot be written for a different page.
        "--bytes",
        str(geometry["partition_bytes"]),
        "--page",
        str(geometry["medium_block_bytes"]),
        "--block",
        str(geometry["lfs_block_bytes"]),
        "--erase",
        str(geometry["lfs_block_bytes"]),
    ]
    if args.expect_pack_bytes:
        command += ["--expect-pack-bytes", str(args.expect_pack_bytes)]
    if args.workdir:
        command += ["--workdir", str(args.workdir)]
    print("provision_emmc: " + " ".join(command))
    completed = subprocess.run(command, check=False)
    if completed.returncode != 0:
        refuse(f"kin_provision refused (exit {completed.returncode}); nothing was written")

    size = args.image.stat().st_size
    if size != geometry["partition_bytes"]:
        refuse(
            f"the image is {size} B but the partition is {geometry['partition_bytes']} B; "
            "writing it would leave the tail of the partition holding a previous image"
        )
    return size


def sha256_file(path, limit=None):
    digest = hashlib.sha256()
    remaining = limit
    with open(path, "rb") as handle:
        while True:
            want = CHUNK if remaining is None else min(CHUNK, remaining)
            if want == 0:
                break
            chunk = handle.read(want)
            if not chunk:
                break
            digest.update(chunk)
            if remaining is not None:
                remaining -= len(chunk)
    return digest.hexdigest()


# ---- the target ----


def target_bytes(handle, path):
    """The target's size in bytes, refusing one that cannot hold the partition."""
    try:
        handle.seek(0, os.SEEK_END)
        size = handle.tell()
    except OSError as exc:
        refuse(f"{path}: cannot seek to the end: {exc}")
    if size <= 0:
        refuse(
            f"{path}: reports 0 bytes. On macOS use the raw node (/dev/rdiskN, not "
            "/dev/diskN) and check the drive is the board's MSC LUN"
        )
    return size


def write_image(handle, image, offset, size, erase_blocks, medium_block_bytes):
    """Blank the superblock region, then write the image at `offset`."""
    erase_bytes = erase_blocks * medium_block_bytes
    if erase_bytes > size:
        refuse(
            f"--erased-blocks {erase_blocks} is {erase_bytes} B, larger than the "
            f"{size} B image; that would blank more than the partition"
        )
    if erase_bytes:
        handle.seek(offset)
        blank = bytes([ERASE_BYTE]) * min(CHUNK, erase_bytes)
        remaining = erase_bytes
        while remaining:
            take = min(len(blank), remaining)
            handle.write(blank[:take])
            remaining -= take
        handle.flush()
        print(
            f"provision_emmc: blanked the first {erase_bytes} B of the partition "
            f"({erase_blocks} x {medium_block_bytes} B) to 0x{ERASE_BYTE:02X}"
        )

    written = 0
    handle.seek(offset)
    with open(image, "rb") as source:
        while True:
            chunk = source.read(CHUNK)
            if not chunk:
                break
            handle.write(chunk)
            written += len(chunk)
    handle.flush()
    os.fsync(handle.fileno())
    return written


def read_back_digest(handle, offset, size):
    """Hash what the medium actually returns, not what we meant to write."""
    handle.seek(offset)
    digest = hashlib.sha256()
    remaining = size
    while remaining:
        chunk = handle.read(min(CHUNK, remaining))
        if not chunk:
            break
        digest.update(chunk)
        remaining -= len(chunk)
    if remaining:
        refuse(f"the medium returned {size - remaining} B of {size}; the write did not land")
    return digest.hexdigest()


# ---- main ----


def parse_args(argv):
    parser = argparse.ArgumentParser(
        description=(
            "Build the provisioning image from the pinned fixtures and write it into the "
            "device's MSC LUN, raw, at the partition offset."
        ),
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "--geometry",
        type=pathlib.Path,
        default=DEFAULT_GEOMETRY,
        help="emmc_geometry.json written by the build (default: build/gcc-debug)",
    )
    parser.add_argument(
        "--device",
        type=pathlib.Path,
        default=None,
        help=(
            "raw LUN to write: /dev/rdiskN on macOS, or a file that stands in for one "
            "when no board is attached. Nothing is written without it unless --dry-run"
        ),
    )
    parser.add_argument(
        "--image",
        type=pathlib.Path,
        default=DEFAULT_IMAGE,
        help=f"where to build the littlefs image (default: {DEFAULT_IMAGE})",
    )
    parser.add_argument("--pack", type=pathlib.Path, default=DEFAULT_PACK, help="pica v2 pack")
    parser.add_argument(
        "--manifest", type=pathlib.Path, default=DEFAULT_MANIFEST, help="assets manifest"
    )
    parser.add_argument(
        "--audio",
        type=pathlib.Path,
        default=DEFAULT_AUDIO,
        help="directory of <sha256>.<ext> files "
        "(ext per codec: mp3, wav, flac, aac, opus, ogg, m4a)",
    )
    parser.add_argument(
        "--expect-pack-bytes",
        type=int,
        default=None,
        help="refuse a pack of another size (passed through to kin_provision)",
    )
    parser.add_argument(
        "--erased-blocks",
        type=int,
        default=DEFAULT_ERASE_BLOCKS,
        help=(
            "medium blocks of the partition's front to blank to 0xFF before writing "
            f"(default {DEFAULT_ERASE_BLOCKS}; 0 disables). Never more than the partition"
        ),
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="build and verify the image, print its digest, write nothing",
    )
    parser.add_argument("--workdir", type=pathlib.Path, default=None, help="scratch directory")
    return parser.parse_args(argv)


def main(argv):
    args = parse_args(argv)

    geometry = load_geometry(args.geometry)
    validate_manifest(args.manifest)
    page = geometry["medium_block_bytes"]
    block = geometry["lfs_block_bytes"]
    offset = geometry["partition_offset_bytes"]
    total = geometry["partition_bytes"]
    print(
        f"provision_emmc: geometry from {geometry['source']}: partition {total} B at "
        f"medium block {geometry['partition_first_block']} (offset {offset} B), "
        f"page {page}, block {block}, {geometry['partition_lfs_blocks']} littlefs blocks"
    )
    if not geometry.get("capacity_is_measured", False):
        note = geometry.get("capacity_note")
        if note:
            print(f"provision_emmc: capacity note: {note}")

    args.image.parent.mkdir(parents=True, exist_ok=True)
    size = build_image(geometry, args)
    image_digest = sha256_file(args.image)
    print(f"provision_emmc: image {args.image} ({size} B) sha256 {image_digest}")

    if args.dry_run:
        print("provision_emmc: --dry-run: nothing written")
        return 0
    if args.device is None:
        refuse("no --device given; write the image with --device /dev/rdiskN, or use --dry-run")

    if not args.device.exists():
        refuse(f"{args.device} does not exist")

    with open(args.device, "r+b", buffering=0) as handle:
        available = target_bytes(handle, args.device)
        if offset + total > available:
            refuse(
                f"{args.device} is {available} B but the partition needs "
                f"{offset + total} B (offset {offset} + partition {total}); this is not the "
                "board's LUN, or the drive is smaller than the geometry this build mounts"
            )
        if available % page:
            refuse(
                f"{args.device} is {available} B, not a whole number of {page}-byte blocks; "
                "refusing to write a block device whose size the geometry cannot describe"
            )
        print(
            f"provision_emmc: target {args.device} {available} B; partition is "
            f"{offset}..{offset + total - 1} B of it"
        )
        written = write_image(handle, args.image, offset, size, args.erased_blocks, page)
        print(f"provision_emmc: wrote {written} B at offset {offset} — sha256 {image_digest}")
        medium_digest = read_back_digest(handle, offset, size)

    if medium_digest != image_digest:
        refuse(
            f"read-back sha256 {medium_digest} does not match the image's {image_digest}; "
            "the medium did not take the bytes"
        )
    print(f"provision_emmc: read back {size} B — sha256 {medium_digest} (matches)")
    print(
        "provision_emmc: done. Eject the drive and power-cycle the board: boot mounts this "
        "image (docs/ASSETS.md §4)"
    )
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except ProvisionError as exc:
        print(f"provision_emmc: REFUSED: {exc}", file=sys.stderr)
        sys.exit(2)
