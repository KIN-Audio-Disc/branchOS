/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP client resource tests.
 *
 * Exercises the resource side of desktop/kdp_client.c end to end:
 * RES_DECLARE / RES_CHUNK / RES_COMMIT / RES_EVICT accumulation in the
 * fixed-slot resource table (kdp_resource_t with lods[] and
 * streaming_lod) and BLIT rendering of committed RGB565/RGB565A LODs
 * against the presented canvas. This is the v2 port of the former
 * tests/test_kin_mirror_resource.c: the v1 freestanding
 * desktop/kin_mirror.c API (kin_mirror_feed_frame / kin_mirror_feed_chunk)
 * is gone, and the resource pipeline it tested now lives in the client
 * with the same semantics (fixed-slot table, CRC-32 commit barrier, BLIT of
 * a missing/partial resource draws nothing).
 *
 * The client is freestanding C11 (no raylib, no heap); this test is the
 * same. Frames are hand-encoded with the frozen KDP wire layout
 * (docs/KDP.md section 3.1 / 3.2): little-endian op payloads, END_FRAME
 * carries CRC-16/CCITT-FALSE over the frame prefix, RES_COMMIT carries IEEE CRC-32
 * over the resource bytes. Frames are fed through
 * kdp_client_feed_frame (and once through kdp_client_feed_chunk with
 * the 6-byte chunk header to exercise the transport path).
 *
 * Live frames are only presented after a CHECKPOINT (docs/KDP.md
 * section 3.6); these tests are about the resource pipeline, so each
 * feed_frame test marks the client synchronised with
 * kdp_client_force_sync(). The transport test instead puts the CHECKPOINT op
 * (a reserved FONT_FACE row) first in its payload so the real recovery path
 * presents it; the chunk header stays dialect-clear.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kdp_client.h" /* client runtime + pin-derived opcode/kind/format */

/* Defined below; fb_end needs it to append the END_FRAME CRC-16. */
static uint16_t test_crc16(const uint8_t *data, size_t length);

/* ── tiny wire encoder (little-endian, frozen KDP) ──────────────────── */

typedef struct {
    uint8_t bytes[4096];
    size_t len;
} frame_t;

static size_t put_u16(uint8_t *out, size_t off, uint16_t v) {
    out[off] = (uint8_t)(v & 0xFFU);
    out[off + 1] = (uint8_t)(v >> 8);
    return off + 2;
}

static size_t put_u32(uint8_t *out, size_t off, uint32_t v) {
    out[off] = (uint8_t)(v & 0xFFU);
    out[off + 1] = (uint8_t)((v >> 8) & 0xFFU);
    out[off + 2] = (uint8_t)((v >> 16) & 0xFFU);
    out[off + 3] = (uint8_t)((v >> 24) & 0xFFU);
    return off + 4;
}

static void fb_op(frame_t *f, uint8_t opcode) {
    assert(f->len + 1U <= sizeof(f->bytes));
    f->bytes[f->len++] = opcode;
}

static void fb_u8(frame_t *f, uint8_t v) {
    assert(f->len + 1U <= sizeof(f->bytes));
    f->bytes[f->len++] = v;
}

static void fb_u16(frame_t *f, uint16_t v) {
    f->len = put_u16(f->bytes, f->len, v);
}

static void fb_i16(frame_t *f, int16_t v) {
    fb_u16(f, (uint16_t)v);
}

static void fb_u32(frame_t *f, uint32_t v) {
    f->len = put_u32(f->bytes, f->len, v);
}

static void fb_data(frame_t *f, const uint8_t *data, size_t n) {
    assert(f->len + n <= sizeof(f->bytes));
    memcpy(f->bytes + f->len, data, n);
    f->len += n;
}

static void fb_clear(frame_t *f, uint16_t colour) {
    fb_op(f, KDP_OP_CLEAR);
    fb_u16(f, colour);
}

/* The recovery signal: pin FONT_FACE 0x84 with the reserved font id and sync
 * bits in its defined flags field (bits 0-2 keep their pin meanings). It is a
 * real op in the payload, so END_FRAME's CRC covers it. */
