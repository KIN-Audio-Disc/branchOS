#!/usr/bin/env python3
"""Regenerate the KDP v2 conformance fixture corpus (tests/fixtures/kdp_v2/).

KDP v2 (docs/KDP_V2.md) is the wire half of Gyrfalcon (docs/GYRFALCON.md): a
stateful-but-recoverable GPU instruction stream. The parity bar is identical
pixels on 240x240 @ 30 Hz across the device software rasteriser, the NemaP GPU
backend, the desktop decoder and (later) iOS. These fixtures are the ground
truth every consumer is verified against, so this generator is deliberately
freestanding: it does NOT import src/kdp_encoder.c / src/kdp_protocol.h (the
v2 device encoder may not be landed yet). It emits the exact wire bytes per
docs/KDP_V2.md sections 3.1 (6-byte transport header) and 3.2 (opcodes), and
renders the golden PPM outputs with the fixed-point semantics the spec
describes (Gyrfalcon section 4: integer midpoint circles/rounded-rects,
integer Bresenham lines, 16.16 edge functions for triangles, 16.16 stop
stepping for gradients, no anti-aliasing).

Run from the repo root:

    python3 tools/kdp_v2_fixtures.py

Output (all under tests/fixtures/kdp_v2/):
  <fixture>.bin            wire chunks, container-framed (see README)
  golden/<fixture>_f<n>.ppm  expected pixels of frame n (P6, 240x240, maxval 255)

Everything is stdlib-only and deterministic: running it twice produces
byte-identical trees.
"""

import math
import pathlib
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
OUT = ROOT / "tests" / "fixtures" / "kdp_v2"
GOLDEN = OUT / "golden"

CANVAS_W = 240
CANVAS_H = 240

# Wire constants (docs/KDP_V2.md sections 3.1 / 3.2).
VERSION = 2
FLAG_FINAL = 0x01
FLAG_CHECKPOINT = 0x02
FLAG_RESYNC = 0x04
KDP_CHECKPOINT_DEPTH = 8  # spec default (section 3.1 / 3.6)
CHUNK_CAPACITY = 240  # post-MTU-negotiation payload capacity (v1 convention)
ATLAS_CELL_W = 5  # fixture baked-glyph convention (README section 5)
ATLAS_CELL_H = 7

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

RES_KIND_IMAGE = 0
RES_KIND_GLYPH_ATLAS = 1
RES_FMT_RGB565 = 0
RES_FMT_RGB565A = 1

BLEND_SRC = 0
BLEND_SRC_OVER = 1
BLEND_SRC_IN = 2

FONT_FLAG_HAS_ATLAS = 0x04
FONT_FALLBACK_SYSTEM = 0xFF


# ---------------------------------------------------------------------------
# CRC-16/ARC (a.k.a. CRC-16/IBM): poly 0x8005, reflected 0xA001, init 0x0000,
# no final XOR, no reflection of the input beyond the LSB-first loop.
#
# Decision record (docs/KDP_V2.md section 3.2 says only "CRC-16", no variant):
# the repo's existing checksums (kdp_resource_sender_crc32,
# bond_store_format.c) are the IEEE-802.3 reflected family, so the 16-bit
# companion is the same reflected family: CRC-16/ARC. Check value for the
# ASCII string "123456789" is 0xBB3D. The device encoder MUST use this exact
# variant; the conformance test verifies the check value, so any port that
# disagrees fails immediately.
# ---------------------------------------------------------------------------
def crc16_arc(data: bytes) -> int:
    crc = 0x0000
    for byte in data:
        crc ^= byte
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc & 0xFFFF


def crc32_ieee(data: bytes) -> int:
    crc = 0xFFFFFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xEDB88320
            else:
                crc >>= 1
    return crc ^ 0xFFFFFFFF


# ---------------------------------------------------------------------------
# Opcode encoders. Every payload length below is frozen in docs/KDP_V2.md
# section 3.2; the C test re-derives them from its own copy of the table.
# ---------------------------------------------------------------------------
def op_clear(colour: int) -> bytes:
    return bytes([OP_CLEAR]) + struct.pack("<H", colour)


def op_rect(x: int, y: int, w: int, h: int, colour: int) -> bytes:
    return bytes([OP_RECT]) + struct.pack("<hhHHH", x, y, w, h, colour)


def op_rect_round(x: int, y: int, w: int, h: int, colour: int, r: int) -> bytes:
    return bytes([OP_RECT_ROUND]) + struct.pack("<hhHHHB", x, y, w, h, colour, r)


def op_circle(cx: int, cy: int, r: int, colour: int) -> bytes:
    return bytes([OP_CIRCLE]) + struct.pack("<hhHH", cx, cy, r, colour)


def op_line(x0: int, y0: int, x1: int, y1: int, width: int, colour: int) -> bytes:
    return bytes([OP_LINE]) + struct.pack("<hhhhBH", x0, y0, x1, y1, width, colour)


def op_text(x: int, y: int, font: int, size: int, colour: int, text: str) -> bytes:
    payload = text.encode("utf-8")
    return (
        bytes([OP_TEXT]) + struct.pack("<hhBBHB", x, y, font, size, colour, len(payload)) + payload
    )


def op_blit(x: int, y: int, w: int, h: int, res: int, alpha: int) -> bytes:
    return bytes([OP_BLIT]) + struct.pack("<hhHHHB", x, y, w, h, res, alpha)


def op_triangle(x0: int, y0: int, x1: int, y1: int, x2: int, y2: int, colour: int) -> bytes:
    return bytes([OP_TRIANGLE]) + struct.pack("<hhhhhhH", x0, y0, x1, y1, x2, y2, colour)


def _stops_bytes(stops):
    out = bytearray()
    for pos, colour in stops:
        out += bytes([pos]) + struct.pack("<H", colour)
    return bytes(out)


def op_gradient_linear(x0: int, y0: int, x1: int, y1: int, stops) -> bytes:
    """Linear gradient: i16 x0,y0,x1,y1, u8 n, u8 reserved, stops (u8 pos,
    u16 colour) x n -> payload 10 + 3n. n sits at payload offset 8.

    Decision record: the frozen length table says 10+3n while the field list
    "i16 x0,y0,x1,y1 . u8 n . stops" sums to 9+3n. The +1 is a reserved byte
    (zero on the wire) so the table, the offsets and the sum agree; any
    decoder must skip 10+3n bytes per op.
    """
    return (
        bytes([OP_GRADIENT_LINEAR])
        + struct.pack("<hhhh", x0, y0, x1, y1)
        + bytes([len(stops), 0])
        + _stops_bytes(stops)
    )


