#!/usr/bin/env python3
"""Single source of truth for the KIN catalog on-disk layout.

The KINCAT magic + 32-byte header / 320-byte fixed record layout was
previously hand-duplicated in:

  * src/kin_catalog_format.h     (KIN_CATALOG_* defines + wire offsets)
  * src/kin_catalog_format.c     (literal byte offsets in the packers)
  * tools/kin_sync.py            (its own CATALOG_MAGIC + struct packing)

The values below are what the device writes to .kin/catalog.bin and what the
desktop tooling reads back — a live protocol with bonded devices and desktop
apps in the field, so nothing here may change without a format bump. The
generated constants block in src/kin_catalog_format.h is emitted from this
module by tools/gen_kdp_tables.py, and tools/kin_sync.py imports these
constants directly. Do not hand-edit a generated artifact or a handwritten
copy of these numbers: change them here and regenerate.

Layout (little-endian throughout):

  header (32 bytes):
    [0..6)   "KINCAT" magic
    [6..8)   u16 version (=1)
    [8..10)  u16 record bytes (=320)
    [10..12) reserved
    [12..16) u32 record count
    [16..20) u32 generation
    [20..32) reserved (zero)

  record (320 bytes):
    [0..4)   u32 id
    [4..8)   u32 duration_ms
    [8..12)  u32 audio_offset
    [12..16) u32 art_offset
    [16..20) u32 art_length
    [20..22) u16 year
    [22..24) u16 track_number
    [24]     u8 art_format
    [25]     u8 flags
    [26..28) reserved
    [28..128)  char path[100]
    [128..192) char title[64]
    [192..256) char artist[64]
    [256..320) char album[64]
"""

from __future__ import annotations

MAGIC = b"KINCAT"
MAGIC_BYTES = len(MAGIC)
VERSION = 1
HEADER_BYTES = 32
RECORD_BYTES = 320
PATH_BYTES = 100
TEXT_BYTES = 64  # matches ID3_TEXT_BYTES in src/id3.h (asserted in the C code)

# --- header field offsets ------------------------------------------------
HDR_VERSION_OFFSET = 6
HDR_RECORD_BYTES_OFFSET = 8
HDR_RECORD_COUNT_OFFSET = 12
HDR_GENERATION_OFFSET = 16

# --- record field offsets ------------------------------------------------
REC_ID_OFFSET = 0
REC_DURATION_MS_OFFSET = 4
REC_AUDIO_OFFSET_OFFSET = 8
REC_ART_OFFSET_OFFSET = 12
REC_ART_LENGTH_OFFSET = 16
REC_YEAR_OFFSET = 20
REC_TRACK_NUMBER_OFFSET = 22
REC_ART_FORMAT_OFFSET = 24
REC_FLAGS_OFFSET = 25
REC_PATH_OFFSET = 28
REC_TITLE_OFFSET = REC_PATH_OFFSET + PATH_BYTES
REC_ARTIST_OFFSET = REC_TITLE_OFFSET + TEXT_BYTES
REC_ALBUM_OFFSET = REC_ARTIST_OFFSET + TEXT_BYTES

# Layout invariants: fire at import so a layout edit cannot silently drift.
assert MAGIC_BYTES == 6, "KINCAT magic must be exactly 6 bytes"
assert HDR_VERSION_OFFSET == MAGIC_BYTES
assert REC_TITLE_OFFSET == 128
assert REC_ARTIST_OFFSET == 192
assert REC_ALBUM_OFFSET == 256
assert REC_ALBUM_OFFSET + TEXT_BYTES == RECORD_BYTES, "record must end at exactly 320 bytes"

_MAGIC_TEXT = MAGIC.decode("ascii")

_C_BEGIN = "/* >>> GENERATED from tools/catalog_format.py — do not edit by hand. */"
_C_END = "/* <<< END GENERATED (tools/catalog_format.py) */"


def emit_c_block() -> str:
    """The GENERATED constants block for src/kin_catalog_format.h.

    Idempotent: regeneration replaces the marker-delimited region in that
    header with exactly this text, producing a zero diff on a clean checkout.
    """
    lines = [
        _C_BEGIN,
        "/*",
        " * The KIN catalog layout constants (magic, header/record sizes, field",
        " * offsets) are generated from tools/catalog_format.py - the single",
        " * source shared by this header, src/kin_catalog_format.c, the desktop",
        " * tooling and tools/kin_sync.py. Regenerate with:",
        " *",
        " *     python3 tools/gen_kdp_tables.py",
        " *",
        " * KINCAT magic + 32-byte header / 320-byte record layout, frozen",
        " * (live on-wire/on-disk protocol; nothing here may change without a",
        " * format bump).",
        " */",
        f'#define KIN_CATALOG_MAGIC "{_MAGIC_TEXT}"',
        f"#define KIN_CATALOG_MAGIC_BYTES {MAGIC_BYTES}U",
        f"#define KIN_CATALOG_VERSION {VERSION}U",
        f"#define KIN_CATALOG_HEADER_BYTES {HEADER_BYTES}U",
        f"#define KIN_CATALOG_RECORD_BYTES {RECORD_BYTES}U",
        f"#define KIN_CATALOG_PATH_BYTES {PATH_BYTES}U",
        f"#define KIN_CATALOG_TEXT_BYTES {TEXT_BYTES}U",
        "",
        "/* Header field offsets (little-endian, zero-based). */",
        *(
            f"#define KIN_CATALOG_HDR_{suffix}_OFFSET {offset}U"
            for suffix, offset in (
                ("VERSION", HDR_VERSION_OFFSET),
                ("RECORD_BYTES", HDR_RECORD_BYTES_OFFSET),
                ("RECORD_COUNT", HDR_RECORD_COUNT_OFFSET),
                ("GENERATION", HDR_GENERATION_OFFSET),
            )
        ),
        "",
        "/* Record field offsets (little-endian, zero-based). */",
        *(
            f"#define KIN_CATALOG_REC_{suffix}_OFFSET {offset}U"
            for suffix, offset in (
                ("ID", REC_ID_OFFSET),
                ("DURATION_MS", REC_DURATION_MS_OFFSET),
                ("AUDIO_OFFSET", REC_AUDIO_OFFSET_OFFSET),
                ("ART_OFFSET", REC_ART_OFFSET_OFFSET),
                ("ART_LENGTH", REC_ART_LENGTH_OFFSET),
                ("YEAR", REC_YEAR_OFFSET),
                ("TRACK_NUMBER", REC_TRACK_NUMBER_OFFSET),
                ("ART_FORMAT", REC_ART_FORMAT_OFFSET),
                ("FLAGS", REC_FLAGS_OFFSET),
                ("PATH", REC_PATH_OFFSET),
                ("TITLE", REC_TITLE_OFFSET),
                ("ARTIST", REC_ARTIST_OFFSET),
                ("ALBUM", REC_ALBUM_OFFSET),
            )
        ),
        _C_END,
    ]
    return "\n".join(lines) + "\n"
