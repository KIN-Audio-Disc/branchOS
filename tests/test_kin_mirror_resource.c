/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP mirror resource tests.
 *
 * Exercises the resource side of desktop/kin_mirror.c end to end: RES_DECLARE /
 * RES_CHUNK / RES_COMMIT / RES_EVICT accumulation in the fixed-slot table and
 * BLIT rendering of RGB565/RGB565A resources against the presented canvas.
 *
 * The mirror is freestanding C11 (no raylib, no heap); this test is the same.
 * Frames are hand-encoded with the frozen wire layout (docs/KDP.md §3.1) and
 * fed through kin_mirror_feed_frame (and once through kin_mirror_feed_chunk to
 * exercise the transport path). The CRC helper below is IEEE CRC-32, the same
 * algorithm as kdp_resource_sender_crc32() on the device, so RES_COMMIT values
 * behave exactly as they do on the wire.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kdp_protocol.h" /* opcode/kind/format constants from the frozen wire */
#include "kin_mirror.h"

/* ── tiny wire encoder (little-endian, frozen KDP v1) ───────────────────── */

typedef struct {
    uint8_t bytes[1024];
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

static void fb_blit(frame_t *f, int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t res,
                    uint8_t alpha) {
    fb_op(f, KDP_OP_BLIT);
    fb_i16(f, x);
    fb_i16(f, y);
    fb_u16(f, w);
    fb_u16(f, h);
    fb_u16(f, res);
    fb_u8(f, alpha);
}

static void fb_end(frame_t *f) {
    fb_op(f, KDP_OP_END_FRAME);
}

/* ── helpers ─────────────────────────────────────────────────────────────── */

/* IEEE CRC-32 (poly 0xEDB88320), matching the device's RES_COMMIT values. */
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

static uint16_t pixel(const kin_mirror_t *mirror, int x, int y) {
    const uint16_t *canvas = kin_mirror_canvas(mirror);
    assert(canvas != NULL);
    return canvas[(size_t)y * KIN_MIRROR_CANVAS_WIDTH + (size_t)x];
}

/* ── tests ───────────────────────────────────────────────────────────────── */

static void test_blit_committed_rgb565(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    /* 2x2 RGB565 little-endian: red, green, blue, white. */
    static const uint8_t pixels[8] = {0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00, 0xFF, 0xFF};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 2, 2, KDP_RES_FMT_RGB565, 8);
    fb_res_chunk(&f, 7, 0, pixels, 8);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_blit(&f, 0, 0, 2, 2, 7, 255);
    fb_end(&f);

    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(pixel(&m, 0, 0) == 0xF800);
    assert(pixel(&m, 1, 0) == 0x07E0);
    assert(pixel(&m, 0, 1) == 0x001F);
    assert(pixel(&m, 1, 1) == 0xFFFF);
    assert(m.stats.resources_committed == 1U);
    assert(m.stats.blits_drawn == 1U);
    assert(m.stats.blits_missed == 0U);
    assert(m.stats.crc_mismatches == 0U);
}

static void test_blit_uncommitted_draws_nothing(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t pixels[4] = {0x00, 0xF8, 0xE0, 0x07};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&f, 7, 0, pixels, 4);
    fb_blit(&f, 0, 0, 1, 2, 7, 255); /* no RES_COMMIT yet */
    fb_end(&f);

    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 0U);
    assert(m.stats.blits_missed == 1U);
    assert(m.stats.blits_drawn == 0U);
    assert(pixel(&m, 0, 0) == 0x0000); /* uncommitted LOD must draw nothing */
}

static void test_commit_rejects_wrong_crc(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t pixels[4] = {0x00, 0xF8, 0xE0, 0x07};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&f, 7, 0, pixels, 4);
    fb_res_commit(&f, 7, 0xDEADBEEFU);
    fb_blit(&f, 0, 0, 1, 2, 7, 255);
    fb_end(&f);

    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.crc_mismatches == 1U);
    assert(m.stats.resources_committed == 0U);
    assert(m.stats.blits_missed == 1U);
    assert(pixel(&m, 0, 0) == 0x0000); /* a corrupt LOD must never render */
}

