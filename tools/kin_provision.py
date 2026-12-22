#!/usr/bin/env python3
"""Build a provisionable image for the audio side: the pack, the manifest, the assets.

Why this exists
---------------
The pack references audio by content address, and the device resolves that
address through `/audio.index` (pinned in ``src/asset_store.h``). Neither the
catalog nor the audio can appear on an eMMC by magic: until this tool existed,
``kin_lfs_format`` and ``kin_lfs_catalog_write`` had no caller outside the host
tests and the first boot of a blank card could only ever reach "no image"
(``docs/BOOT.md`` §4.1).

What it writes
--------------
Three things, into a littlefs image (``--mode image``) or a directory tree that
an MSC-style copy can drop onto a provisioned filesystem (``--mode tree``):

  ``/catalog.pica``        the pack, verbatim, written ONCE by the firmware's
                          own writer (``kin_lfs_catalog_write``, which refuses a
                          second write);
  ``/audio.index``         the manifest in the pinned 40-byte-per-entry format;
  ``audio/<sha256>.<ext>`` the bytes, named by the FULL digest plus the
                          codec's extension (ADR 0007 §2: mp3, wav, flac, aac,
                          opus, ogg, m4a) — the same key the website fetches
                          from R2, so no mapping table sits between the two
                          media.

How the image is written
------------------------
The image is not re-implemented in Python. The tool generates a small C program
in its work directory, compiles it against THIS REPOSITORY's
``third_party/littlefs`` and ``src/storage_lfs.c``, and drives it. So the image
is produced by the same formatter and the same writer the board mounts and
writes with — the format cannot drift from the firmware's because it is the
firmware's code, built for the host.

Refusals, never repairs
-----------------------
Each of these stops the run with a named reason and a nonzero exit:

  * the pack is not a pica v3 pack, its header CRC fails, or its declared
    ``total_size`` is not the file's size;
  * the manifest is not the documented JSON, or an entry's ``id`` is not the
    first four bytes of its own ``sha256``, or ``id == 0``, or two entries share
    an id or a digest, or a ``key`` is not ``audio/<sha256>.<ext>`` with a
    digest matching its own ``sha256`` and an extension from the codec set;
  * an asset the manifest names is missing from ``--audio``, has a different
    size, or hashes to a different digest;
  * the image is too small for what was asked to be written (littlefs returns
    NOSPC — the tool says so and suggests a size instead of truncating);
  * the read-back does not reproduce what was written, byte for byte.

Nothing is verified by trust: ``--mode tree`` re-reads and re-hashes every file
it wrote, and ``--mode image`` mounts the image again through the same C helper
and compares the bytes it gets back against the staging tree.
"""

import argparse
import hashlib
import json
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from dataclasses import dataclass

# ---- the two wire formats this tool must agree with ----
#
# The manifest layout is pinned in src/asset_store.h (magic, version, entry
# size, crc over the entries). The pack header is pica 3.0's wire
# (48 bytes, magic "PICA", version 3; v2 packs are refused).
INDEX_MAGIC = b"KAUD"
INDEX_VERSION = 1
INDEX_HEADER_SIZE = 16
INDEX_ENTRY_SIZE = 40
INDEX_MAX_ENTRIES = 512
PACK_MAGIC = b"PICA"
PACK_VERSION = 3
PACK_HEADER_SIZE = 48
SHA256_BYTES = 32

# Geometry defaults mirror the board: src/storage_emmc.h states a 512-byte
# medium block (KIN_EMMC_MEDIUM_BLOCK_BYTES) and a 4096-byte littlefs block
# (KIN_EMMC_LFS_BLOCK_BYTES), and the binding derives page = 512, erase = 4096
# from them. An image written with different numbers is an image the firmware
# refuses to mount, so these are overridable but not guessed.
PAGE_BYTES = 512
BLOCK_BYTES = 4096
ERASE_BYTES = 4096
COPY_CHUNK = 1 << 16

ASSET_KEY_PREFIX = "audio/"
# ADR 0007 §2 / pica CATALOG.md §7.7: codec value -> asset key extension.
# The manifest may use any of these; MP3 stays the default for a keyless
# legacy manifest and existing fixtures.
AUDIO_EXT_BY_CODEC = {
    1: "mp3",
    2: "wav",
    3: "flac",
    4: "aac",
    5: "opus",
    6: "ogg",
    7: "m4a",
}
AUDIO_EXTENSIONS = frozenset(AUDIO_EXT_BY_CODEC.values())
DEFAULT_ASSET_EXT = "mp3"


