#!/usr/bin/env python3
"""Single source of truth for the KDP v2 opcode + payload-length table.

The frozen wire table of docs/KDP_V2.md section 3.2, previously hand-duplicated
in four places:

  * src/kdp_protocol.h           (firmware enum + kdp_op_payload_length())
  * desktop/kdp_v2_decoder.h     (desktop C port of the same walk)
  * tools/kdp_v2_fixtures.py     (fixture encoder + rasteriser walk)

The fourth (a Swift `KDPOpcode` enum in the iOS client) went with the ios/ tree
in E6 — iOS is not being ported. Every remaining copy is generated from this
module (tools/gen_kdp_tables.py), and tools/kdp_v2_fixtures.py imports the OP_*
constants and the length walk directly. Do not hand-edit a generated artifact:
edit this file and run

    python3 tools/gen_kdp_tables.py

The layout comments are used verbatim in the generated C enum; keep them short
enough to fit the aligned comment column of the generated header.
"""

from __future__ import annotations

# ---------------------------------------------------------------------------
# Wire-format version. docs/KDP_V2.md section 1; src/kdp_protocol.h defines
# KDP_VERSION / KDP_CHUNK_HEADER_SIZE as the firmware copies. The v2 bump
# (6-byte chunk header, version/reserved bytes) was the breaking change that
# stranded the iOS client on v1 while firmware and desktop shipped v2 — the
# transport constants are single-sourced here so that cannot happen again.
# ---------------------------------------------------------------------------
PROTOCOL_VERSION = 2
CHUNK_HEADER_SIZE = 6

# ---------------------------------------------------------------------------
# Opcode byte values (frozen by docs/KDP_V2.md section 3.2, "never add to the
# core, never change a length, never reuse a retired opcode").
# ---------------------------------------------------------------------------
OP_END_FRAME = 0x00
OP_CLEAR = 0x01
OP_RECT = 0x02
OP_RECT_ROUND = 0x03
OP_CIRCLE = 0x04
OP_LINE = 0x05
OP_TEXT = 0x06
OP_BLIT = 0x07
OP_TRIANGLE = 0x08
OP_GRADIENT_LINEAR = 0x09
OP_GRADIENT_RADIAL = 0x0A
OP_CLIP = 0x40
OP_CLIP_RESET = 0x41
OP_BLEND_MODE = 0x42
OP_TRANSFORM = 0x43
OP_TRANSFORM_RESET = 0x44
OP_RES_DECLARE = 0x80
OP_RES_CHUNK = 0x81
OP_RES_COMMIT = 0x82
OP_RES_EVICT = 0x83
OP_FONT_FACE = 0x84

# Extension range (0xC0-0xFF): carried payloads are length-prefixed, so any
# decoder can step over an op it does not know.
EXTENSION_FIRST = 0xC0

# ---------------------------------------------------------------------------
# Variable-length rules.
#
# A core op either has a FIXED payload length (an int in the table below) or
# one of these tags, resolved by _LEN_RULES to (minimum payload bytes needed,
# length function). The minimum is always the offset of the length byte(s)
# plus one, matching the "available too small -> length undeterminable"
# contract of kdp_op_payload_length().
# ---------------------------------------------------------------------------
LEN_TEXT = "TEXT"
LEN_GRADIENT_LINEAR = "GRADIENT_LINEAR"
LEN_GRADIENT_RADIAL = "GRADIENT_RADIAL"
LEN_RES_CHUNK = "RES_CHUNK"
LEN_FONT_FACE = "FONT_FACE"


def _text_length(payload):  # n at payload offset 8.
    return 9 + payload[8]


def _gradient_linear_length(payload):  # n at payload offset 8, stops follow.
    return 10 + 3 * payload[8]


def _gradient_radial_length(payload):  # n at payload offset 6, stops follow.
    return 8 + 3 * payload[6]


def _res_chunk_length(payload):  # n (u16 LE) at payload offsets 6..7.
    return 8 + (payload[6] | (payload[7] << 8))


def _font_face_length(payload):  # n at payload offset 5, family follows.
    return 6 + payload[5]


_LEN_RULES = {
    LEN_TEXT: (9, _text_length),
    LEN_GRADIENT_LINEAR: (9, _gradient_linear_length),
    LEN_GRADIENT_RADIAL: (7, _gradient_radial_length),
    LEN_RES_CHUNK: (8, _res_chunk_length),
    LEN_FONT_FACE: (6, _font_face_length),
}