static void fb_sync_op(frame_t *f, uint8_t flags) {
    fb_op(f, KDP_OP_FONT_FACE);
    fb_u8(f, KDP_SYNC_FONT_ID);
    fb_u8(f, flags);
    fb_u16(f, 0U); /* weight */
    fb_u8(f, KDP_FONT_FALLBACK_SYSTEM);
    fb_u8(f, 0U); /* empty family */
}

/* v8 has no BLEND_MODE row: blend is the last byte of the STYLE state op.
 * Every field position below is a generated KDP_OP_STYLE_*_OFF macro; the
 * row length is its generated payload macro. */
static void fb_style_blend(frame_t *f, uint8_t blend) {
    uint8_t style[KDP_OP_STYLE_PAYLOAD] = {0};
    style[KDP_OP_STYLE_MASK_OFF] = KDP_STYLE_FILL_ON;
    style[KDP_OP_STYLE_FILL_A_OFF] = 255U;
    style[KDP_OP_STYLE_STROKE_A_OFF] = 255U;
    style[KDP_OP_STYLE_TEXT_A_OFF] = 255U;
    style[KDP_OP_STYLE_BLEND_OFF] = blend;
    fb_op(f, KDP_OP_STYLE);
    fb_data(f, style, sizeof style);
}

/* One 36-byte TRANSFORM row: the row-major Q16 similarity tx/ty translation.
 * The matrix blob is the pin's generated state layout, not a hand-typed op. */
static void fb_transform_translate(frame_t *f, int16_t tx, int16_t ty) {
    fb_op(f, KDP_OP_TRANSFORM);
    fb_u32(f, 0x00010000U);
    fb_u32(f, 0U);
    fb_u32(f, (uint32_t)((int32_t)tx << 16));
    fb_u32(f, 0U);
    fb_u32(f, 0x00010000U);
    fb_u32(f, (uint32_t)((int32_t)ty << 16));
    fb_u32(f, 0U);
    fb_u32(f, 0U);
    fb_u32(f, 0x00010000U);
}

/* One v8 TEXT row: true Q8 em, no angle/spacing/flags, plus the UTF-8 blob. */
static void fb_text(frame_t *f, int16_t x, int16_t y, const char *utf8, uint8_t n) {
    uint8_t payload[KDP_OP_TEXT_PAYLOAD] = {0};
    payload[KDP_OP_TEXT_X_OFF] = (uint8_t)x;
    payload[KDP_OP_TEXT_X_OFF + 1U] = (uint8_t)((uint16_t)x >> 8);
    payload[KDP_OP_TEXT_Y_OFF] = (uint8_t)y;
    payload[KDP_OP_TEXT_Y_OFF + 1U] = (uint8_t)((uint16_t)y >> 8);
    payload[KDP_OP_TEXT_EM_Q8_OFF + 1U] = 8U; /* 8 px, in Q8 */
    payload[KDP_OP_TEXT_N_OFF] = n;
    fb_op(f, KDP_OP_TEXT);
    fb_data(f, payload, sizeof payload);
    fb_data(f, (const uint8_t *)utf8, n);
}

static void fb_style_fill_red(frame_t *f) {
    uint8_t style[KDP_OP_STYLE_PAYLOAD] = {0};
    style[KDP_OP_STYLE_MASK_OFF] = KDP_STYLE_FILL_ON;
    style[KDP_OP_STYLE_FILL_R_OFF] = 31U;
    style[KDP_OP_STYLE_FILL_A_OFF] = 255U;
    fb_op(f, KDP_OP_STYLE);
    fb_data(f, style, sizeof style);
}

static void fb_res_declare(frame_t *f, uint16_t res, uint8_t kind, uint8_t lod, uint16_t w,
                           uint16_t h, uint8_t fmt, uint32_t bytes) {
    fb_op(f, KDP_OP_RES_DECLARE);
    fb_u16(f, res);
    fb_u8(f, kind);
    fb_u8(f, lod);
    fb_u16(f, w);
    fb_u16(f, h);
    fb_u8(f, fmt);
    fb_u32(f, bytes);
}