class ProvisionError(Exception):
    """A refusal: the input is not something this tool will write."""


def validate_asset_key(key: str, digest: str) -> str:
    """Require ``audio/<sha256>.<ext>`` with ext from the ADR 0007 set.

    Returns the extension. The digest must be the entry's own sha256, so a
    mislabelled key cannot make a host read one asset's bytes for another id.
    """
    if not isinstance(key, str) or not key.startswith(ASSET_KEY_PREFIX):
        refuse(f"key {key!r} is not 'audio/<sha256>.<ext>'")
    rest = key[len(ASSET_KEY_PREFIX) :]
    stem, dot, ext = rest.rpartition(".")
    if not dot or stem != digest or ext not in AUDIO_EXTENSIONS:
        allowed = ", ".join(sorted(AUDIO_EXTENSIONS))
        refuse(f"key {key!r} is not 'audio/<sha256>.<ext>' (ext one of {allowed})")
    return ext


@dataclass(frozen=True)
class Asset:
    id: int
    size: int
    sha256: str
    key: str

    @property
    def ext(self) -> str:
        return self.key.rsplit(".", 1)[1]

    @property
    def filename(self) -> str:
        return self.key[len(ASSET_KEY_PREFIX) :]


def refuse(message: str) -> None:
    raise ProvisionError(message)


# ---- the manifest ----


def _sha256_field(entry: dict, index: int) -> str:
    digest = entry.get("sha256")
    if not isinstance(digest, str) or len(digest) != 2 * SHA256_BYTES:
        refuse(f"assets[{index}]: sha256 must be {2 * SHA256_BYTES} hex characters")
    try:
        int(digest, 16)
    except ValueError:
        refuse(f"assets[{index}]: sha256 is not hexadecimal: {digest!r}")
    if digest != digest.lower():
        refuse(f"assets[{index}]: sha256 must be lowercase: {digest!r}")
    return digest


def load_manifest(path: pathlib.Path) -> list[Asset]:
    """Read the assets manifest, enforce the id rule, and return it sorted by id.

    The id rule is pica's (docs/AUDIO.md §4): ``id = int(sha256[0:8], 16)``, i.e.
    the first four digest bytes big-endian, and 0 is reserved for "no audio".
    The device checks the same two things when it binds the manifest
    (``kin_asset_store_bind``), so a manifest that gets past this tool and past
    that check cannot disagree with itself.
    """
    if not path.is_file():
        refuse(f"manifest not found: {path}")
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        refuse(f"manifest is not JSON: {path}: {exc}")
    if not isinstance(document, dict) or not isinstance(document.get("assets"), list):
        refuse(f"manifest has no 'assets' array: {path}")

    assets: list[Asset] = []
    seen_ids: dict[int, str] = {}
    seen_digests: set[str] = set()
    for index, entry in enumerate(document["assets"]):
        if not isinstance(entry, dict):
            refuse(f"assets[{index}] is not an object")
        digest = _sha256_field(entry, index)

        declared_id = entry.get("id")
        if not isinstance(declared_id, int) or isinstance(declared_id, bool):
            refuse(f"assets[{index}]: id must be an integer")
        derived_id = int(digest[:8], 16)
        if declared_id != derived_id:
            refuse(
                f"assets[{index}]: id {declared_id} is not the first four bytes of its "
                f"sha256 ({derived_id})"
            )
        if declared_id == 0:
            refuse(f"assets[{index}]: id 0 is reserved for 'no audio'")

        size = entry.get("bytes")
        if not isinstance(size, int) or isinstance(size, bool) or size <= 0:
            refuse(f"assets[{index}]: bytes must be a positive integer")

        key = entry.get("key")
        if key is None:
            key = f"audio/{digest}.{DEFAULT_ASSET_EXT}"
        else:
            validate_asset_key(key, digest)

        if declared_id in seen_ids:
            refuse(f"assets[{index}]: id {declared_id} is used twice")
        if digest in seen_digests:
            refuse(f"assets[{index}]: sha256 {digest} appears twice")
        seen_ids[declared_id] = digest
        seen_digests.add(digest)
        assets.append(Asset(id=declared_id, size=size, sha256=digest, key=key))

    if not assets:
        refuse(f"manifest declares no assets: {path}")
    if len(assets) > INDEX_MAX_ENTRIES:
        refuse(f"manifest declares {len(assets)} assets; the index holds {INDEX_MAX_ENTRIES}")
    # Ascending by id is part of the format: the device binary-searches it.
    assets.sort(key=lambda asset: asset.id)
    return assets