def op_gradient_radial(cx: int, cy: int, r: int, stops) -> bytes:
    """Radial gradient: i16 cx,cy, u16 r, u8 n, u8 reserved, stops x n ->
    payload 8 + 3n. n sits at payload offset 6. Same reserved-byte decision
    as GRADIENT_LINEAR."""
    return (
        bytes([OP_GRADIENT_RADIAL])
        + struct.pack("<hhH", cx, cy, r)
        + bytes([len(stops), 0])
        + _stops_bytes(stops)
    )


def op_clip(x: int, y: int, w: int, h: int) -> bytes:
    return bytes([OP_CLIP]) + struct.pack("<hhHH", x, y, w, h)


def op_clip_reset() -> bytes:
    return bytes([OP_CLIP_RESET])


def op_blend_mode(mode: int) -> bytes:
    return bytes([OP_BLEND_MODE, mode])


def op_transform(matrix) -> bytes:
    """3x3 16.16 fixed matrix, 36 bytes = 9 signed 32-bit values (18 x i16)
    in row-major order m00 m01 m02 m10 m11 m12 m20 m21 m22. Each value is
    serialised little-endian (low word first)."""
    out = bytearray([OP_TRANSFORM])
    for value in matrix:
        out += struct.pack("<i", value)
    return bytes(out)


def op_transform_reset() -> bytes:
    return bytes([OP_TRANSFORM_RESET])


def op_res_declare(res: int, kind: int, lod: int, w: int, h: int, fmt: int, byte_len: int) -> bytes:
    return bytes([OP_RES_DECLARE]) + struct.pack("<HBBHHBI", res, kind, lod, w, h, fmt, byte_len)


def op_res_chunk(res: int, offset: int, data: bytes) -> bytes:
    return bytes([OP_RES_CHUNK]) + struct.pack("<HIH", res, offset, len(data)) + data


def op_res_commit(res: int, crc32: int) -> bytes:
    return bytes([OP_RES_COMMIT]) + struct.pack("<HI", res, crc32)


def op_res_evict(res: int) -> bytes:
    return bytes([OP_RES_EVICT]) + struct.pack("<H", res)


def op_font_face(font: int, flags: int, weight: int, fallback: int, family: str) -> bytes:
    payload = family.encode("utf-8")
    return (
        bytes([OP_FONT_FACE])
        + bytes([font, flags])
        + struct.pack("<H", weight)
        + bytes([fallback, len(payload)])
        + payload
    )


def end_frame(ops_without_end: bytes) -> bytes:
    """END_FRAME carries CRC-16/ARC of the frame payload EXCLUDING the
    END_FRAME op itself (everything before the 0x00 opcode byte)."""
    crc = crc16_arc(ops_without_end)
    return bytes([OP_END_FRAME]) + struct.pack("<H", crc)


# ---------------------------------------------------------------------------
# Transport framing (docs/KDP_V2.md section 3.1): a 6-byte header per chunk.
# ---------------------------------------------------------------------------
def chunk(seq: int, index: int, count: int, frame_flags: int, payload: bytes) -> bytes:
    flags = frame_flags
    if index == count - 1:
        flags |= FLAG_FINAL
    header = struct.pack("<BBBBBB", VERSION, seq, index, count, flags, 0)
    return header + payload