static void fb_res_chunk(frame_t *f, uint16_t res, uint32_t offset, const uint8_t *data,
                         uint16_t len) {
    fb_op(f, KDP_OP_RES_CHUNK);
    fb_u16(f, res);
    fb_u32(f, offset);
    fb_u16(f, len);
    fb_data(f, data, len);
}

static void fb_res_commit(frame_t *f, uint16_t res, uint32_t crc) {
    fb_op(f, KDP_OP_RES_COMMIT);
    fb_u16(f, res);
    fb_u32(f, crc);
}

static void fb_res_evict(frame_t *f, uint16_t res) {
    fb_op(f, KDP_OP_RES_EVICT);
    fb_u16(f, res);
}

/*
 * IMAGE: res first, because that is wire offset 0, then x, y, w, h,
 * angle, flags, dither, alpha - the argument order IS the wire order. A plain
 * committed-resource draw is angle 0, flags 0, dither 0 (branch 2 of the row),
 * which is exactly what the firmware's blit door emits.
 */
static void fb_image(frame_t *f, uint16_t res, int16_t x, int16_t y, uint16_t w, uint16_t h,
                     uint16_t angle, uint8_t flags, uint8_t dither, uint8_t alpha) {
    fb_op(f, KDP_OP_IMAGE);
    fb_u16(f, res);
    fb_i16(f, x);
    fb_i16(f, y);
    fb_u16(f, w);
    fb_u16(f, h);
    fb_u16(f, angle);
    fb_u8(f, flags);
    fb_u8(f, dither);
    fb_u8(f, alpha);
}

/* END_FRAME: CRC-16/CCITT-FALSE over every frame byte before this op (docs/KDP.md
 * section 3.2 "Integrity"), then the opcode + crc16 little-endian. */
static void fb_end(frame_t *f) {
    uint16_t crc = test_crc16(f->bytes, f->len);
    fb_op(f, KDP_OP_END_FRAME);
    fb_u16(f, crc);
}

/* Pack one v2 transport chunk: 6-byte header (docs/KDP.md section 3.1)
 * followed by the payload. */
static void chunk_write(uint8_t out[6U + 4096U], uint8_t seq, uint8_t index, uint8_t count,
                        uint8_t flags, const uint8_t *payload, size_t len) {
    assert(len <= 4096U);
    out[0] = KDP_VERSION;
    out[1] = seq;
    out[2] = index;
    out[3] = count;
    out[4] = flags;
    out[5] = 0U; /* reserved */
    memcpy(out + 6U, payload, len);
}

/* ── checksums ──────────────────────────────────────────────────────────── */

/* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, no final XOR.
 * Check value for "123456789" is 0x29B1. Frozen by the kin-engines op table
 * (gyrfalcon/ops/ops.json wire.encoding.crc16), matched by kdp_decode_crc16(), and
 * carried byte-for-byte by tests/vectors/kdp_v8_core.hex. */
static uint16_t test_crc16(const uint8_t *data, size_t length) {
    uint16_t crc = 0xFFFFU;
    for (size_t i = 0U; i < length; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int bit = 0; bit < 8; bit++) {
            crc = (uint16_t)((crc & 0x8000U) ? ((uint16_t)(crc << 1) ^ 0x1021U)
                                             : (uint16_t)(crc << 1));
        }
    }
    return crc;
}

/* IEEE CRC-32 (poly 0xEDB88320), matching the device's RES_COMMIT values and
 * the client's crc32_ieee(). */
static uint32_t test_crc32(const uint8_t *data, size_t length) {
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0U; i < length; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

static uint16_t pixel(const kdp_client_t *client, int x, int y) {
    const uint16_t *canvas = kdp_client_canvas(client);
    assert(canvas != NULL);
    return canvas[(size_t)y * KDP_CANVAS_WIDTH + (size_t)x];
}

/* ── tests ──────────────────────────────────────────────────────────────── */

static void test_blit_committed_rgb565(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    /* 2x2 RGB565 little-endian: red, green, blue, white. */
    static const uint8_t pixels[8] = {0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00, 0xFF, 0xFF};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 2, 2, KDP_RES_FMT_RGB565, 8);
    fb_res_chunk(&f, 7, 0, pixels, 8);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_image(&f, 7, 0, 0, 2, 2, 0, 0, 0, 255);
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.resources[7].in_use); /* RES_DECLARE created the slot */
    assert(m.resources[7].streaming_lod == 0U);
    assert(m.resources[7].lods[0].committed); /* RES_COMMIT passed the CRC barrier */
    assert(pixel(&m, 0, 0) == 0xF800);
    assert(pixel(&m, 1, 0) == 0x07E0);
    assert(pixel(&m, 0, 1) == 0x001F);
    assert(pixel(&m, 1, 1) == 0xFFFF);
    assert(m.stats.resources_committed == 1U);
    assert(m.stats.blits_drawn == 1U);
    assert(m.stats.blits_missed == 0U);
    assert(m.stats.resource_crc_mismatches == 0U);
}