def build_index(assets: list[Asset]) -> bytes:
    """The `/audio.index` bytes for these assets, in the pinned layout."""
    entries = b"".join(
        struct.pack("<II", asset.id, asset.size) + bytes.fromhex(asset.sha256) for asset in assets
    )
    crc = zlib.crc32(entries) & 0xFFFFFFFF
    header = (
        INDEX_MAGIC
        + struct.pack("<HHI", INDEX_VERSION, INDEX_ENTRY_SIZE, len(assets))
        + struct.pack("<I", crc)
    )
    assert len(header) == INDEX_HEADER_SIZE
    assert len(entries) == INDEX_ENTRY_SIZE * len(assets)
    return header + entries


# ---- the pack ----


def read_pack(path: pathlib.Path, expect_bytes: int | None) -> bytes:
    """Read the pack and refuse anything that is not a pica v3 image.

    The header CRC is checked because a pack with a corrupt header is a pack the
    device refuses at ``kin_catalog_mount`` — better to find that here, where the
    message can say which check failed.
    """
    if not path.is_file():
        refuse(f"pack not found: {path}")
    data = path.read_bytes()
    if len(data) < PACK_HEADER_SIZE:
        refuse(f"pack is shorter than a pica header ({len(data)} B): {path}")
    if data[0:4] != PACK_MAGIC:
        refuse(f"pack does not start with {PACK_MAGIC!r}: {path}")
    version, header_size = struct.unpack_from("<HH", data, 4)
    if version != PACK_VERSION:
        refuse(f"pack is pica v{version}; this tool reads v{PACK_VERSION} only")
    if header_size != PACK_HEADER_SIZE:
        refuse(f"pack header_size is {header_size}; expected {PACK_HEADER_SIZE}")
    (total_size,) = struct.unpack_from("<I", data, 36)
    if total_size != len(data):
        refuse(f"pack declares {total_size} B but is {len(data)} B")
    (declared_crc,) = struct.unpack_from("<I", data, 44)
    actual_crc = zlib.crc32(data[0:44]) & 0xFFFFFFFF
    if declared_crc != actual_crc:
        refuse(f"pack header CRC is 0x{declared_crc:08X}, computed 0x{actual_crc:08X}")
    if expect_bytes is not None and len(data) != expect_bytes:
        refuse(f"pack is {len(data)} B; --expect-pack-bytes said {expect_bytes} B")
    return data


# ---- the assets on disk ----


def collect_audio(
    manifest_path: pathlib.Path, assets: list[Asset], audio_dir: pathlib.Path
) -> dict[str, pathlib.Path]:
    """Map each digest to its file, refusing anything the manifest does not describe.

    This is the check the device cannot make: it has no sha256 and no patience
    for 62 MB. What the device does check is presence and length against the
    same manifest (``kin_asset_lookup``), so the two halves together mean "the
    id names bytes that were verified where verifying was affordable".
    """
    if not audio_dir.is_dir():
        refuse(f"audio directory not found: {audio_dir}")
    sources: dict[str, pathlib.Path] = {}
    for asset in assets:
        candidate = audio_dir / asset.filename
        if not candidate.is_file():
            refuse(
                f"asset {asset.id} ({asset.key}) is missing from {audio_dir}: "
                f"expected {candidate.name}"
            )
        size = candidate.stat().st_size
        if size != asset.size:
            refuse(
                f"asset {asset.id} is {size} B on disk but the manifest ({manifest_path.name}) "
                f"declares {asset.size} B"
            )
        digest = hashlib.sha256()
        with candidate.open("rb") as handle:
            for chunk in iter(lambda: handle.read(COPY_CHUNK), b""):
                digest.update(chunk)
        actual = digest.hexdigest()
        if actual != asset.sha256:
            refuse(
                f"asset {asset.id} hashes to {actual} on disk but the manifest declares "
                f"{asset.sha256}: the file is not the bytes that were encoded"
            )
        sources[asset.sha256] = candidate
    return sources