static void test_commit_of_incomplete_lod_is_skipped(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t half[4] = {0x00, 0xF8, 0xE0, 0x07};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 4, KDP_RES_FMT_RGB565, 8);
    fb_res_chunk(&f, 7, 0, half, 4); /* half the declared bytes */
    fb_res_commit(&f, 7, test_crc32(half, sizeof(half)));
    fb_blit(&f, 0, 0, 1, 4, 7, 255);
    fb_end(&f);

    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 0U); /* partial LOD is not renderable */
    assert(m.stats.crc_mismatches == 0U);      /* incomplete is not a CRC mismatch */
    assert(m.stats.blits_missed == 1U);
}

/* The LOD-escalation regression: RES_CHUNK for LOD 1 must never overwrite the
 * committed LOD 0 the mirror is still showing. */
static void test_streaming_lod_does_not_corrupt_committed_lod(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t lod0[4] = {0x00, 0xF8, 0xE0, 0x07}; /* 1x2 red/green */
    static const uint8_t lod1[4] = {0x1F, 0x00, 0xFF, 0xFF}; /* 1x2 blue/white */
    frame_t f;
    memset(&f, 0, sizeof(f));

    /* Frame 1: LOD 0 streams in and commits. */
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&f, 7, 0, lod0, 4);
    fb_res_commit(&f, 7, test_crc32(lod0, sizeof(lod0)));
    fb_end(&f);
    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 1U);

    /* Frame 2: LOD 1 declared and chunked but NOT committed. A blit must
     * still show the committed LOD 0, byte-for-byte. */
    frame_t g;
    memset(&g, 0, sizeof(g));
    fb_clear(&g, 0x0000);
    fb_res_declare(&g, 7, KDP_RES_KIND_IMAGE, 1, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&g, 7, 0, lod1, 4);
    fb_blit(&g, 0, 0, 1, 2, 7, 255);
    fb_end(&g);
    assert(kin_mirror_feed_frame(&m, g.bytes, g.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.blits_drawn == 1U);
    assert(pixel(&m, 0, 0) == 0xF800); /* LOD 0 red must survive LOD 1's chunk */
    assert(pixel(&m, 0, 1) == 0x07E0); /* LOD 0 green must survive LOD 1's chunk */

    /* Frame 3: LOD 1 commits; the blit switches to it. */
    frame_t h;
    memset(&h, 0, sizeof(h));
    fb_clear(&h, 0x0000);
    fb_res_commit(&h, 7, test_crc32(lod1, sizeof(lod1)));
    fb_blit(&h, 0, 0, 1, 2, 7, 255);
    fb_end(&h);
    assert(kin_mirror_feed_frame(&m, h.bytes, h.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 2U);
    assert(pixel(&m, 0, 0) == 0x001F); /* highest committed LOD (blue) wins */
    assert(pixel(&m, 0, 1) == 0xFFFF);
}

static void test_rgb565a_per_pixel_alpha(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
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
    fb_blit(&f, 0, 0, 1, 1, 1, 255);
    fb_blit(&f, 2, 0, 1, 1, 2, 255);
    fb_blit(&f, 4, 0, 1, 1, 3, 255);
    fb_end(&f);

    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.blits_drawn == 3U);
    assert(pixel(&m, 0, 0) == 0x0000); /* alpha 0 is fully transparent */
    assert(pixel(&m, 2, 0) == 0xF800); /* alpha 255 is opaque red */
    /* alpha 128 over black in 5/6/5: r = 31*128/255 = 15 -> 0x7800. */
    assert(pixel(&m, 4, 0) == 0x7800);
}

static void test_evict_drops_resource(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565, 2);
    fb_res_chunk(&f, 7, 0, pixels, 2);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_end(&f);
    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);

    frame_t g;
    memset(&g, 0, sizeof(g));
    fb_clear(&g, 0x0000);
    fb_blit(&g, 0, 0, 1, 1, 7, 255);
    fb_end(&g);
    assert(kin_mirror_feed_frame(&m, g.bytes, g.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(pixel(&m, 0, 0) == 0xF800); /* committed LOD draws */

    /* EVICT then a cleared frame: the blit misses and the canvas stays black. */
    frame_t h;
    memset(&h, 0, sizeof(h));
    fb_clear(&h, 0x0000);
    fb_res_evict(&h, 7);
    fb_blit(&h, 0, 0, 1, 1, 7, 255);
    fb_end(&h);
    assert(kin_mirror_feed_frame(&m, h.bytes, h.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.blits_missed == 1U);
    assert(pixel(&m, 0, 0) == 0x0000); /* evicted resource draws nothing */
}

static void test_chunk_before_declare_is_noop(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_chunk(&f, 7, 0, pixels, 2); /* no RES_DECLARE seen */
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_blit(&f, 0, 0, 1, 1, 7, 255);
    fb_end(&f);

    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 0U);
    assert(m.stats.blits_missed == 1U);
    assert(pixel(&m, 0, 0) == 0x0000);
}

static void test_chunk_out_of_bounds_is_ignored(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t pixels[4] = {0x00, 0xF8, 0xE0, 0x07};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 2, KDP_RES_FMT_RGB565, 4);
    fb_res_chunk(&f, 7, 100, pixels, 4); /* offset past byte_length */
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_blit(&f, 0, 0, 1, 2, 7, 255);
    fb_end(&f);

    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 0U); /* the write was dropped, LOD stayed empty */
    assert(m.stats.blits_missed == 1U);
}