/*
 * The client has no rotator, so an IMAGE with a non-zero angle (or flags, or
 * dither) is a counted, named skip rather than an upright redraw: silently
 * drawing a rotated picture unrotated is a wrong-by-silence frame. The
 * committed resource is present and otherwise drawable here, so only the guard
 * can stop it.
 */
static void test_rotated_image_is_skipped_and_counted(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8}; /* 1x1 red, RGB565 */
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565, 2);
    fb_res_chunk(&f, 7, 0, pixels, 2);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_image(&f, 7, 0, 0, 1, 1, 0x4000, 0, 0, 255); /* angle_bam16 != 0 */
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.resources[7].lods[0].committed);
    assert(m.stats.blits_rotated == 1U);
    assert(m.stats.blits_drawn == 0U);
    assert(m.stats.blits_missed == 0U); /* the resource was there; the guard fired */
    assert(pixel(&m, 0, 0) == 0x0000);  /* never drawn upright */
}

static void test_blit_uncommitted_draws_nothing(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t pixels[4] = {0x00, 0xF8, 0xE0, 0x07};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&f, 7, 0, pixels, 4);
    fb_image(&f, 7, 0, 0, 1, 2, 0, 0, 0, 255); /* no RES_COMMIT yet */
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.resources[7].in_use);
    assert(m.stats.resources_committed == 0U);
    assert(m.stats.blits_missed == 1U);
    assert(m.stats.blits_drawn == 0U);
    assert(pixel(&m, 0, 0) == 0x0000); /* uncommitted LOD must draw nothing */
}

static void test_commit_rejects_wrong_crc(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t pixels[4] = {0x00, 0xF8, 0xE0, 0x07};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&f, 7, 0, pixels, 4);
    fb_res_commit(&f, 7, 0xDEADBEEFU);
    fb_image(&f, 7, 0, 0, 1, 2, 0, 0, 0, 255);
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.stats.resource_crc_mismatches == 1U);
    assert(m.stats.resources_committed == 0U);
    assert(m.stats.blits_missed == 1U);
    assert(pixel(&m, 0, 0) == 0x0000); /* a corrupt LOD must never render */
}

static void test_commit_of_incomplete_lod_is_skipped(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t half[4] = {0x00, 0xF8, 0xE0, 0x07};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 4, KDP_RES_FMT_RGB565, 8);
    fb_res_chunk(&f, 7, 0, half, 4); /* half the declared bytes */
    fb_res_commit(&f, 7, test_crc32(half, sizeof(half)));
    fb_image(&f, 7, 0, 0, 1, 4, 0, 0, 0, 255);
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 0U);     /* partial LOD is not renderable */
    assert(m.stats.resource_crc_mismatches == 0U); /* incomplete != CRC mismatch */
    assert(m.stats.blits_missed == 1U);
}

/* The LOD-escalation regression: RES_CHUNK for LOD 1 must never overwrite the
 * committed LOD 0 the mirror is still showing. */