# ---- the output trees ----


def write_tree(
    out_dir: pathlib.Path,
    pack: bytes,
    index: bytes,
    assets: list[Asset],
    sources: dict[str, pathlib.Path],
) -> None:
    """Lay the three things out as a directory tree (the MSC-style copy)."""
    audio_out = out_dir / "audio"
    audio_out.mkdir(parents=True, exist_ok=True)
    (out_dir / "catalog.pica").write_bytes(pack)
    (out_dir / "audio.index").write_bytes(index)
    for asset in assets:
        shutil.copyfile(sources[asset.sha256], audio_out / asset.filename)


def verify_tree(out_dir: pathlib.Path, pack: bytes, index: bytes, assets: list[Asset]) -> int:
    """Re-read every file that was written and prove it is what was asked for."""
    total = 0
    catalog = out_dir / "catalog.pica"
    if not catalog.is_file() or catalog.read_bytes() != pack:
        refuse(f"read-back: {catalog} does not reproduce the pack")
    index_path = out_dir / "audio.index"
    if not index_path.is_file() or index_path.read_bytes() != index:
        refuse(f"read-back: {index_path} does not reproduce the manifest")
    for asset in assets:
        path = out_dir / asset.key
        if not path.is_file():
            refuse(f"read-back: {path} is missing")
        digest = hashlib.sha256()
        size = 0
        with path.open("rb") as handle:
            for chunk in iter(lambda: handle.read(COPY_CHUNK), b""):
                size += len(chunk)
                digest.update(chunk)
        if size != asset.size or digest.hexdigest() != asset.sha256:
            refuse(
                f"read-back: {path.name} is {size} B / {digest.hexdigest()}, "
                f"expected {asset.size} B / {asset.sha256}"
            )
        total += size
    return total