def split_frame(seq: int, payload: bytes, frame_flags: int = 0) -> list:
    """Chunk a complete frame payload (ops incl. END_FRAME) at
    CHUNK_CAPACITY. Frame-level flags (CHECKPOINT/RESYNC) ride every chunk;
    FINAL is set on the last chunk only."""
    count = max(1, (len(payload) + CHUNK_CAPACITY - 1) // CHUNK_CAPACITY)
    chunks = []
    for i in range(count):
        part = payload[i * CHUNK_CAPACITY : (i + 1) * CHUNK_CAPACITY]
        chunks.append(chunk(seq, i, count, frame_flags, part))
    return chunks


def build_frame(seq: int, ops: list, frame_flags: int = 0) -> list:
    """ops: list of op byte strings, the last of which is END_FRAME."""
    return split_frame(seq, b"".join(ops), frame_flags)


def container(chunks: list) -> bytes:
    """Fixture container format (test container, not the wire): each record is
    u16 LE total chunk length (6-byte header + payload), then the chunk bytes
    exactly as shipped over BLE. Chunks are concatenated in arrival order."""
    out = bytearray()
    for c in chunks:
        out += struct.pack("<H", len(c))
        out += c
    return bytes(out)


# ---------------------------------------------------------------------------
# The reference software rasteriser (Gyrfalcon section 4 semantics).
#
# Canvas is 240x240 RGB565. Colour conversion to PPM is 5/6/5 -> 8/8/8 via
# bit replication (the standard RGB565->RGB888 expansion):
#   r8 = (r5 << 3) | (r5 >> 2);  g8 = (g6 << 2) | (g6 >> 4);  b8 = (b5 << 3) | (b5 >> 2)
#
# Fill / clip / blend rules (all pinned so every consumer reproduces the
# golden bytes):
#   * CLEAR fills the whole canvas regardless of clip.
#   * Clip is device-space (never transformed) and bounds every draw op.
#   * Blend mode defaults to SRC (0). SRC writes src ignoring alpha. SRC_OVER
#     (1) and SRC_IN (2, opaque canvas: no destination alpha) use the v1
#     device formula dst = (src*a + dst*(255-a)) / 255 per RGB565 channel,
#     truncating, matching src/kdp_images.c blend_rgb565(). Fixtures that
#     rely on per-pixel alpha set BLEND_MODE=SRC_OVER explicitly.
#   * Opaque primitives composite with alpha = 255 (replace under every mode).
#   * No anti-aliasing in v2.0.
# ---------------------------------------------------------------------------
IDENTITY = (1 << 16, 0, 0, 0, 1 << 16, 0, 0, 0, 1 << 16)


def rgb565(r5, g6, b5):
    return ((r5 & 31) << 11) | ((g6 & 63) << 5) | (b5 & 31)


def rgb565_to_rgb888(colour: int):
    r5 = (colour >> 11) & 31
    g6 = (colour >> 5) & 63
    b5 = colour & 31
    return ((r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2))


def blend_rgb565(src: int, dst: int, alpha: int) -> int:
    """Truncating channel-wise blend in RGB565 space, identical to the v1
    device (src/kdp_images.c blend_rgb565)."""
    inv = 255 - alpha
    sr = (src >> 11) & 31
    sg = (src >> 5) & 63
    sb = src & 31
    dr = (dst >> 11) & 31
    dg = (dst >> 5) & 63
    db = dst & 31
    r = (sr * alpha + dr * inv) // 255
    g = (sg * alpha + dg * inv) // 255
    b = (sb * alpha + db * inv) // 255
    return (r << 11) | (g << 5) | b


def _interp_channel(ca: int, cb: int, maxv: int, frac16: int) -> int:
    delta = cb - ca
    v = ca * 65536 + delta * frac16
    v = (v + 32768) >> 16  # round-half-up in 16.16
    if v < 0:
        v = 0
    elif v > maxv:
        v = maxv
    return v


def stop_colour(stops, value: int) -> int:
    """Interpolate a 0..255 gradient position across (pos, colour) stops.
    Stops are sorted ascending; value is clamped to [first, last]."""
    if value <= stops[0][0]:
        return stops[0][1]
    if value >= stops[-1][0]:
        return stops[-1][1]
    for i in range(len(stops) - 1):
        p0, c0 = stops[i]
        p1, c1 = stops[i + 1]
        if p0 <= value <= p1:
            if p1 == p0:
                return c0
            frac16 = ((value - p0) << 16) // (p1 - p0)
            r = _interp_channel((c0 >> 11) & 31, (c1 >> 11) & 31, 31, frac16)
            g = _interp_channel((c0 >> 5) & 63, (c1 >> 5) & 63, 63, frac16)
            b = _interp_channel(c0 & 31, c1 & 31, 31, frac16)
            return (r << 11) | (g << 5) | b
    return stops[-1][1]


class Rasteriser:
    def __init__(self, resources):
        self.px = [[0] * CANVAS_W for _ in range(CANVAS_H)]
        self.resources = resources  # {res: {kind, w, h, fmt, data}} committed resources
        self.clip = (0, 0, CANVAS_W, CANVAS_H)
        self.blend = BLEND_SRC
        self.m = IDENTITY

    # ---- state -----------------------------------------------------------
    def reset_frame_state(self):
        self.clip = (0, 0, CANVAS_W, CANVAS_H)
        self.blend = BLEND_SRC
        self.m = IDENTITY

    def xf(self, x: int, y: int):
        """Map a device coordinate through the 16.16 transform, round-half-up.
        Affine: m20=m21=0, m22=65536."""
        m = self.m
        fx = m[0] * x + m[1] * y + m[2]
        fy = m[3] * x + m[4] * y + m[5]
        return (fx + (1 << 15)) >> 16, (fy + (1 << 15)) >> 16

    def scale(self):
        return ((self.m[0] + (1 << 15)) >> 16, (self.m[4] + (1 << 15)) >> 16)

    def in_canvas(self, x, y):
        return 0 <= x < CANVAS_W and 0 <= y < CANVAS_H

    def in_clip(self, x, y):
        cx, cy, cw, ch = self.clip
        return cx <= x < cx + cw and cy <= y < cy + ch

    def put(self, x, y, colour, alpha=255):
        if not (self.in_canvas(x, y) and self.in_clip(x, y)):
            return
        if self.blend == BLEND_SRC:
            self.px[y][x] = colour
            return
        # SRC_OVER / SRC_IN: alpha compositing (opaque canvas, SRC_IN == SRC_OVER).
        if alpha <= 0:
            return
        if alpha >= 255:
            self.px[y][x] = colour
            return
        self.px[y][x] = blend_rgb565(colour, self.px[y][x], alpha)

    # ---- ops -------------------------------------------------------------
    def clear(self, colour):
        for y in range(CANVAS_H):
            for x in range(CANVAS_W):
                self.px[y][x] = colour

    def rect(self, x, y, w, h, colour):
        x0, y0 = self.xf(x, y)
        x1, y1 = self.xf(x + w, y + h)
        if x1 < x0:
            x0, x1 = x1, x0
        if y1 < y0:
            y0, y1 = y1, y0
        for py in range(y0, y1):
            for px in range(x0, x1):
                self.put(px, py, colour)

    def rect_round(self, x, y, w, h, colour, r):
        x0, y0 = self.xf(x, y)
        x1, y1 = self.xf(x + w, y + h)
        sx, sy = self.scale()
        if x1 < x0:
            x0, x1 = x1, x0
        if y1 < y0:
            y0, y1 = y1, y0
        # Radius scales with the transform; goldens use uniform scale.
        r = (r * sx) if sx == sy else r
        if r < 0:
            r = 0
        # Corner arc centres (integer pixel coordinates).
        cx0, cy0 = x0 + r, y0 + r
        cx1, cy1 = x1 - 1 - r, y1 - 1 - r

        def in_corner(px, py):
            # Pixels in a corner zone must also lie inside that corner's arc.
            if px < cx0 and py < cy0:
                return _in_arc(px, py, cx0, cy0, r)
            if px > cx1 and py < cy0:
                return _in_arc(px, py, cx1, cy0, r)
            if px < cx0 and py > cy1:
                return _in_arc(px, py, cx0, cy1, r)
            if px > cx1 and py > cy1:
                return _in_arc(px, py, cx1, cy1, r)
            return True

        for py in range(y0, y1):
            for px in range(x0, x1):
                if in_corner(px, py):
                    self.put(px, py, colour)

    def circle(self, cx, cy, r, colour):
        cx, cy = self.xf(cx, cy)
        sx, sy = self.scale()
        # Goldens exercise circles under translation + uniform scale only;
        # the radius scales by the integer scale factor.
        if sx == sy:
            r = r * sx
        if r < 0:
            r = 0
        for py in range(cy - r, cy + r + 1):
            for px in range(cx - r, cx + r + 1):
                if _in_arc(px, py, cx, cy, r):
                    self.put(px, py, colour)

    def line(self, x0, y0, x1, y1, width, colour):
        x0, y0 = self.xf(x0, y0)
        x1, y1 = self.xf(x1, y1)
        dx, dy = x1 - x0, y1 - y0
        g = math.gcd(abs(dx), abs(dy))
        if g == 0:
            # Zero-length line: a single pixel.
            self.put(x0, y0, colour)
            return
        # Perpendicular integer unit step.
        pxs, pys = -dy // g, dx // g
        if width < 1:
            width = 1
        for k in range(-((width - 1) // 2), (width // 2) + 1):
            for px, py in _bresenham(x0 + k * pxs, y0 + k * pys, x1 + k * pxs, y1 + k * pys):
                self.put(px, py, colour)

    def triangle(self, x0, y0, x1, y1, x2, y2, colour):
        x0, y0 = self.xf(x0, y0)
        x1, y1 = self.xf(x1, y1)
        x2, y2 = self.xf(x2, y2)
        area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0)
        if area == 0:
            return  # degenerate: draws nothing
        if area < 0:
            x0, y0, x1, y1, x2, y2 = x0, y0, x2, y2, x1, y1
            area = -area
        minx = max(0, min(x0, x1, x2))
        maxx = min(CANVAS_W - 1, max(x0, x1, x2))
        miny = max(0, min(y0, y1, y2))
        maxy = min(CANVAS_H - 1, max(y0, y1, y2))
        for py in range(miny, maxy + 1):
            for px in range(minx, maxx + 1):
                # Doubled pixel center: P*2 = (2px+1, 2py+1). Sign of the
                # edge function is preserved by the doubling.
                e0 = (x1 - x0) * (2 * py + 1 - 2 * y0) - (y1 - y0) * (2 * px + 1 - 2 * x0)
                e1 = (x2 - x1) * (2 * py + 1 - 2 * y1) - (y2 - y1) * (2 * px + 1 - 2 * x1)
                e2 = (x0 - x2) * (2 * py + 1 - 2 * y2) - (y0 - y2) * (2 * px + 1 - 2 * x2)
                if e0 >= 0 and e1 >= 0 and e2 >= 0:
                    self.put(px, py, colour)

    def gradient_linear(self, x0, y0, x1, y1, stops):
        x0, y0 = self.xf(x0, y0)
        x1, y1 = self.xf(x1, y1)
        vx, vy = x1 - x0, y1 - y0
        den = vx * vx + vy * vy
        for py in range(CANVAS_H):
            for px in range(CANVAS_W):
                if not self.in_clip(px, py):
                    continue
                if den == 0:
                    value = 255
                else:
                    num = (px - x0) * vx + (py - y0) * vy
                    if num < 0:
                        value = 0
                    elif num > den:
                        value = 255
                    else:
                        value = (num * 255) // den
                self.put(px, py, stop_colour(stops, value))

    def gradient_radial(self, cx, cy, r, stops):
        cx, cy = self.xf(cx, cy)
        if r < 0:
            r = 0
        r2 = (2 * r) * (2 * r)
        for py in range(CANVAS_H):
            for px in range(CANVAS_W):
                if not self.in_clip(px, py):
                    continue
                dx2 = 2 * px + 1 - 2 * cx
                dy2 = 2 * py + 1 - 2 * cy
                d2 = dx2 * dx2 + dy2 * dy2
                if r == 0 or d2 >= r2:
                    value = 255
                else:
                    value = math.isqrt((d2 * 65025) // r2)
                self.put(px, py, stop_colour(stops, value))

    def text(self, x, y, font, size, colour, text):
        res = self.resources.get(font)
        if res is None or res["kind"] != RES_KIND_GLYPH_ATLAS:
            return  # no committed atlas: falls back to a system face (no golden pixels)
        sx, sy = self.scale()
        gx, gy = self.xf(x, y)
        gw, gh = ATLAS_CELL_W * sx, ATLAS_CELL_H * sy
        for ci, ch in enumerate(text):
            cell = _glyph_cell(res, ch)
            ox = gx + ci * (ATLAS_CELL_W + 1) * sx
            oy = gy
            for py in range(gh):
                for px in range(gw):
                    dx = px // sx if sx else 0
                    dy = py // sy if sy else 0
                    if dx >= ATLAS_CELL_W or dy >= ATLAS_CELL_H:
                        continue
                    a = cell[dy][dx]
                    if a <= 0:
                        continue
                    self.put(ox + px, oy + py, colour, a)

    def blit(self, x, y, w, h, res, alpha):
        image = self.resources.get(res)
        if image is None or image["kind"] != RES_KIND_IMAGE:
            return  # missing/uncommitted resource draws nothing (v1 rule)
        x0, y0 = self.xf(x, y)
        x1, y1 = self.xf(x + w, y + h)
        dw = x1 - x0
        dh = y1 - y0
        if dw <= 0 or dh <= 0:
            return
        sw, sh = image["w"], image["h"]
        data = image["data"]
        for py in range(max(0, y0), min(CANVAS_H, y1)):
            sy = ((py - y0) * sh) // dh
            if sy >= sh:
                continue
            for px in range(max(0, x0), min(CANVAS_W, x1)):
                sx = ((px - x0) * sw) // dw
                if sx >= sw:
                    continue
                idx = sy * sw + sx
                src_pixel = data[idx * 2] | (data[idx * 2 + 1] << 8)
                if image["fmt"] == RES_FMT_RGB565A:
                    plane = data[sw * sh * 2 + idx]
                    effective = (plane * alpha) // 255
                else:
                    effective = alpha
                if effective <= 0:
                    continue
                self.put(px, py, src_pixel, effective)

    # ---- frame dispatch --------------------------------------------------
    def render_frame(self, payload: bytes):
        """Render one complete frame payload (ops incl. END_FRAME). Resources
        persist across frames; clip/blend/transform reset at frame start."""
        self.reset_frame_state()
        offset = 0
        while offset < len(payload):
            opcode = payload[offset]
            length, ok = kdp_v2_op_length(opcode, payload, offset + 1, len(payload))
            if not ok or offset + 1 + length > len(payload):
                raise ValueError(f"malformed frame at offset {offset}")
            body = payload[offset + 1 : offset + 1 + length]
            self._run_op(opcode, body)
            offset += 1 + length

    def _run_op(self, opcode, p):
        if opcode == OP_CLEAR:
            self.clear(p[0] | (p[1] << 8))
        elif opcode == OP_RECT:
            self.rect(
                _s16(p, 0),
                _s16(p, 2),
                p[4] | (p[5] << 8),
                p[6] | (p[7] << 8),
                p[8] | (p[9] << 8),
            )
        elif opcode == OP_RECT_ROUND:
            self.rect_round(
                _s16(p, 0),
                _s16(p, 2),
                p[4] | (p[5] << 8),
                p[6] | (p[7] << 8),
                p[8] | (p[9] << 8),
                p[10],
            )
        elif opcode == OP_CIRCLE:
            self.circle(_s16(p, 0), _s16(p, 2), p[4] | (p[5] << 8), p[6] | (p[7] << 8))
        elif opcode == OP_LINE:
            self.line(_s16(p, 0), _s16(p, 2), _s16(p, 4), _s16(p, 6), p[8], p[9] | (p[10] << 8))
        elif opcode == OP_TEXT:
            n = p[8]
            self.text(
                _s16(p, 0),
                _s16(p, 2),
                p[4],
                p[5],
                p[6] | (p[7] << 8),
                p[9 : 9 + n].decode("utf-8"),
            )
        elif opcode == OP_BLIT:
            self.blit(
                _s16(p, 0),
                _s16(p, 2),
                p[4] | (p[5] << 8),
                p[6] | (p[7] << 8),
                p[8] | (p[9] << 8),
                p[10],
            )
        elif opcode == OP_TRIANGLE:
            self.triangle(
                _s16(p, 0),
                _s16(p, 2),
                _s16(p, 4),
                _s16(p, 6),
                _s16(p, 8),
                _s16(p, 10),
                p[12] | (p[13] << 8),
            )
        elif opcode == OP_GRADIENT_LINEAR:
            n = p[8]
            stops = _parse_stops(p, 10, n)
            self.gradient_linear(_s16(p, 0), _s16(p, 2), _s16(p, 4), _s16(p, 6), stops)
        elif opcode == OP_GRADIENT_RADIAL:
            n = p[6]
            stops = _parse_stops(p, 8, n)
            self.gradient_radial(_s16(p, 0), _s16(p, 2), p[4] | (p[5] << 8), stops)
        elif opcode == OP_CLIP:
            self.clip = (_s16(p, 0), _s16(p, 2), p[4] | (p[5] << 8), p[6] | (p[7] << 8))
        elif opcode == OP_CLIP_RESET:
            self.clip = (0, 0, CANVAS_W, CANVAS_H)
        elif opcode == OP_BLEND_MODE:
            self.blend = p[0]
        elif opcode == OP_TRANSFORM:
            vals = []
            for i in range(9):
                v = p[i * 4] | (p[i * 4 + 1] << 8) | (p[i * 4 + 2] << 16) | (p[i * 4 + 3] << 24)
                if v >= 1 << 31:
                    v -= 1 << 32
                vals.append(v)
            self.m = tuple(vals)
        elif opcode == OP_TRANSFORM_RESET:
            self.m = IDENTITY
        elif opcode == OP_RES_DECLARE:
            pass  # declaration alone does not make a resource renderable
        elif opcode == OP_RES_CHUNK:
            pass  # data accumulates; commit is the barrier
        elif opcode == OP_RES_COMMIT:
            pass
        elif opcode == OP_RES_EVICT:
            pass
        elif opcode == OP_FONT_FACE:
            pass
        elif opcode == OP_END_FRAME:
            pass
        else:
            raise ValueError(f"unhandled opcode 0x{opcode:02x} in golden rasteriser")


def _in_arc(px, py, cx, cy, r):
    """Pixel center (2px+1, 2py+1) inside the circle (cx, cy, r)."""
    dx2 = 2 * px + 1 - 2 * cx
    dy2 = 2 * py + 1 - 2 * cy
    return dx2 * dx2 + dy2 * dy2 <= 4 * r * r


def _bresenham(x0, y0, x1, y1):
    pts = []
    dx = abs(x1 - x0)
    sx = 1 if x0 < x1 else -1
    dy = -abs(y1 - y0)
    sy = 1 if y0 < y1 else -1
    err = dx + dy
    x, y = x0, y0
    while True:
        pts.append((x, y))
        if x == x1 and y == y1:
            break
        e2 = 2 * err
        if e2 >= dy:
            err += dy
            x += sx
        if e2 <= dx:
            err += dx
            y += sy
    return pts


def _s16(p, off):
    v = p[off] | (p[off + 1] << 8)
    return v - 65536 if v >= 32768 else v


def _parse_stops(p, off, n):
    stops = []
    for i in range(n):
        pos = p[off + i * 3]
        colour = p[off + i * 3 + 1] | (p[off + i * 3 + 2] << 8)
        stops.append((pos, colour))
    return stops


def _glyph_cell(res, ch):
    """Fixture baked-glyph convention: 5x7 cells, cell index (ord(c)-0x20),
    row-major over the atlas: col = (idx*5) % w, row = (idx*5)//w * 7.
    Returns a 7x5 list of alpha values (0..255)."""
    idx = ord(ch) - 0x20
    w = res["w"]
    col = (idx * ATLAS_CELL_W) % w
    row = (idx * ATLAS_CELL_W) // w * ATLAS_CELL_H
    sw, sh = res["w"], res["h"]
    data = res["data"]
    cell = []
    for r in range(ATLAS_CELL_H):
        line = []
        for c in range(ATLAS_CELL_W):
            sx, sy = col + c, row + r
            if sx >= sw or sy >= sh:
                line.append(0)
                continue
            idx2 = sy * sw + sx
            line.append(data[sw * sh * 2 + idx2])
        cell.append(line)
    return cell


# ---------------------------------------------------------------------------
# The length table under test (docs/KDP_V2.md section 3.2). This mirrors the
# future src/kdp_protocol.h kdp_op_payload_length() exactly; the C test keeps
# its own freestanding copy of the same function.
# ---------------------------------------------------------------------------
def kdp_v2_op_length(opcode, payload, start, total):
    avail = total - start
    if opcode >= 0xC0:
        if avail < 1:
            return 0, False
        return payload[start] + 1, True
    table = {
        OP_END_FRAME: 2,
        OP_CLEAR: 2,
        OP_RECT: 10,
        OP_RECT_ROUND: 11,
        OP_CIRCLE: 8,
        OP_LINE: 11,
        OP_BLIT: 11,
        OP_TRIANGLE: 14,
        OP_CLIP: 8,
        OP_CLIP_RESET: 0,
        OP_BLEND_MODE: 1,
        OP_TRANSFORM: 36,
        OP_TRANSFORM_RESET: 0,
        OP_RES_DECLARE: 13,
        OP_RES_COMMIT: 6,
        OP_RES_EVICT: 2,
    }
    if opcode in table:
        return table[opcode], True
    if opcode == OP_TEXT:
        if avail < 9:
            return 0, False
        return 9 + payload[start + 8], True
    if opcode == OP_GRADIENT_LINEAR:
        if avail < 9:
            return 0, False
        return 10 + 3 * payload[start + 8], True
    if opcode == OP_GRADIENT_RADIAL:
        if avail < 7:
            return 0, False
        return 8 + 3 * payload[start + 6], True
    if opcode == OP_RES_CHUNK:
        if avail < 8:
            return 0, False
        return 8 + (payload[start + 6] | (payload[start + 7] << 8)), True
    if opcode == OP_FONT_FACE:
        if avail < 6:
            return 0, False
        return 6 + payload[start + 5], True
    return 0, False


# ---------------------------------------------------------------------------
# Atlas + image data.
# ---------------------------------------------------------------------------
GLYPH_K = [
    "10001",
    "10010",
    "10100",
    "11000",
    "10100",
    "10010",
    "10001",
]
GLYPH_I = [
    "11111",
    "00100",
    "00100",
    "00100",
    "00100",
    "00100",
    "11111",
]
GLYPH_N = [
    "10001",
    "10001",
    "11001",
    "10101",
    "10011",
    "10001",
    "10001",
]


def build_atlas(glyphs: dict, w: int, h: int) -> bytes:
    """Build an RGB565A atlas (RGB565 plane then alpha plane) with 5x7 glyph
    cells at the documented grid positions. Glyphs map by (ord(c)-0x20)."""
    n = w * h
    rgb = bytearray(n * 2)
    alpha = bytearray(n)
    for ch, bitmap in glyphs.items():
        idx = ord(ch) - 0x20
        col = (idx * ATLAS_CELL_W) % w
        row = (idx * ATLAS_CELL_W) // w * ATLAS_CELL_H
        for r in range(ATLAS_CELL_H):
            for c in range(ATLAS_CELL_W):
                bit = 1 if bitmap[r][c] == "1" else 0
                sx, sy = col + c, row + r
                if sx >= w or sy >= h:
                    continue
                pi = sy * w + sx
                colour = 0xFFFF if bit else 0x0000
                rgb[pi * 2] = colour & 0xFF
                rgb[pi * 2 + 1] = colour >> 8
                alpha[pi] = 255 if bit else 0
    return bytes(rgb + alpha)


def build_rgb565a_image(w: int, h: int, pixels) -> bytes:
    """pixels: list of (colour, alpha) in row-major order."""
    rgb = bytearray(w * h * 2)
    alpha = bytearray(w * h)
    for i, (colour, a) in enumerate(pixels):
        rgb[i * 2] = colour & 0xFF
        rgb[i * 2 + 1] = colour >> 8
        alpha[i] = a
    return bytes(rgb + alpha)


# ---------------------------------------------------------------------------
# Fixture builders. Each returns (chunks, golden_frames) where golden_frames
# is a list of (label, payload, rendered_ppm_bytes) for the frames that have
# golden expectations, and None for frames that render nothing deterministic.
# The rasteriser keeps committed resources across frames of one fixture.
# ---------------------------------------------------------------------------
def build_basic():
    resources = {}

    atlas = build_atlas(
        {"K": GLYPH_K, "I": GLYPH_I, "N": GLYPH_N},
        w=5 * (0x4E - 0x20 + 1),  # 235: covers chars '!'..'N' in one row
        h=ATLAS_CELL_H,
    )
    image = build_rgb565a_image(
        2,
        2,
        [
            (0xF800, 128),  # red, half alpha
            (0x07E0, 255),  # green, opaque
            (0x001F, 128),  # blue, half alpha
            (0xFFFF, 0),  # white, invisible
        ],
    )

    # Frame 0 (seq 0): resource pipeline. Multi-chunk (the atlas is 4935 B).
    f0_ops = [
        op_clear(0xFFFF),
        op_res_declare(1, RES_KIND_GLYPH_ATLAS, 0, 235, 7, RES_FMT_RGB565A, len(atlas)),
    ]
    for off in range(0, len(atlas), 240):
        f0_ops.append(op_res_chunk(1, off, atlas[off : off + 240]))
    f0_ops.append(op_res_commit(1, crc32_ieee(atlas)))
    f0_ops.append(op_res_declare(2, RES_KIND_IMAGE, 0, 2, 2, RES_FMT_RGB565A, len(image)))
    f0_ops.append(op_res_chunk(2, 0, image))
    f0_ops.append(op_res_commit(2, crc32_ieee(image)))
    f0_ops.append(end_frame(b"".join(f0_ops)))

    resources[1] = {
        "kind": RES_KIND_GLYPH_ATLAS,
        "w": 235,
        "h": 7,
        "fmt": RES_FMT_RGB565A,
        "data": atlas,
    }
    resources[2] = {"kind": RES_KIND_IMAGE, "w": 2, "h": 2, "fmt": RES_FMT_RGB565A, "data": image}

    # Frame 1 (seq 1): every core primitive, with clipping + offscreen coords.
    f1_ops = _with_end(
        [
            op_clear(0x0000),
            op_blend_mode(BLEND_SRC_OVER),
            op_rect(10, 10, 80, 40, 0xF800),
            op_rect(-20, 200, 80, 40, 0x07E0),  # partly offscreen (left)
            op_rect(300, 300, 40, 40, 0x001F),  # fully offscreen
            op_rect_round(100, 10, 80, 40, 0xFBE0, 8),
            op_circle(60, 140, 36, 0x07FF),
            op_circle(235, 20, 12, 0xF81F),  # partly offscreen (right)
            op_line(0, 0, 239, 239, 3, 0xFFFF),
            op_line(-50, -50, -10, -10, 3, 0x001F),  # fully offscreen
            op_text(20, 190, 1, 1, 0xFFFF, "KIN"),  # committed atlas
            op_text(-8, 230, 1, 1, 0xF800, "KIN"),  # partly offscreen
            op_blit(200, 200, 8, 8, 2, 255),  # committed image, 4x scale
            op_blit(0, 0, 16, 16, 3, 128),  # uncommitted res -> draws nothing
        ]
    )

    f2_ops = _with_end(
        [
            op_clear(0x8410),
            op_clip(40, 40, 160, 160),
            op_rect(0, 0, 240, 240, 0xF800),
            op_rect(50, 50, 100, 100, 0x07E0),
            op_clip_reset(),
            op_rect(200, 200, 100, 100, 0x001F),
        ]
    )

    chunks = build_frame(0, f0_ops) + build_frame(1, f1_ops) + build_frame(2, f2_ops)

    raster = Rasteriser(resources)
    goldens = []
    for label, ops in (("f0", f0_ops), ("f1", f1_ops), ("f2", f2_ops)):
        payload = b"".join(ops)
        raster.render_frame(payload)
        goldens.append((label, payload, ppm(raster.px)))
    return chunks, goldens


def _with_end(ops):
    """Append END_FRAME over the concatenation of the preceding ops."""
    payload = b"".join(ops)
    return ops + [end_frame(payload)]


def build_state():
    resources = {}

    f0_ops = _with_end(
        [
            op_clear(0x0000),
            op_clip(20, 20, 200, 200),
            op_rect(0, 0, 240, 240, 0x001F),  # blue inside the clip, black border outside
            op_clip_reset(),
            op_blend_mode(BLEND_SRC),
            op_transform((1 << 16, 0, 20 << 16, 0, 1 << 16, 10 << 16, 0, 0, 1 << 16)),
            op_rect(10, 10, 60, 40, 0xF800),  # -> (30, 20)
            op_transform((2 << 16, 0, 8 << 16, 0, 2 << 16, 8 << 16, 0, 0, 1 << 16)),
            op_circle(50, 50, 15, 0x07FF),  # -> center (108,108) r 30
            op_transform_reset(),
            op_rect(150, 150, 40, 40, 0x07E0),
        ]
    )

    f1_ops = _with_end(
        [
            op_clear(0xFFFF),
            op_clip(0, 0, 120, 240),
            op_rect(0, 0, 240, 240, 0xF800),
            op_blend_mode(BLEND_SRC_OVER),
            op_blend_mode(BLEND_SRC_IN),
            op_blend_mode(BLEND_SRC),
            op_clip_reset(),
        ]
    )

    f2_ops = _with_end(
        [
            op_clear(0x0000),
            op_transform((1 << 16, 0, 5 << 16, 0, 3 << 16, 0, 0, 0, 1 << 16)),
            op_rect(10, 10, 40, 20, 0x07E0),  # -> (15, 30, 40, 60)
            op_transform_reset(),
        ]
    )

    chunks = build_frame(0, f0_ops) + build_frame(1, f1_ops) + build_frame(2, f2_ops)

    raster = Rasteriser(resources)
    goldens = []
    for label, ops in (("f0", f0_ops), ("f1", f1_ops), ("f2", f2_ops)):
        payload = b"".join(ops)
        raster.render_frame(payload)
        goldens.append((label, payload, ppm(raster.px)))
    return chunks, goldens


def build_gradient():
    resources = {}
    f0_ops = _with_end(
        [
            op_clear(0x0000),
            op_clip(0, 0, 120, 240),
            op_gradient_linear(0, 0, 119, 0, [(0, 0x0000), (255, 0xFFFF)]),
            op_clip_reset(),
            op_clip(120, 0, 120, 240),
            op_gradient_linear(120, 0, 239, 0, [(0, 0xF800), (127, 0x07E0), (255, 0x001F)]),
            op_clip_reset(),
            op_clip(0, 0, 120, 120),
            op_gradient_radial(60, 60, 50, [(0, 0xFFFF), (255, 0x0000)]),
            op_clip_reset(),
            op_clip(120, 120, 120, 120),
            op_gradient_radial(
                180, 180, 55, [(0, 0xF800), (85, 0xFFE0), (170, 0x07E0), (255, 0x001F)]
            ),
            op_clip_reset(),
        ]
    )

    f1_ops = _with_end(
        [
            op_clear(0x0000),
            op_clip(40, 40, 160, 160),
            op_gradient_linear(0, 0, 239, 239, [(0, 0x0000), (255, 0xFFFF)]),
            op_gradient_radial(200, 60, 80, [(0, 0xF800), (127, 0xFFE0), (255, 0xFFFF)]),
            op_clip_reset(),
        ]
    )

    chunks = build_frame(0, f0_ops) + build_frame(1, f1_ops)
    raster = Rasteriser(resources)
    goldens = []
    for label, ops in (("f0", f0_ops), ("f1", f1_ops)):
        payload = b"".join(ops)
        raster.render_frame(payload)
        goldens.append((label, payload, ppm(raster.px)))
    return chunks, goldens


def build_triangle():
    resources = {}
    f0_ops = _with_end(
        [
            op_clear(0x0000),
            op_triangle(0, 0, 239, 0, 239, 239, 0xF800),
            op_triangle(10, 10, 10, 100, 100, 10, 0x07E0),
            op_triangle(10, 10, 10, 10, 20, 20, 0x001F),  # degenerate: two equal vertices
            op_triangle(0, 0, 50, 50, 100, 100, 0xFFFF),  # degenerate: collinear
            op_triangle(200, 200, 300, 200, 250, 300, 0x001F),  # partly offscreen
        ]
    )

    f1_ops = _with_end(
        [
            op_clear(0xFFFF),
            op_triangle(120, 10, 230, 150, 10, 150, 0x07FF),
            op_triangle(60, 60, 180, 60, 120, 180, 0xF81F),
        ]
    )

    chunks = build_frame(0, f0_ops) + build_frame(1, f1_ops)
    raster = Rasteriser(resources)
    goldens = []
    for label, ops in (("f0", f0_ops), ("f1", f1_ops)):
        payload = b"".join(ops)
        raster.render_frame(payload)
        goldens.append((label, payload, ppm(raster.px)))
    return chunks, goldens


def build_chunked():
    """A large frame (seq 5, 3 chunks) interrupted by a different-seq frame
    (seq 6, 2 chunks). The seq-6 first chunk discards the seq-5 partial; the
    late seq-5 chunks are stale. Only the seq-6 frame completes."""
    big_ops = [op_clear(0x0000)]
    for i in range(24):
        big_ops.append(op_rect(i * 9, i * 7, 60, 40, ((i & 0x1F) << 11) | ((i & 0x3F) << 5) | 0x10))
    for i in range(12):
        big_ops.append(op_line(i * 19, 239, 239, 239 - i * 19, 2, 0xFFFF))
    for i in range(8):
        big_ops.append(op_circle(30 + i * 24, 120, 10 + i, 0x07FF))
    for i in range(6):
        big_ops.append(op_rect_round(5 + i * 35, 5, 30, 30, 0xFBE0, 6))
    for _i in range(2):
        big_ops.append(op_triangle(0, 0, 200, 0, 100, 160, 0x001F))
    big_ops.append(end_frame(b"".join(big_ops)))
    big_payload = b"".join(big_ops)
    assert len(big_payload) > 2 * CHUNK_CAPACITY  # forces >= 3 chunks

    small_core = [op_clear(0x0000), op_triangle(0, 0, 239, 0, 239, 239, 0x001F)]
    for i in range(28):
        small_core.insert(1, op_circle(10 + i * 8, 60, 8, 0x07FF))
    small_ops = _with_end(small_core)
    small_payload = b"".join(small_ops)

    big_chunks = split_frame(5, big_payload)
    small_chunks = split_frame(6, small_payload)
    assert len(big_chunks) == 3 and len(small_chunks) == 2
    # Arrival order: s5c0, s6c0, s6c1(FINAL), s5c1, s5c2(FINAL)
    chunks = [big_chunks[0], small_chunks[0], small_chunks[1], big_chunks[1], big_chunks[2]]
    return chunks, []


def build_crc_bad():
    """A valid-looking frame whose END_FRAME CRC is deliberately wrong: a
    client must discard it (render nothing) and request a checkpoint."""
    ops = [
        op_clear(0xF800),
        op_rect(10, 10, 50, 50, 0x07E0),
    ]
    payload = b"".join(ops)
    crc = crc16_arc(payload) ^ 0xFFFF  # deliberately wrong
    frame = payload + bytes([OP_END_FRAME]) + struct.pack("<H", crc)
    return split_frame(9, frame), []


def build_checkpoint():
    """CHECKPOINT frame (seq 0, on connect), live frames (seqs 1-5), and a
    RESYNC-answer checkpoint (seq 6) that replays the last KDP_CHECKPOINT_DEPTH
    completed frames (seqs 1-5) + the current frame's ops, byte-preserving."""
    ckpt0_ops = _with_end(
        [
            op_clear(0x0000),
            op_rect(10, 10, 100, 100, 0xF800),
        ]
    )

    live = [
        _with_end([op_clear(0x0000), op_circle(50, 50, 30, 0x07E0)]),
        _with_end([op_clear(0x0000), op_rect_round(20, 20, 60, 60, 0x001F, 10)]),
        _with_end([op_clear(0x0000), op_line(0, 0, 100, 100, 2, 0xFFFF)]),
        _with_end([op_clear(0x0000), op_triangle(10, 10, 100, 10, 55, 80, 0xFFE0)]),
        _with_end([op_clear(0x0000), op_rect(60, 60, 80, 80, 0x07FF)]),
    ]
    live_payloads = [b"".join(ops) for ops in live]

    # RESYNC-answer at seq 6: replay last min(depth, 5) completed frames + the
    # current frame's ops, byte-preserving. The checkpoint's own END_FRAME CRC
    # covers the ENTIRE payload before it (replayed frames + current ops); the
    # intermediate END_FRAME ops carried by the replayed frames are historical
    # bytes with their own CRCs.
    current_core = op_clear(0x0000) + op_rect(30, 30, 90, 90, 0xF81F)
    answer_core = b"".join(live_payloads) + current_core
    answer_payload = answer_core + end_frame(answer_core)

    chunks = (
        split_frame(0, b"".join(ckpt0_ops), FLAG_CHECKPOINT)
        + split_frame(1, live_payloads[0])
        + split_frame(2, live_payloads[1])
        + split_frame(3, live_payloads[2])
        + split_frame(4, live_payloads[3])
        + split_frame(5, live_payloads[4])
        + split_frame(6, answer_payload, FLAG_CHECKPOINT | FLAG_RESYNC)
    )
    return chunks, []


# ---------------------------------------------------------------------------
# PPM output.
# ---------------------------------------------------------------------------
def ppm(pixels) -> bytes:
    out = bytearray()
    out += b"P6\n%d %d\n255\n" % (CANVAS_W, CANVAS_H)
    for y in range(CANVAS_H):
        for x in range(CANVAS_W):
            r, g, b = rgb565_to_rgb888(pixels[y][x])
            out += bytes((r, g, b))
    return bytes(out)


# ---------------------------------------------------------------------------
# Main.
# ---------------------------------------------------------------------------
FIXTURES = {
    "frames_basic": build_basic,
    "frames_state": build_state,
    "frames_gradient": build_gradient,
    "frames_triangle": build_triangle,
    "frames_chunked": build_chunked,
    "frames_crc_bad": build_crc_bad,
    "stream_checkpoint": build_checkpoint,
}


def main():
    if crc16_arc(b"123456789") != 0xBB3D:
        print("FATAL: CRC-16/ARC self-check failed", file=sys.stderr)
        return 1

    OUT.mkdir(parents=True, exist_ok=True)
    GOLDEN.mkdir(parents=True, exist_ok=True)

    for name, builder in FIXTURES.items():
        chunks, goldens = builder()
        path = OUT / (name + ".bin")
        path.write_bytes(container(chunks))
        for label, _payload, ppm_bytes in goldens:
            gpath = GOLDEN / (f"{name}_{label}.ppm")
            gpath.write_bytes(ppm_bytes)
        print(
            f"{name:<20} {len(chunks):6d} chunks  "
            f"{sum(len(c) for c in chunks):8d} bytes  {len(goldens)} golden(s)"
        )

    print(f"wrote {len(FIXTURES)} fixtures to {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