static void test_streaming_lod_does_not_corrupt_committed_lod(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t lod0[4] = {0x00, 0xF8, 0xE0, 0x07}; /* 1x2 red/green */
    static const uint8_t lod1[4] = {0x1F, 0x00, 0xFF, 0xFF}; /* 1x2 blue/white */
    frame_t f;
    memset(&f, 0, sizeof(f));

    /* Frame 1: LOD 0 streams in and commits. */
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&f, 7, 0, lod0, 4);
    fb_res_commit(&f, 7, test_crc32(lod0, sizeof(lod0)));
    fb_end(&f);
    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 1U);

    /* Frame 2: LOD 1 declared and chunked but NOT committed. A blit must
     * still show the committed LOD 0, byte-for-byte. */
    frame_t g;
    memset(&g, 0, sizeof(g));
    fb_clear(&g, 0x0000);
    fb_res_declare(&g, 7, KDP_RES_KIND_IMAGE, 1, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&g, 7, 0, lod1, 4);
    fb_image(&g, 7, 0, 0, 1, 2, 0, 0, 0, 255);
    fb_end(&g);
    assert(kdp_client_feed_frame(&m, g.bytes, g.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.resources[7].streaming_lod == 1U);
    assert(m.stats.blits_drawn == 1U);
    assert(pixel(&m, 0, 0) == 0xF800); /* LOD 0 red must survive LOD 1's chunk */
    assert(pixel(&m, 0, 1) == 0x07E0); /* LOD 0 green must survive LOD 1's chunk */

    /* Frame 3: LOD 1 commits; the blit switches to it. */
    frame_t h;
    memset(&h, 0, sizeof(h));
    fb_clear(&h, 0x0000);
    fb_res_commit(&h, 7, test_crc32(lod1, sizeof(lod1)));
    fb_image(&h, 7, 0, 0, 1, 2, 0, 0, 0, 255);
    fb_end(&h);
    assert(kdp_client_feed_frame(&m, h.bytes, h.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 2U);
    assert(pixel(&m, 0, 0) == 0x001F); /* highest committed LOD (blue) wins */
    assert(pixel(&m, 0, 1) == 0xFFFF);
}

static void test_rgb565a_per_pixel_alpha(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    /* 1x1 RGB565A: red RGB565 + per-pixel alpha plane. */
    static const uint8_t transparent[3] = {0x00, 0xF8, 0x00};
    static const uint8_t opaque[3] = {0x00, 0xF8, 0xFF};
    static const uint8_t half[3] = {0x00, 0xF8, 0x80};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 1, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565A, 3);
    fb_res_chunk(&f, 1, 0, transparent, 3);
    fb_res_commit(&f, 1, test_crc32(transparent, sizeof(transparent)));
    fb_res_declare(&f, 2, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565A, 3);
    fb_res_chunk(&f, 2, 0, opaque, 3);
    fb_res_commit(&f, 2, test_crc32(opaque, sizeof(opaque)));
    fb_res_declare(&f, 3, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565A, 3);
    fb_res_chunk(&f, 3, 0, half, 3);
    fb_res_commit(&f, 3, test_crc32(half, sizeof(half)));
    /* The host default still replaces; request SRC_OVER in v8 style.blend. */
    fb_style_blend(&f, KDP_BLEND_SRC_OVER);
    fb_image(&f, 1, 0, 0, 1, 1, 0, 0, 0, 255);
    fb_image(&f, 2, 2, 0, 1, 1, 0, 0, 0, 255);
    fb_image(&f, 3, 4, 0, 1, 1, 0, 0, 0, 255);
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 3U);
    assert(m.stats.blits_drawn == 3U);
    assert(pixel(&m, 0, 0) == 0x0000); /* alpha 0 is fully transparent */
    assert(pixel(&m, 2, 0) == 0xF800); /* alpha 255 is opaque red */
    /* alpha 128 over black in 5/6/5: r = 31*128/255 = 15 -> 0x7800. */
    assert(pixel(&m, 4, 0) == 0x7800);
}