static void test_resource_persists_across_frames(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565, 2);
    fb_res_chunk(&f, 7, 0, pixels, 2);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_end(&f);
    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);

    /* A later frame blits the resource streamed in an earlier one. */
    frame_t g;
    memset(&g, 0, sizeof(g));
    fb_clear(&g, 0x0000);
    fb_blit(&g, 0, 0, 1, 1, 7, 255);
    fb_end(&g);
    assert(kin_mirror_feed_frame(&m, g.bytes, g.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(pixel(&m, 0, 0) == 0xF800);
}

/* Same resource flow through the transport path (kin_mirror_feed_chunk). */
static void test_resource_via_transport_chunks(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t pixels[8] = {0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00, 0xFF, 0xFF};
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 2, 2, KDP_RES_FMT_RGB565, 8);
    fb_res_chunk(&f, 7, 0, pixels, 8);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_blit(&f, 0, 0, 2, 2, 7, 255);
    fb_end(&f);

    /* Split the frame at a byte boundary; neither half is aligned to an op. */
    size_t split = f.len / 2;
    uint8_t c0[4 + 512];
    uint8_t c1[4 + 512];
    c0[0] = 1U; /* frame_seq */
    c0[1] = 0U; /* chunk_index */
    c0[2] = 2U; /* chunk_count */
    c0[3] = 0U; /* flags: not final */
    memcpy(c0 + 4, f.bytes, split);
    c1[0] = 1U;
    c1[1] = 1U;
    c1[2] = 2U;
    c1[3] = KDP_CHUNK_FLAG_FINAL;
    memcpy(c1 + 4, f.bytes + split, f.len - split);

    assert(kin_mirror_feed_chunk(&m, c0, 4U + split) == KIN_MIRROR_EVENT_NONE);
    assert(kin_mirror_feed_chunk(&m, c1, 4U + (f.len - split)) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.resources_committed == 1U);
    assert(m.stats.blits_drawn == 1U);
    assert(pixel(&m, 1, 1) == 0xFFFF);
}

/* Blit alpha blends with the canvas colour in 5/6/5. */
static void test_blit_alpha_blends(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    static const uint8_t pixels[2] = {0x00, 0xF8}; /* red */
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_res_declare(&f, 7, KDP_RES_KIND_IMAGE, 0, 1, 1, KDP_RES_FMT_RGB565, 2);
    fb_res_chunk(&f, 7, 0, pixels, 2);
    fb_res_commit(&f, 7, test_crc32(pixels, sizeof(pixels)));
    fb_blit(&f, 0, 0, 1, 1, 7, 128);
    fb_end(&f);

    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    /* r = 31*128/255 = 15 -> 0x7800 over black. */
    assert(pixel(&m, 0, 0) == 0x7800);
}

static void test_unknown_resource_blit_is_safe(void) {
    kin_mirror_t m;
    kin_mirror_init(&m);
    frame_t f;
    memset(&f, 0, sizeof(f));
    fb_clear(&f, 0x0000);
    fb_blit(&f, 0, 0, 16, 16, 999, 255); /* never declared */
    fb_end(&f);

    assert(kin_mirror_feed_frame(&m, f.bytes, f.len) == KIN_MIRROR_EVENT_FRAME_RENDERED);
    assert(m.stats.blits_missed == 1U);
    assert(pixel(&m, 0, 0) == 0x0000); /* a missing resource must not blank or corrupt the frame */
}

int main(void) {
    test_blit_committed_rgb565();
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
    printf("kin_mirror resource: 13 tests passed\n");
    return 0;
}