# ---- the littlefs image ----
#
# The helper is generated, compiled against this repository's littlefs and
# src/storage_lfs.c, and driven twice: once to write, once to read back. It is
# not part of the firmware and is not committed — it exists so the image is
# produced and re-read by the code the board uses, rather than by a Python
# re-implementation of a block filesystem.
HELPER_SOURCE = r"""
/* Generated by tools/kin_provision.py. Do not edit; it is rebuilt every run. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lfs.h"
#include "storage_lfs.h"

#define MAX_PAGE 4096u
#define COPY_CHUNK 65536u

static FILE *g_dev;
static kin_blockdev_io_t g_io;

static int dev_seek(uint32_t addr) {
    return fseek(g_dev, (long)addr, SEEK_SET) == 0 ? 0 : -1;
}

static int dev_read(void *ctx, uint32_t addr, uint8_t *out, uint32_t len) {
    (void)ctx;
    if (dev_seek(addr) != 0) {
        return -1;
    }
    if (len != 0u && fread(out, 1, len, g_dev) != len) {
        return -1;
    }
    return 0;
}

static int dev_write(void *ctx, uint32_t addr, const uint8_t *in, uint32_t len) {
    (void)ctx;
    if (dev_seek(addr) != 0) {
        return -1;
    }
    if (len != 0u && fwrite(in, 1, len, g_dev) != len) {
        return -1;
    }
    return 0;
}

static int dev_erase(void *ctx, uint32_t addr, uint32_t len) {
    static uint8_t pad[MAX_PAGE];
    uint32_t chunk;
    (void)ctx;
    memset(pad, 0xFF, sizeof(pad));
    while (len != 0u) {
        chunk = (len < MAX_PAGE) ? len : MAX_PAGE;
        if (dev_seek(addr) != 0 || fwrite(pad, 1, chunk, g_dev) != chunk) {
            return -1;
        }
        addr += chunk;
        len -= chunk;
    }
    return 0;
}

static int fill_image(uint32_t capacity) {
    static uint8_t pad[MAX_PAGE];
    uint32_t done = 0u;
    uint32_t chunk;
    memset(pad, 0xFF, sizeof(pad));
    if (fseek(g_dev, 0, SEEK_SET) != 0) {
        return -1;
    }
    while (done < capacity) {
        chunk = (capacity - done < MAX_PAGE) ? (capacity - done) : MAX_PAGE;
        if (fwrite(pad, 1, chunk, g_dev) != chunk) {
            return -1;
        }
        done += chunk;
    }
    return fflush(g_dev) == 0 ? 0 : -1;
}

static int write_one(kin_lfs_t *fs, const char *path, const char *source) {
    static uint8_t cache[MAX_PAGE];
    static uint8_t chunk[COPY_CHUNK];
    struct lfs_file_config fcfg;
    lfs_file_t file;
    FILE *in;
    size_t got;
    int rc;

    in = fopen(source, "rb");
    if (in == NULL) {
        fprintf(stderr, "helper: cannot open %s\n", source);
        return -1;
    }
    fcfg.buffer = cache;
    fcfg.attrs = NULL;
    fcfg.attr_count = 0;
    rc = lfs_file_opencfg(&fs->lfs, &file, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_EXCL, &fcfg);
    if (rc != 0) {
        fprintf(stderr, "helper: cannot create %s in the image (lfs %d)\n", path, rc);
        fclose(in);
        return -1;
    }
    while ((got = fread(chunk, 1, sizeof(chunk), in)) > 0) {
        if (lfs_file_write(&fs->lfs, &file, chunk, (lfs_size_t)got) != (lfs_ssize_t)got) {
            fprintf(stderr, "helper: short write to %s%s\n", path,
                    " (image too small? raise --bytes)");
            fclose(in);
            return -1;
        }
    }
    fclose(in);
    if (lfs_file_close(&fs->lfs, &file) != 0) {
        fprintf(stderr, "helper: cannot commit %s\n", path);
        return -1;
    }
    return 0;
}

static int dump_one(kin_lfs_t *fs, const char *path, const char *out) {
    static uint8_t cache[MAX_PAGE];
    static uint8_t chunk[COPY_CHUNK];
    kin_lfs_stream_t stream;
    FILE *to;
    uint32_t size;
    uint32_t want;
    int rc;

    rc = kin_lfs_stream_open(fs, path, &stream, cache, MAX_PAGE, &size);
    if (rc != KIN_LFS_OK) {
        fprintf(stderr, "helper: cannot open %s (%s)\n", path, kin_lfs_status_name(rc));
        return -1;
    }
    to = fopen(out, "wb");
    if (to == NULL) {
        fprintf(stderr, "helper: cannot create %s\n", out);
        kin_lfs_stream_close(fs, &stream);
        return -1;
    }
    while (stream.pos < size) {
        want = size - stream.pos;
        if (want > COPY_CHUNK) {
            want = COPY_CHUNK;
        }
        rc = kin_lfs_stream_read(fs, &stream, chunk, want);
        if (rc != KIN_LFS_OK) {
            fprintf(stderr, "helper: read of %s failed (%s)\n", path, kin_lfs_status_name(rc));
            fclose(to);
            kin_lfs_stream_close(fs, &stream);
            return -1;
        }
        if (fwrite(chunk, 1, want, to) != want) {
            fclose(to);
            kin_lfs_stream_close(fs, &stream);
            return -1;
        }
    }
    fclose(to);
    kin_lfs_stream_close(fs, &stream);
    printf("read-back %s %lu\n", path, (unsigned long)size);
    return 0;
}

static void dump_name(const char *path, char *out, size_t cap) {
    size_t i = 0;
    size_t at = 0;
    if (path[0] == '/') {
        i = 1;
    }
    while (path[i] != '\0' && at + 1 < cap) {
        out[at++] = (path[i] == '/') ? '-' : path[i];
        i++;
    }
    out[at] = '\0';
}

static int mount_image(kin_lfs_t *fs, const char *image, int format) {
    memset(fs, 0, sizeof(*fs));
    g_io.read = dev_read;
    g_io.write = dev_write;
    g_io.erase = dev_erase;
    g_io.ctx = NULL;
    g_dev = fopen(image, format ? "w+b" : "r+b");
    if (g_dev == NULL) {
        fprintf(stderr, "helper: cannot open image %s\n", image);
        return -1;
    }
    if (format) {
        if (fseek(g_dev, 0, SEEK_SET) != 0 ||
            ftruncate(fileno(g_dev), (long)g_io.geom.capacity) != 0 ||
            fill_image(g_io.geom.capacity) != 0) {
            fprintf(stderr, "helper: cannot size the image to %lu B\n",
                    (unsigned long)g_io.geom.capacity);
            return -1;
        }
        if (kin_lfs_format(fs, g_io) != KIN_LFS_OK) {
            fprintf(stderr, "helper: format failed\n");
            return -1;
        }
    }
    if (kin_lfs_mount(fs, g_io) != KIN_LFS_OK) {
        fprintf(stderr, "helper: mount failed\n");
        return -1;
    }
    return 0;
}

int main(int argc, char **argv) {
    kin_lfs_t fs;
    char line[2048];
    FILE *list;
    int format;

    if (argc < 8) {
        fprintf(stderr, "usage: %s write|dump <image> <page> <block> <erase> <capacity> "
                        "<list> [<outdir>]\n", argv[0]);
        return 2;
    }
    format = (strcmp(argv[1], "write") == 0) ? 1 : 0;
    g_io.geom.page_size = (uint32_t)strtoul(argv[3], NULL, 10);
    g_io.geom.block_size = (uint32_t)strtoul(argv[4], NULL, 10);
    g_io.geom.erase_size = (uint32_t)strtoul(argv[5], NULL, 10);
    g_io.geom.capacity = (uint32_t)strtoul(argv[6], NULL, 10);
    if (g_io.geom.page_size == 0u || g_io.geom.page_size > MAX_PAGE ||
        g_io.geom.block_size == 0u || g_io.geom.erase_size == 0u ||
        g_io.geom.capacity == 0u) {
        fprintf(stderr, "helper: unusable geometry\n");
        return 2;
    }
    if (mount_image(&fs, argv[2], format) != 0) {
        return 1;
    }
    if (format) {
        if (lfs_mkdir(&fs.lfs, KIN_LFS_ASSET_DIR) != 0) {
            fprintf(stderr, "helper: cannot create %s/\n", KIN_LFS_ASSET_DIR);
            return 1;
        }
    }
    list = fopen(argv[7], "r");
    if (list == NULL) {
        fprintf(stderr, "helper: cannot read list %s\n", argv[7]);
        return 1;
    }
    while (fgets(line, sizeof(line), list) != NULL) {
        char *tab = strchr(line, '\t');
        char *nl;
        int rc;
        if (tab == NULL) {
            continue;
        }
        *tab = '\0';
        nl = strchr(tab + 1, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        if (format) {
            if (strcmp(line, KIN_LFS_CATALOG_PATH) == 0) {
                /* The firmware's own writer, which is what enforces "the catalog
                 * is written once": the read-only rule is the shipped one. */
                FILE *in = fopen(tab + 1, "rb");
                long len;
                uint8_t *bytes;
                if (in == NULL) {
                    fprintf(stderr, "helper: cannot open %s\n", tab + 1);
                    return 1;
                }
                fseek(in, 0, SEEK_END);
                len = ftell(in);
                fseek(in, 0, SEEK_SET);
                bytes = (uint8_t *)malloc((size_t)((len > 0) ? len : 1));
                if (bytes == NULL || len <= 0 ||
                    fread(bytes, 1, (size_t)len, in) != (size_t)len) {
                    fprintf(stderr, "helper: cannot read %s\n", tab + 1);
                    fclose(in);
                    free(bytes);
                    return 1;
                }
                fclose(in);
                rc = kin_lfs_catalog_write(&fs, bytes, (uint32_t)len);
                free(bytes);
                if (rc != KIN_LFS_OK) {
                    fprintf(stderr, "helper: catalog write refused (%s)\n",
                            kin_lfs_status_name(rc));
                    return 1;
                }
                printf("wrote %s %ld\n", line, len);
            } else {
                if (write_one(&fs, line, tab + 1) != 0) {
                    return 1;
                }
                printf("wrote %s\n", line);
            }
        } else {
            char out[600];
            char joined[700];
            dump_name(line, out, sizeof(out));
            snprintf(joined, sizeof(joined), "%s/%s", argv[8], out);
            if (dump_one(&fs, line, joined) != 0) {
                return 1;
            }
        }
    }
    fclose(list);
    kin_lfs_unmount(&fs);
    fclose(g_dev);
    return 0;
}
"""