static void test_evict_drops_resource(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565, 2);
    fb_res_chunk(&f, 7, 0, pixels, 2);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_end(&f);
    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.resources[7].in_use);

    frame_t g;
    memset(&g, 0, sizeof(g));
    fb_clear(&g, 0x0000);
    fb_image(&g, 7, 0, 0, 1, 1, 0, 0, 0, 255);
    fb_end(&g);
    assert(kdp_client_feed_frame(&m, g.bytes, g.len) == KDP_EVENT_FRAME_RENDERED);
    assert(pixel(&m, 0, 0) == 0xF800); /* committed LOD draws */

    /* EVICT then a cleared frame: the slot is freed, the blit misses and the
     * canvas stays black. */
    frame_t h;
    memset(&h, 0, sizeof(h));
    fb_clear(&h, 0x0000);
    fb_res_evict(&h, 7);
    fb_image(&h, 7, 0, 0, 1, 1, 0, 0, 0, 255);
    fb_end(&h);
    assert(kdp_client_feed_frame(&m, h.bytes, h.len) == KDP_EVENT_FRAME_RENDERED);
    assert(!m.resources[7].in_use); /* RES_EVICT freed the slot */
    assert(m.stats.blits_missed == 1U);
    assert(pixel(&m, 0, 0) == 0x0000); /* evicted resource draws nothing */
}

static void test_chunk_before_declare_is_noop(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_chunk(&f, 7, 0, pixels, 2); /* no RES_DECLARE seen */
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_image(&f, 7, 0, 0, 1, 1, 0, 0, 0, 255);
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(!m.resources[7].in_use);
    assert(m.stats.resources_committed == 0U);
    assert(m.stats.resource_crc_mismatches == 0U);
    assert(m.stats.blits_missed == 1U);
    assert(pixel(&m, 0, 0) == 0x0000);
}

static void test_chunk_out_of_bounds_is_ignored(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t pixels[4] = {0x00, 0xF8, 0xE0, 0x07};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&f, 7, 100, pixels, 4); /* offset past byte_length */
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_image(&f, 7, 0, 0, 1, 2, 0, 0, 0, 255);
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 0U); /* the write was dropped, LOD stayed empty */
    assert(m.stats.blits_missed == 1U);
}

static void test_resource_persists_across_frames(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565, 2);
    fb_res_chunk(&f, 7, 0, pixels, 2);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_end(&f);
    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);

    /* A later frame blits the resource streamed in an earlier one. */
    frame_t g;
    memset(&g, 0, sizeof(g));
    fb_clear(&g, 0x0000);
    fb_image(&g, 7, 0, 0, 1, 1, 0, 0, 0, 255);
    fb_end(&g);
    assert(kdp_client_feed_frame(&m, g.bytes, g.len) == KDP_EVENT_FRAME_RENDERED);
    assert(pixel(&m, 0, 0) == 0xF800);
}

/* Same resource flow through the transport path (kdp_client_feed_chunk
 * with the 6-byte header). The frame opens with the CHECKPOINT sync op so
 * the real recovery path presents it; no header bit is involved. */
static void test_resource_via_transport_chunks(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    static const uint8_t pixels[8] = {0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00, 0xFF, 0xFF};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_sync_op(&f, KDP_FONT_FLAG_CHECKPOINT);
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 2, 2, KDP_RES_FMT_RGB565, 8);
    fb_res_chunk(&f, 7, 0, pixels, 8);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_image(&f, 7, 0, 0, 2, 2, 0, 0, 0, 255);
    fb_end(&f);

    /* Split the frame at a byte boundary; neither half is aligned to an op. */
    size_t split = f.len / 2;
    uint8_t c0[6U + 4096U];
    uint8_t c1[6U + 4096U];
    chunk_write(c0, 1, 0, 2, 0U, f.bytes, split);
    chunk_write(c1, 1, 1, 2, 0U, f.bytes + split, f.len - split);

    assert(kdp_client_feed_chunk(&m, c0, 6U + split) == KDP_EVENT_NONE);
    assert(kdp_client_feed_chunk(&m, c1, 6U + (f.len - split)) == KDP_EVENT_CHECKPOINT_RENDERED);
    assert(kdp_client_synced(&m));
    assert(m.stats.resources_committed == 1U);
    assert(m.stats.blits_drawn == 1U);
    assert(pixel(&m, 1, 1) == 0xFFFF);
}

/* Blit alpha semantics: the host fallback's SRC default replaces ignoring
 * alpha; a v8 STYLE op with blend SRC_OVER blends in 5/6/5. */