# ---------------------------------------------------------------------------
# The table.
#
# Rows are (name, opcode, payload_length, layout_comment). payload_length is
# an int for fixed-length ops or one of the LEN_* tags for variable-length
# ops; layout_comment is the payload-layout prose used in the generated C
# enum ("-" means no payload).
# ---------------------------------------------------------------------------
CORE_OPS = (
    ("END_FRAME", OP_END_FRAME, 2, "u16 crc16 of the frame payload (excl. header)"),
    ("CLEAR", OP_CLEAR, 2, "u16 colour"),
    ("RECT", OP_RECT, 10, "i16 x, y, u16 w, h, colour"),
    ("RECT_ROUND", OP_RECT_ROUND, 11, "as RECT + u8 r"),
    ("CIRCLE", OP_CIRCLE, 8, "i16 cx, cy, u16 r, colour"),
    ("LINE", OP_LINE, 11, "i16 x0,y0,x1,y1, u8 width, u16 colour"),
    ("TEXT", OP_TEXT, LEN_TEXT, "i16 x, y, u8 font/size, u16 colour, u8 n, u8[n] utf8"),
    ("BLIT", OP_BLIT, 11, "i16 x, y, u16 w, h, res, u8 alpha"),
    ("TRIANGLE", OP_TRIANGLE, 14, "i16 x0,y0,x1,y1,x2,y2, u16 colour"),
    (
        "GRADIENT_LINEAR",
        OP_GRADIENT_LINEAR,
        LEN_GRADIENT_LINEAR,
        "i16 x0,y0,x1,y1, u8 n, reserved, stops x n",
    ),
    (
        "GRADIENT_RADIAL",
        OP_GRADIENT_RADIAL,
        LEN_GRADIENT_RADIAL,
        "i16 cx, cy, u16 r, u8 n, reserved, stops x n",
    ),
    ("CLIP", OP_CLIP, 8, "i16 x, y, u16 w, h"),
    ("CLIP_RESET", OP_CLIP_RESET, 0, "-"),
    ("BLEND_MODE", OP_BLEND_MODE, 1, "u8 mode (0 = SRC, 1 = SRC_OVER, 2 = SRC_IN)"),
    ("TRANSFORM", OP_TRANSFORM, 36, "3x3 16.16 matrix (9 x s32 LE, row-major)"),
    ("TRANSFORM_RESET", OP_TRANSFORM_RESET, 0, "-"),
    ("RES_DECLARE", OP_RES_DECLARE, 13, "u16 res, u8 kind/lod, u16 w, h, u8 fmt, u32 bytes"),
    ("RES_CHUNK", OP_RES_CHUNK, LEN_RES_CHUNK, "u16 res, u32 offset, u16 n, u8[n] data"),
    ("RES_COMMIT", OP_RES_COMMIT, 6, "u16 res, u32 crc32"),
    ("RES_EVICT", OP_RES_EVICT, 2, "u16 res"),
    (
        "FONT_FACE",
        OP_FONT_FACE,
        LEN_FONT_FACE,
        "u8 font/flags, u16 weight, u8 fallback, u8 n, char[n]",
    ),
)

# Extension ops pinned by the firmware (KDP_V2.md sections 3.4/3.5). They are
# invisible to the length walk (read blind via their u8 length byte) but are
# named here so the generated enums are complete.
EXTENSION_OPS = (
    ("INPUT_DESC", 0xC0, "u8 encoders, buttons, flags, u16 encoder_resolution"),
    ("INPUT_STATE", 0xC1, "u8 enc, i16 position, u8 pressed_mask, last_btn_seq"),
)

# C enum / Swift case names are derived from the row name.
C_ENUM_PREFIX = "KDP_OP_"
C_EXTENSION_FIRST_NAME = "EXTENSION_FIRST"


# ---------------------------------------------------------------------------
# The length walk.
# ---------------------------------------------------------------------------
def payload_length(opcode: int, payload: bytes | bytearray) -> tuple[int, bool]:
    """Payload length of a core opcode given the bytes that follow it.

    Byte-identical twin of src/kdp_protocol.h kdp_op_payload_length():
    returns (length, True) on success, or (0, False) when the opcode is
    unknown, or when `payload` does not carry enough bytes to determine the
    length of a variable-length op. Extension opcodes (>= EXTENSION_FIRST)
    report the explicit u8 length byte plus itself (1 + payload[0]).
    """
    if opcode >= EXTENSION_FIRST:
        if len(payload) < 1:
            return (0, False)
        return (payload[0] + 1, True)
    for _name, value, length, _layout in CORE_OPS:
        if opcode != value:
            continue
        if isinstance(length, int):
            return (length, True)
        needed, length_fn = _LEN_RULES[length]
        if len(payload) < needed:
            return (0, False)
        return (length_fn(payload), True)
    return (0, False)


def op_name(opcode: int) -> str | None:
    """Canonical op name (e.g. "RECT_ROUND") or None for unknown opcodes."""
    for name, value, _length, _layout in CORE_OPS:
        if opcode == value:
            return name
    for name, value, _layout in EXTENSION_OPS:
        if opcode == value:
            return name
    return None