def compile_helper(work_dir: pathlib.Path, page_bytes: int, cc: str) -> pathlib.Path:
    """Generate and compile the writer/reader helper for this littlefs geometry."""
    repo = pathlib.Path(__file__).resolve().parent.parent
    littlefs = repo / "third_party" / "littlefs"
    source = work_dir / "kin_provision_helper.c"
    binary = work_dir / "kin_provision_helper"
    source.write_text(HELPER_SOURCE, encoding="utf-8")
    if not (littlefs / "lfs.c").is_file():
        refuse(f"vendored littlefs is missing: {littlefs}")
    command = [
        cc,
        "-O2",
        "-std=c11",
        "-o",
        str(binary),
        str(source),
        str(repo / "src" / "storage_lfs.c"),
        str(littlefs / "lfs.c"),
        str(littlefs / "lfs_util.c"),
        "-I",
        str(repo / "src"),
        "-I",
        str(littlefs),
        "-DLFS_NO_MALLOC=1",
        f"-DKIN_LFS_MAX_PAGE_SIZE={page_bytes}",
    ]
    result = subprocess.run(command, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        refuse(
            "cannot build the host writer (the image is written by the firmware's own "
            f"storage layer, so a C compiler is required):\n{result.stderr.strip()}"
        )
    return binary


def image_capacity(content_bytes: int, files: int, block_bytes: int) -> int:
    """A size for the image: what goes in, plus metadata, rounded up to a block.

    littlefs needs a head block per file and two metadata pairs; a megabyte of
    slack covers a directory whose long names spill their metadata block. The
    writer still reports NOSPC if this is wrong, and the tool repeats it as a
    refusal with the size it would have needed — this is a good guess, not a
    promise.
    """
    slack = max(1 << 20, (files + 8) * block_bytes * 2)
    total = content_bytes + slack
    return ((total + block_bytes - 1) // block_bytes) * block_bytes


def write_image(
    image: pathlib.Path,
    work_dir: pathlib.Path,
    staging: pathlib.Path,
    assets: list[Asset],
    capacity: int,
    page_bytes: int,
    block_bytes: int,
    erase_bytes: int,
    cc: str,
) -> int:
    """Write the image with the compiled helper, then read every file back out."""
    order = ["/catalog.pica", "/audio.index"]
    order += [asset.key for asset in assets]
    list_path = work_dir / "image.list"
    list_path.write_text(
        "".join(f"{lfs_path}\t{_staging_source(staging, lfs_path)}\n" for lfs_path in order),
        encoding="utf-8",
    )
    helper = compile_helper(work_dir, page_bytes, cc)
    if image.exists():
        image.unlink()

    def run(mode: str, out_dir: pathlib.Path | None) -> subprocess.CompletedProcess[str]:
        argv = [
            str(helper),
            mode,
            str(image),
            str(page_bytes),
            str(block_bytes),
            str(erase_bytes),
            str(capacity),
            str(list_path),
        ]
        if out_dir is not None:
            argv.append(str(out_dir))
        return subprocess.run(argv, capture_output=True, text=True, check=False)

    written = run("write", None)
    if written.returncode != 0:
        if "too small" in written.stderr or "short write" in written.stderr:
            refuse(
                f"the image is too small for {len(order)} files; raise --bytes above "
                f"{capacity} B\nthe writer said: {written.stderr.strip()}"
            )
        refuse(f"the image writer failed:\n{written.stderr.strip()}")

    dump_dir = work_dir / "readback"
    if dump_dir.exists():
        shutil.rmtree(dump_dir)
    dump_dir.mkdir(parents=True)
    read_back = run("dump", dump_dir)
    if read_back.returncode != 0:
        refuse(f"the image could not be read back:\n{read_back.stderr.strip()}")

    total = 0
    for lfs_path in order:
        dumped = dump_dir / _dump_name(lfs_path)
        source = pathlib.Path(_staging_source(staging, lfs_path))
        if not dumped.is_file():
            refuse(f"read-back: the image did not return {lfs_path}")
        expected = source.read_bytes()
        actual = dumped.read_bytes()
        if actual != expected:
            refuse(
                f"read-back: {lfs_path} is {len(actual)} B in the image but {len(expected)} B "
                "were written; the two do not match byte for byte"
            )
        total += len(actual)
    return total


def _dump_name(lfs_path: str) -> str:
    return lfs_path.lstrip("/").replace("/", "-")


def _staging_source(staging: pathlib.Path, lfs_path: str) -> str:
    if lfs_path == "/catalog.pica":
        return str(staging / "catalog.pica")
    if lfs_path == "/audio.index":
        return str(staging / "audio.index")
    return str(staging / lfs_path)


# ---- the command ----


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Provision the pica pack, the audio manifest and the audio assets.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--pack", required=True, type=pathlib.Path, help="pica v3 pack")
    parser.add_argument(
        "--manifest", required=True, type=pathlib.Path, help="assets manifest (catalog.assets.json)"
    )
    parser.add_argument(
        "--audio",
        required=True,
        type=pathlib.Path,
        help="directory of <sha256>.<ext> files "
        "(ext per codec: mp3, wav, flac, aac, opus, ogg, m4a)",
    )
    parser.add_argument("--out", required=True, type=pathlib.Path, help="image file or tree root")
    parser.add_argument(
        "--mode",
        choices=("image", "tree"),
        default="image",
        help="littlefs image (default) or a directory tree for an MSC-style copy",
    )
    parser.add_argument(
        "--bytes", type=int, default=0, help="image capacity in bytes (default: derived)"
    )
    parser.add_argument(
        "--page", type=int, default=PAGE_BYTES, help="littlefs page / read+prog size"
    )
    parser.add_argument("--block", type=int, default=BLOCK_BYTES, help="littlefs block size")
    parser.add_argument("--erase", type=int, default=ERASE_BYTES, help="erase unit size")
    parser.add_argument(
        "--expect-pack-bytes", type=int, default=None, help="refuse a pack of another size"
    )
    parser.add_argument("--cc", default="cc", help="host C compiler for the image writer")
    parser.add_argument("--workdir", type=pathlib.Path, default=None, help="scratch directory")
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    assets = load_manifest(args.manifest)
    pack = read_pack(args.pack, args.expect_pack_bytes)
    sources = collect_audio(args.manifest, assets, args.audio)
    index = build_index(assets)
    content = len(pack) + len(index) + sum(asset.size for asset in assets)
    print(
        f"kin_provision: pack {len(pack)} B, manifest {len(index)} B, "
        f"{len(assets)} assets {sum(asset.size for asset in assets)} B, "
        f"{content} B of content"
    )

    out = args.out
    if args.mode == "tree":
        if out.exists():
            shutil.rmtree(out)
        write_tree(out, pack, index, assets, sources)
        total = verify_tree(out, pack, index, assets)
        print(f"kin_provision: tree at {out} verified, {total} B of audio read back")
        return 0

    if args.bytes:
        capacity = args.bytes
    else:
        capacity = image_capacity(content, len(assets) + 2, args.block)
        print(f"kin_provision: image capacity {capacity} B (derived; use --bytes to override)")

    work_dir = args.workdir
    if work_dir is None:
        try:
            work_dir = pathlib.Path(tempfile.mkdtemp(prefix="kin_provision."))
        except OSError as exc:
            refuse(f"cannot create a scratch directory: {exc}")
    else:
        work_dir.mkdir(parents=True, exist_ok=True)
    work_dir = pathlib.Path(work_dir).resolve()
    staging = work_dir / "stage"
    if staging.exists():
        shutil.rmtree(staging)
    write_tree(staging, pack, index, assets, sources)

    out.parent.mkdir(parents=True, exist_ok=True)
    total = write_image(
        out,
        work_dir,
        staging,
        assets,
        capacity,
        args.page,
        args.block,
        args.erase,
        args.cc,
    )
    print(
        f"kin_provision: image at {out} ({out.stat().st_size} B), {total} B read back and "
        f"compared byte for byte"
    )
    print(
        "kin_provision: mount it with the geometry it was written with "
        f"(page {args.page}, block {args.block}, erase {args.erase}) — the eMMC binding "
        "derives exactly that"
    )
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except ProvisionError as exc:
        print(f"kin_provision: REFUSED: {exc}", file=sys.stderr)
        sys.exit(2)