static void test_blit_alpha_blends(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8}; /* red */
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565, 2);
    fb_res_chunk(&f, 7, 0, pixels, 2);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_image(&f, 7, 0, 0, 1, 1, 0, 0, 0, 128);
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    /* Default SRC blend replaces, ignoring alpha: full red. */
    assert(pixel(&m, 0, 0) == 0xF800);

    /* SRC_OVER blends: r = 31*128/255 = 15 -> 0x7800 over black. */
    frame_t g;
    memset(&g, 0, sizeof(g));
    fb_clear(&g, 0x0000);
    fb_style_blend(&g, KDP_BLEND_SRC_OVER);
    fb_image(&g, 7, 0, 0, 1, 1, 0, 0, 0, 128);
    fb_end(&g);
    assert(kdp_client_feed_frame(&m, g.bytes, g.len) == KDP_EVENT_FRAME_RENDERED);
    assert(pixel(&m, 0, 0) == 0x7800);
    assert(m.stats.blits_drawn == 2U);
}

static void test_unknown_resource_blit_is_safe(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_image(&f, 999, 0, 0, 16, 16, 0, 0, 0, 255); /* never declared, >= MAX_RESOURCES */
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.stats.blits_missed == 1U);
    assert(pixel(&m, 0, 0) == 0x0000); /* a missing resource must not blank or corrupt the frame */
}

/* A committed LOD in an unsupported (undecodable) format draws nothing and
 * bumps blits_undecoded rather than blits_missed (client distinction). */
static void test_blit_undecoded_format(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t jpegish[4] = {0xFF, 0xD8, 0xFF, 0xE0}; /* JPEG SOI marker */
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 2, KDP_RES_FMT_JPEG, 4);
    fb_res_chunk(&f, 7, 0, jpegish, 4);
    fb_res_commit(&f, 7, test_crc32(jpegish, sizeof(jpegish)));
    fb_image(&f, 7, 0, 0, 1, 2, 0, 0, 0, 255);
    fb_end(&f);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 1U); /* CRC passed, resource exists */
    assert(m.stats.blits_undecoded == 1U);     /* JPEG not decodable -> no draw */
    assert(m.stats.blits_drawn == 0U);
    assert(m.stats.blits_missed == 0U);
    assert(pixel(&m, 0, 0) == 0x0000);
}

/* END_FRAME CRC-16 gate: a frame whose crc16 does not match its payload is
 * discarded whole and requests a checkpoint (docs/KDP.md section 3.2
 * "Integrity" + section 3.6.2). */
static void test_end_frame_crc_gate(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565, 2);
    fb_res_chunk(&f, 7, 0, pixels, 2);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_image(&f, 7, 0, 0, 1, 1, 0, 0, 0, 255);
    /* END_FRAME with a deliberately wrong crc16. */
    fb_op(&f, KDP_OP_END_FRAME);
    fb_u16(&f, 0x0000U);

    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_CRC_MISMATCH);
    assert(m.stats.frames_crc_mismatch == 1U);
    assert(m.stats.resources_committed == 0U); /* resource ops were not applied */
    assert(pixel(&m, 0, 0) == 0x0000);         /* nothing rendered */
    assert(kdp_client_poll_resync(&m));        /* resync requested */
}

/*
 * The transport's frame_seq is u8 and wraps 255 -> 0 (kdp_transport.c
 * begin_frame increments it per submitted frame). The client's stale gate
 * must use a wrap-aware comparison: a plain `seq <= last_completed_seq`
 * would treat every post-wrap frame as stale forever, stalling the mirror
 * at the wrap with chunks climbing, presented frozen, incomplete=0 and
 * resync=0. Feed frames whose seq crosses the 255->0 boundary and prove
 * presentation keeps advancing.
 */
static void test_frame_seq_wrap_does_not_stall(void) {
    kdp_client_t m;
    kdp_client_init(&m);
    kdp_client_force_sync(&m);

    frame_t f;
    uint8_t chunk[6U + 4096U];
    uint8_t seq = 250U;
    uint64_t presented_at_255 = 0U;

    for (int i = 0; i < 20; i++) {
        memset(&f, 0, sizeof(f));
        fb_clear(&f, (uint16_t)(i & 0xFFFF));
        fb_end(&f);
        chunk_write(chunk, seq, 0, 1, 0U, f.bytes, f.len);
        const kdp_event_t ev = kdp_client_feed_chunk(&m, chunk, 6U + f.len);
        assert(ev == KDP_EVENT_FRAME_RENDERED);
        if (seq == 255U) {
            presented_at_255 = m.stats.frames_presented;
        }
        seq++; /* wraps 255 -> 0 here */
    }

    /* Every frame rendered; none dropped as stale; the wrap cost nothing.
     * The stored last-completed seq is the truncated u8 of the final feed:
     * seq 250..255 then 0..13 (20 feeds), so 13. */
    assert(m.stats.frames_presented == 20U);
    assert(m.stats.stale_dropped == 0U);
    assert(presented_at_255 != 0U);
    assert(kdp_client_last_completed_seq(&m) == (int)((250U + 20U - 1U) & 0xFFU)); /* 13 */
}

/* Wire v8: transform is canvas state and moves TEXT too. The fallback face
 * has no golden coverage, but its anchor is the same generated TEXT row the
 * device emits, so a matrix that translates a run must move its ink and the
 * next frame (state reset) must put it back. This is the named check that the
 * client consumes the pin's transform TEXT semantics rather than drawing the
 * run at the untransformed origin. */
static void test_text_follows_transform_state(void) {
    kdp_client_t m;
    frame_t f;
    unsigned moved = 0U;
    unsigned unmoved = 0U;

    kdp_client_init(&m);
    kdp_client_force_sync(&m);
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000U);
    fb_style_fill_red(&f);
    fb_transform_translate(&f, 40, 30);
    fb_text(&f, 0, 0, "A", 1U);
    fb_end(&f);
    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);

    for (int y = 0; y < 7; ++y) {
        for (int x = 0; x < 5; ++x) {
            if (pixel(&m, x, y) != 0U) {
                ++unmoved;
            }
            if (pixel(&m, 40 + x, 30 + y) != 0U) {
                ++moved;
            }
        }
    }
    assert(moved > 0U);
    assert(unmoved == 0U);

    /* State resets at the next frame start: no explicit transform_reset is
     * needed to stop the matrix leaking across frames. */
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000U);
    fb_style_fill_red(&f);
    fb_text(&f, 0, 0, "A", 1U);
    fb_end(&f);
    assert(kdp_client_feed_frame(&m, f.bytes, f.len) == KDP_EVENT_FRAME_RENDERED);
    unmoved = 0U;
    moved = 0U;
    for (int y = 0; y < 7; ++y) {
        for (int x = 0; x < 5; ++x) {
            if (pixel(&m, x, y) != 0U) {
                ++unmoved;
            }
            if (pixel(&m, 40 + x, 30 + y) != 0U) {
                ++moved;
            }
        }
    }
    assert(unmoved > 0U);
    assert(moved == 0U);
}

int main(void) {
    /* CRC-16/CCITT-FALSE self-check: every port must reproduce 0x29B1 (the
     * known-answer vector in kin-engines gyrfalcon/ops/ops.json). */
    {
        static const char check[] = "123456789";
        if (test_crc16((const uint8_t *)check, sizeof(check) - 1U) != 0x29B1U) {
            fprintf(stderr, "CRC-16/CCITT-FALSE self-check failed: expected 0x29B1\n");
            return 1;
        }
    }

    test_blit_committed_rgb565();
    test_rotated_image_is_skipped_and_counted();
    test_blit_uncommitted_draws_nothing();
    test_commit_rejects_wrong_crc();
    test_commit_of_incomplete_lod_is_skipped();
    test_streaming_lod_does_not_corrupt_committed_lod();
    test_rgb565a_per_pixel_alpha();
    test_evict_drops_resource();
    test_chunk_before_declare_is_noop();
    test_chunk_out_of_bounds_is_ignored();
    test_resource_persists_across_frames();
    test_resource_via_transport_chunks();
    test_blit_alpha_blends();
    test_unknown_resource_blit_is_safe();
    test_blit_undecoded_format();
    test_end_frame_crc_gate();
    test_frame_seq_wrap_does_not_stall();
    test_text_follows_transform_state();
    printf("kdp_client resource: 18 tests passed\n");
    return 0;
}
