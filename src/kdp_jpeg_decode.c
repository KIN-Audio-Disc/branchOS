/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Minimal baseline JPEG decoder for KIN cover art.
 *
 * Decodes SOF0 baseline DCT JPEGs into RGB565 pixels.
 * Handles 4:4:4, 4:2:2, and 4:2:0 subsampling.
 * Integer-only arithmetic, no malloc, deterministic.
 */
#include "kdp_jpeg_decode.h"
#include "kin_canvas.h"

#include <string.h>
#ifdef JPEG_DEBUG
#include <stdio.h>
#endif

/* ---- Bit reader ---- */
typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t pos;
    uint8_t left;
    uint8_t acc;
    bool err;
} bits_t;

static void br_init(bits_t *b, const uint8_t *buf, size_t len) {
    b->buf = buf;
    b->len = len;
    b->pos = 0;
    b->left = 0;
    b->acc = 0;
    b->err = false;
}

static uint8_t br_byte(bits_t *b) {
    if (b->pos >= b->len) {
        b->err = true;
        return 0;
    }
    return b->buf[b->pos++];
}

static uint16_t br_u16be(bits_t *b) {
    uint16_t hi = br_byte(b);
    return (hi << 8) | br_byte(b);
}

static uint32_t br_read(bits_t *b, uint8_t n) {
    uint32_t v = 0;
    uint8_t i;
    for (i = 0; i < n; i++) {
        if (b->left == 0) {
            uint8_t c = br_byte(b);
            if (b->err)
                return 0;
            if (c == 0xFF) {
                uint8_t nx = br_byte(b);
                if (b->err)
                    return 0;
                if (nx != 0x00) {
                    b->pos -= 2;
                    b->err = true;
                    return 0;
                }
            }
            b->acc = c;
            b->left = 8;
        }
        v = (v << 1) | ((b->acc >> 7) & 1);
        b->acc <<= 1;
        b->left--;
    }
    return v;
}

/* ---- Huffman decode ---- */

/* ---- Quantization table ---- */
typedef struct {
    uint8_t table[64];
    bool valid;
} quant_t;

/* ---- Component ---- */
typedef struct {
    uint8_t id;
    uint8_t hsamp, vsamp;
    uint8_t qt_id;
    uint8_t dc_ht, ac_ht;
    int16_t dc_pred;
} comp_t;

/* ---- Zigzag order ---- */
static const uint8_t ZZ[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                               12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                               35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                               58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

/* ---- IDCT (integer-only) ---- */
/* Canonical Loeffler 8×8 IDCT (libjpeg jidctint.c, DCT_ISLOW). Verified
 * against the reference: row/column passes produce the correct cosine
 * basis patterns for both DC and AC coefficients. Input q[] are the
 * dequantized DCT coefficients in natural order; output out[] is the
 * centered spatial block in -128..127 (raw JPEG sample minus 128). */

#define IDCT_CONST_BITS 13
#define IDCT_PASS1_BITS 2

#define FIX_0_298631336 2446
#define FIX_0_390180644 3196
#define FIX_0_541196100 4433
#define FIX_0_765366865 6270
#define FIX_0_899976223 7373
#define FIX_1_175875602 9633
#define FIX_1_501321110 12299
#define FIX_1_847759065 15137
#define FIX_1_961570560 16069
#define FIX_2_053119869 16819
#define FIX_2_562915447 20995
#define FIX_3_072711026 25172

/* IDCT multiplication: full-precision 32-bit multiply, NO shift. The
 * CONST_BITS scaling is undone at the output DESCALE stage (libjpeg
 * MULTIPLY16C16 convention). Shifting here would destroy AC precision. */
#define IDCT_MULT(var, constant) ((var) * (constant))

static void idct8(const int16_t q[64], int16_t out[64]) {
    int32_t workspace[64];
    int ctr;

    /* Pass 1: process rows. */
    for (ctr = 0; ctr < 8; ctr++) {
        int32_t *wsptr = workspace + ctr * 8;
        int32_t z1, z2, z3, z4, z5;
        int32_t tmp0, tmp1, tmp2, tmp3;
        int32_t tmp10, tmp11, tmp12, tmp13;

        if (q[ctr * 8 + 1] == 0 && q[ctr * 8 + 2] == 0 && q[ctr * 8 + 3] == 0 &&
            q[ctr * 8 + 4] == 0 && q[ctr * 8 + 5] == 0 && q[ctr * 8 + 6] == 0 &&
            q[ctr * 8 + 7] == 0) {
            int32_t dcval = (int32_t)((uint32_t)q[ctr * 8 + 0] << IDCT_PASS1_BITS);
            wsptr[0] = wsptr[1] = wsptr[2] = wsptr[3] = dcval;
            wsptr[4] = wsptr[5] = wsptr[6] = wsptr[7] = dcval;
            continue;
        }

        /* Even part. */
        z2 = q[ctr * 8 + 2];
        z3 = q[ctr * 8 + 6];
        z1 = IDCT_MULT(z2 + z3, FIX_0_541196100);
        tmp2 = z1 + IDCT_MULT(z3, -FIX_1_847759065);
        tmp3 = z1 + IDCT_MULT(z2, FIX_0_765366865);
        z2 = q[ctr * 8 + 0];
        z3 = q[ctr * 8 + 4];
        tmp0 = (int32_t)((uint32_t)(z2 + z3) << IDCT_CONST_BITS);
        tmp1 = (int32_t)((uint32_t)(z2 - z3) << IDCT_CONST_BITS);
        tmp10 = tmp0 + tmp3;
        tmp13 = tmp0 - tmp3;
        tmp11 = tmp1 + tmp2;
        tmp12 = tmp1 - tmp2;

        /* Odd part. */
        tmp0 = q[ctr * 8 + 7];
        tmp1 = q[ctr * 8 + 5];
        tmp2 = q[ctr * 8 + 3];
        tmp3 = q[ctr * 8 + 1];
        z1 = tmp0 + tmp3;
        z2 = tmp1 + tmp2;
        z3 = tmp0 + tmp2;
        z4 = tmp1 + tmp3;
        z5 = IDCT_MULT(z3 + z4, FIX_1_175875602);
        tmp0 = IDCT_MULT(tmp0, FIX_0_298631336);
        tmp1 = IDCT_MULT(tmp1, FIX_2_053119869);
        tmp2 = IDCT_MULT(tmp2, FIX_3_072711026);
        tmp3 = IDCT_MULT(tmp3, FIX_1_501321110);
        z1 = IDCT_MULT(z1, -FIX_0_899976223);
        z2 = IDCT_MULT(z2, -FIX_2_562915447);
        z3 = IDCT_MULT(z3, -FIX_1_961570560);
        z4 = IDCT_MULT(z4, -FIX_0_390180644);
        z3 += z5;
        z4 += z5;
        tmp0 += z1 + z3;
        tmp1 += z2 + z4;
        tmp2 += z2 + z3;
        tmp3 += z1 + z4;

        /* Final output stage. */
        wsptr[0] = (tmp10 + tmp3 + (1 << (IDCT_CONST_BITS - IDCT_PASS1_BITS - 1))) >>
                   (IDCT_CONST_BITS - IDCT_PASS1_BITS);
        wsptr[7] = (tmp10 - tmp3 + (1 << (IDCT_CONST_BITS - IDCT_PASS1_BITS - 1))) >>
                   (IDCT_CONST_BITS - IDCT_PASS1_BITS);
        wsptr[1] = (tmp11 + tmp2 + (1 << (IDCT_CONST_BITS - IDCT_PASS1_BITS - 1))) >>
                   (IDCT_CONST_BITS - IDCT_PASS1_BITS);
        wsptr[6] = (tmp11 - tmp2 + (1 << (IDCT_CONST_BITS - IDCT_PASS1_BITS - 1))) >>
                   (IDCT_CONST_BITS - IDCT_PASS1_BITS);
        wsptr[2] = (tmp12 + tmp1 + (1 << (IDCT_CONST_BITS - IDCT_PASS1_BITS - 1))) >>
                   (IDCT_CONST_BITS - IDCT_PASS1_BITS);
        wsptr[5] = (tmp12 - tmp1 + (1 << (IDCT_CONST_BITS - IDCT_PASS1_BITS - 1))) >>
                   (IDCT_CONST_BITS - IDCT_PASS1_BITS);
        wsptr[3] = (tmp13 + tmp0 + (1 << (IDCT_CONST_BITS - IDCT_PASS1_BITS - 1))) >>
                   (IDCT_CONST_BITS - IDCT_PASS1_BITS);
        wsptr[4] = (tmp13 - tmp0 + (1 << (IDCT_CONST_BITS - IDCT_PASS1_BITS - 1))) >>
                   (IDCT_CONST_BITS - IDCT_PASS1_BITS);
    }

    /* Pass 2: process columns. */
    for (ctr = 0; ctr < 8; ctr++) {
        int32_t z1, z2, z3, z4, z5;
        int32_t tmp0, tmp1, tmp2, tmp3;
        int32_t tmp10, tmp11, tmp12, tmp13;

        if (workspace[ctr + 8] == 0 && workspace[ctr + 16] == 0 && workspace[ctr + 24] == 0 &&
            workspace[ctr + 32] == 0 && workspace[ctr + 40] == 0 && workspace[ctr + 48] == 0 &&
            workspace[ctr + 56] == 0) {
            int32_t dcval =
                (workspace[ctr] + (1 << (IDCT_PASS1_BITS + 2))) >> (IDCT_PASS1_BITS + 3);
            out[0 * 8 + ctr] = (int16_t)dcval;
            out[1 * 8 + ctr] = (int16_t)dcval;
            out[2 * 8 + ctr] = (int16_t)dcval;
            out[3 * 8 + ctr] = (int16_t)dcval;
            out[4 * 8 + ctr] = (int16_t)dcval;
            out[5 * 8 + ctr] = (int16_t)dcval;
            out[6 * 8 + ctr] = (int16_t)dcval;
            out[7 * 8 + ctr] = (int16_t)dcval;
            continue;
        }

        /* Even part. */
        z2 = workspace[ctr + 16];
        z3 = workspace[ctr + 48];
        z1 = IDCT_MULT(z2 + z3, FIX_0_541196100);
        tmp2 = z1 + IDCT_MULT(z3, -FIX_1_847759065);
        tmp3 = z1 + IDCT_MULT(z2, FIX_0_765366865);
        z2 = workspace[ctr + 0];
        z3 = workspace[ctr + 32];
        tmp0 = (int32_t)((uint32_t)(z2 + z3) << IDCT_CONST_BITS);
        tmp1 = (int32_t)((uint32_t)(z2 - z3) << IDCT_CONST_BITS);
        tmp10 = tmp0 + tmp3;
        tmp13 = tmp0 - tmp3;
        tmp11 = tmp1 + tmp2;
        tmp12 = tmp1 - tmp2;

        /* Odd part. */
        tmp0 = workspace[ctr + 56];
        tmp1 = workspace[ctr + 40];
        tmp2 = workspace[ctr + 24];
        tmp3 = workspace[ctr + 8];
        z1 = tmp0 + tmp3;
        z2 = tmp1 + tmp2;
        z3 = tmp0 + tmp2;
        z4 = tmp1 + tmp3;
        z5 = IDCT_MULT(z3 + z4, FIX_1_175875602);
        tmp0 = IDCT_MULT(tmp0, FIX_0_298631336);
        tmp1 = IDCT_MULT(tmp1, FIX_2_053119869);
        tmp2 = IDCT_MULT(tmp2, FIX_3_072711026);
        tmp3 = IDCT_MULT(tmp3, FIX_1_501321110);
        z1 = IDCT_MULT(z1, -FIX_0_899976223);
        z2 = IDCT_MULT(z2, -FIX_2_562915447);
        z3 = IDCT_MULT(z3, -FIX_1_961570560);
        z4 = IDCT_MULT(z4, -FIX_0_390180644);
        z3 += z5;
        z4 += z5;
        tmp0 += z1 + z3;
        tmp1 += z2 + z4;
        tmp2 += z2 + z3;
        tmp3 += z1 + z4;

        /* Final output stage (undo PASS1_BITS and the /8). */
        out[0 * 8 + ctr] =
            (int16_t)(((tmp10 + tmp3 + (1 << (IDCT_CONST_BITS + IDCT_PASS1_BITS + 2))) >>
                       (IDCT_CONST_BITS + IDCT_PASS1_BITS + 3)));
        out[7 * 8 + ctr] =
            (int16_t)(((tmp10 - tmp3 + (1 << (IDCT_CONST_BITS + IDCT_PASS1_BITS + 2))) >>
                       (IDCT_CONST_BITS + IDCT_PASS1_BITS + 3)));
        out[1 * 8 + ctr] =
            (int16_t)(((tmp11 + tmp2 + (1 << (IDCT_CONST_BITS + IDCT_PASS1_BITS + 2))) >>
                       (IDCT_CONST_BITS + IDCT_PASS1_BITS + 3)));
        out[6 * 8 + ctr] =
            (int16_t)(((tmp11 - tmp2 + (1 << (IDCT_CONST_BITS + IDCT_PASS1_BITS + 2))) >>
                       (IDCT_CONST_BITS + IDCT_PASS1_BITS + 3)));
        out[2 * 8 + ctr] =
            (int16_t)(((tmp12 + tmp1 + (1 << (IDCT_CONST_BITS + IDCT_PASS1_BITS + 2))) >>
                       (IDCT_CONST_BITS + IDCT_PASS1_BITS + 3)));
        out[5 * 8 + ctr] =
            (int16_t)(((tmp12 - tmp1 + (1 << (IDCT_CONST_BITS + IDCT_PASS1_BITS + 2))) >>
                       (IDCT_CONST_BITS + IDCT_PASS1_BITS + 3)));
        out[3 * 8 + ctr] =
            (int16_t)(((tmp13 + tmp0 + (1 << (IDCT_CONST_BITS + IDCT_PASS1_BITS + 2))) >>
                       (IDCT_CONST_BITS + IDCT_PASS1_BITS + 3)));
        out[4 * 8 + ctr] =
            (int16_t)(((tmp13 - tmp0 + (1 << (IDCT_CONST_BITS + IDCT_PASS1_BITS + 2))) >>
                       (IDCT_CONST_BITS + IDCT_PASS1_BITS + 3)));
    }
}

#undef IDCT_MULT

/* ---- YCbCr → RGB565 ---- */
/* Standard BT.601 (JFIF) integer gains: r = y + 1.402*(cr-128),
 * g = y - 0.344*(cb-128) - 0.714*(cr-128), b = y + 1.772*(cb-128)
 * scaled by 256: 359/88/182/454. (Halved gains were a bug: they
 * desaturated chroma by 2x.) */
static inline uint16_t ycbcr565(int y, int cb, int cr) {
    int r = y + ((cr * 359) >> 8);
    int g = y - ((cb * 88) >> 8) - ((cr * 182) >> 8);
    int b = y + ((cb * 454) >> 8);
    if (r < 0)
        r = 0;
    else if (r > 255)
        r = 255;
    if (g < 0)
        g = 0;
    else if (g > 255)
        g = 255;
    if (b < 0)
        b = 0;
    else if (b > 255)
        b = 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

/* ---- Marker helpers ---- */
static bool skip_seg(bits_t *b) {
    uint16_t len = br_u16be(b);
    if (b->err || len < 2)
        return false;
    b->pos += (size_t)(len - 2);
    return !b->err;
}

/* ---- Canonical Huffman table (proper build) ---- */
typedef struct {
    uint8_t counts[16];
    uint16_t symbols[256];
    uint32_t first_code[16]; /* minimum canonical code for each bit length */
    uint16_t val_offset[16]; /* index into symbols[] for first symbol at each bit length */
    uint8_t maxbits;
    bool valid;
} huff_t;

static bool huff_build(huff_t *h, const uint8_t *counts, const uint8_t *syms) {
    uint8_t i;
    uint16_t total = 0;
    uint32_t code = 0;
    memset(h, 0, sizeof(*h));
    for (i = 0; i < 16; i++) {
        h->counts[i] = counts[i];
        if (counts[i] && (i + 1) > h->maxbits)
            h->maxbits = (uint8_t)(i + 1);
    }
    for (i = 0; i < 16; i++) {
        h->first_code[i] = code;
        h->val_offset[i] = total;
        total += counts[i];
        code = (code + counts[i]) << 1;
    }
    if (total > 256)
        return false;
    for (i = 0; i < (uint8_t)total; i++) {
        h->symbols[i] = (uint16_t)syms[i];
    }
    h->valid = true;
    return true;
}

/* Decode one Huffman symbol using canonical code lookup. */
static int huff_sym(const huff_t *h, bits_t *b) {
    uint32_t code = 0;
    uint8_t len;
    for (len = 1; len <= 16; len++) {
        uint32_t bit = br_read(b, 1);
        if (b->err)
            return -1;
        code = (code << 1) | bit;
        if (h->counts[len - 1] != 0) {
            if (code >= h->first_code[len - 1] &&
                code < h->first_code[len - 1] + h->counts[len - 1]) {
                uint16_t idx = h->val_offset[len - 1] + (uint16_t)(code - h->first_code[len - 1]);
                return (int)h->symbols[idx];
            }
        }
    }
    return -1;
}

/* ---- Parse DQT ---- */
static bool parse_dqt(bits_t *b, quant_t qt[4]) {
    uint16_t len = br_u16be(b);
    if (b->err || len < 2)
        return false;
    size_t end = b->pos + (len - 2);
    while (b->pos < end && !b->err) {
        uint8_t pid = br_byte(b);
        uint8_t tid = pid & 0x0F;
        if (tid >= 4)
            return false;
        uint8_t k;
        for (k = 0; k < 64; k++)
            qt[tid].table[k] = br_byte(b);
        qt[tid].valid = true;
    }
    return !b->err;
}

/* ---- Parse DHT ---- */
static bool parse_dht(bits_t *b, huff_t dc[4], huff_t ac[4]) {
    uint16_t len = br_u16be(b);
    if (b->err || len < 2)
        return false;
    size_t end = b->pos + (len - 2);
    while (b->pos < end && !b->err) {
        uint8_t info = br_byte(b);
        uint8_t cls = (info >> 4) & 0x0F;
        uint8_t tid = info & 0x0F;
        if (tid >= 4)
            return false;
        uint8_t counts[16];
        uint8_t syms[256];
        uint8_t total = 0;
        uint8_t i;
        for (i = 0; i < 16; i++) {
            counts[i] = br_byte(b);
            total += counts[i];
        }
        for (i = 0; i < total; i++)
            syms[i] = br_byte(b);
        if (cls == 0) {
            if (!huff_build(&dc[tid], counts, syms))
                return false;
        } else {
            if (!huff_build(&ac[tid], counts, syms))
                return false;
        }
    }
    return !b->err;
}

/* ---- Parse SOF0 ---- */
static bool parse_sof0(bits_t *b, uint16_t *w, uint16_t *h, uint8_t *nc, comp_t comps[3]) {
    uint16_t len = br_u16be(b);
    (void)len;
    uint8_t prec = br_byte(b);
    if (prec != 8)
        return false;
    *h = (uint16_t)br_u16be(b);
    *w = (uint16_t)br_u16be(b);
    *nc = br_byte(b);
    if (*nc > 3)
        return false;
    uint8_t i;
    for (i = 0; i < *nc; i++) {
        comps[i].id = br_byte(b);
        uint8_t samp = br_byte(b);
        comps[i].hsamp = (samp >> 4) & 0x0F;
        comps[i].vsamp = samp & 0x0F;
        /* Sampling factors are counts of blocks per MCU, not arbitrary
         * nibbles; 0 would produce a zero-sized MCU and >4 exceeds the
         * four Y-block slots used by the decoder. */
        if (comps[i].hsamp < 1 || comps[i].hsamp > 4 || comps[i].vsamp < 1 || comps[i].vsamp > 4)
            return false;
        comps[i].qt_id = br_byte(b);
        if (comps[i].qt_id >= 4)
            return false;
        comps[i].dc_pred = 0;
    }
    return !b->err;
}

/* ---- Parse SOS ---- */
static bool parse_sos(bits_t *b, comp_t comps[3], uint8_t nc) {
    uint16_t len = br_u16be(b);
    (void)len;
    uint8_t cnt = br_byte(b);
    if (cnt != nc)
        return false;
    uint8_t i;
    for (i = 0; i < cnt; i++) {
        uint8_t cid = br_byte(b);
        uint8_t sel = br_byte(b);
        /* Selectors index dc[4]/ac[4] later in the block decoder. A legal
         * JPEG selector is 0..3; 4..15 would read past those arrays. */
        if (((sel >> 4) & 0x0F) >= 4 || (sel & 0x0F) >= 4)
            return false;
        uint8_t j;
        for (j = 0; j < 3; j++) {
            if (comps[j].id == cid) {
                comps[j].dc_ht = (sel >> 4) & 0x0F;
                comps[j].ac_ht = sel & 0x0F;
                break;
            }
        }
    }
    (void)br_byte(b); /* Ss */
    (void)br_byte(b); /* Se */
    (void)br_byte(b); /* Ah/Al */
    return !b->err;
}

/* ---- AC block decode ---- */
static bool decode_ac(bits_t *b, const huff_t *h, int16_t blk[64]) {
    uint8_t pos = 1;
    memset(blk, 0, sizeof(int16_t) * 64);
    while (pos < 64) {
        int sym = huff_sym(h, b);
        if (b->err || sym < 0) {
#ifdef JPEG_DEBUG
            fprintf(stderr, "[DEC] AC huff_sym FAIL at pos=%u sym=%d err=%d left=%u pos=%zu\n", pos,
                    sym, b->err, b->left, b->pos);
#endif
            return false;
        }
        if (sym == 0)
            break; /* EOB */
        uint8_t run = (uint8_t)(sym >> 4);
        uint8_t sz = (uint8_t)(sym & 0x0F);
        pos += run;
        if (pos >= 64) {
#ifdef JPEG_DEBUG
            fprintf(stderr, "[DEC] AC pos overflow: run=%u sym=0x%02X pos=%u\n", run, sym, pos);
#endif
            return false;
        }
        uint32_t val = br_read(b, sz);
        if (b->err) {
#ifdef JPEG_DEBUG
            fprintf(stderr, "[DEC] AC br_read FAIL at pos=%u sym=0x%02X sz=%u\n", pos, sym, sz);
#endif
            return false;
        }
        int16_t coeff;
        if (sz > 0 && val < (1U << (sz - 1)))
            coeff = (int16_t)((int)val - ((1 << sz) - 1));
        else
            coeff = (int16_t)val;
        blk[ZZ[pos]] = coeff;
        pos++;
    }
    return true;
}

/* ---- Public: info ---- */
bool kdp_jpeg_info(const uint8_t *jpeg_data, size_t jpeg_size, jpeg_info_t *info) {
    bits_t b;
    if (!jpeg_data || jpeg_size < 4 || !info)
        return false;
    if (jpeg_data[0] != 0xFF || jpeg_data[1] != 0xD8)
        return false;
    br_init(&b, jpeg_data, jpeg_size);
    b.pos = 2;
    while (b.pos < jpeg_size && !b.err) {
        while (b.pos < jpeg_size && b.buf[b.pos] != 0xFF)
            b.pos++;
        if (b.pos >= jpeg_size)
            break;
        uint16_t m = br_u16be(&b);
        if (m == 0xFFD9)
            break;
        if (m == 0xFFD8)
            continue;
        if (m == 0xFFC0) {
            comp_t comps[3];
            uint8_t nc;
            if (parse_sof0(&b, &info->width, &info->height, &nc, comps)) {
                info->components = nc;
                uint8_t mh = 1, mv = 1, i;
                for (i = 0; i < nc; i++) {
                    if (comps[i].hsamp > mh)
                        mh = comps[i].hsamp;
                    if (comps[i].vsamp > mv)
                        mv = comps[i].vsamp;
                }
                info->subsampling = (mh == 2 && mv == 2) ? 2 : (mh == 2 && mv == 1) ? 1 : 0;
                return true;
            }
        }
        if (!skip_seg(&b))
            break;
    }
    return false;
}

/* ---- Public: decode ---- */
bool kdp_jpeg_decode(const uint8_t *jpeg_data, size_t jpeg_size, uint16_t *out, uint16_t stride,
                     uint16_t tw, uint16_t th, jpeg_info_t *info) {
    bits_t b;
    quant_t qt[4];
    huff_t dc[4], ac[4];
    comp_t comps[3];
    uint16_t w = 0, h = 0;
    uint8_t nc = 0, maxh = 1, maxv = 1;
    uint8_t i;
    bool got_sof = false, got_sos = false;

    if (!jpeg_data || jpeg_size < 4 || !out)
        return false;
    if (tw == 0)
        tw = KIN_CANVAS_WIDTH;
    if (th == 0)
        th = KIN_CANVAS_HEIGHT;
    if (stride == 0)
        stride = tw;
    if (jpeg_data[0] != 0xFF || jpeg_data[1] != 0xD8)
        return false;

    memset(qt, 0, sizeof(qt));
    memset(dc, 0, sizeof(dc));
    memset(ac, 0, sizeof(ac));
    memset(comps, 0, sizeof(comps));

    br_init(&b, jpeg_data, jpeg_size);
    b.pos = 2;

    /* Pass 1: parse markers until SOS. */
    while (b.pos < jpeg_size && !b.err) {
        while (b.pos < jpeg_size && b.buf[b.pos] != 0xFF)
            b.pos++;
        if (b.pos >= jpeg_size)
            break;
        uint16_t m = br_u16be(&b);
        if (m == 0xFFD9 || m == 0x0000)
            break;
        if (m == 0xFFD8 || (m >= 0xFFD0 && m <= 0xFFD7))
            continue;
        if (m == 0xFFC0) {
            if (!parse_sof0(&b, &w, &h, &nc, comps))
                return false;
            got_sof = true;
            for (i = 0; i < nc; i++) {
                if (comps[i].hsamp > maxh)
                    maxh = comps[i].hsamp;
                if (comps[i].vsamp > maxv)
                    maxv = comps[i].vsamp;
            }
        } else if (m == 0xFFDB) {
            if (!parse_dqt(&b, qt))
                return false;
        } else if (m == 0xFFC4) {
            if (!parse_dht(&b, dc, ac))
                return false;
        } else if (m == 0xFFDA) {
            if (!parse_sos(&b, comps, nc))
                return false;
            got_sos = true;
            break;
        } else if (!skip_seg(&b)) {
            break;
        }
    }
    if (!got_sof || !got_sos)
        return false;

    if (info) {
        info->width = w;
        info->height = h;
        info->components = nc;
        info->subsampling = (maxh == 2 && maxv == 2) ? 2 : (maxh == 2 && maxv == 1) ? 1 : 0;
    }

    uint16_t mcu_w = (uint16_t)(maxh * 8);
    uint16_t mcu_h = (uint16_t)(maxv * 8);
    uint16_t mcu_cols = (w + mcu_w - 1) / mcu_w;
    uint16_t mcu_rows = (h + mcu_h - 1) / mcu_h;

    /* Y/Cb/Cr MCU block buffers (on stack, bounded). Zero-initialized so
     * partial MCUs (edge blocks, malformed streams) never read garbage. */
    int16_t yblk[4][64] = {{0}}, cbblk[64] = {0}, crblk[64] = {0};
    int16_t pix[64];

    for (uint16_t my = 0; my < mcu_rows; my++) {
        for (uint16_t mx = 0; mx < mcu_cols; mx++) {
            for (i = 0; i < nc; i++)
                comps[i].dc_pred = 0;

            /* Decode each component's blocks. */
            for (i = 0; i < nc; i++) {
                uint8_t hv = comps[i].hsamp;
                uint8_t vv = comps[i].vsamp;
                uint8_t qtid = comps[i].qt_id;
                uint8_t dy, dx;

                for (dy = 0; dy < vv; dy++) {
                    for (dx = 0; dx < hv; dx++) {
                        /* DC */
                        int dc_raw = huff_sym(&dc[comps[i].dc_ht], &b);
                        if (b.err || dc_raw < 0) {
#ifdef JPEG_DEBUG
                            fprintf(stderr,
                                    "[DEC] DC huff_sym FAIL MCU(%u,%u) comp=%d dc_ht=%d err=%d "
                                    "dc_raw=%d\n",
                                    mx, my, i, comps[i].dc_ht, b.err, dc_raw);
#endif
                            return false;
                        }
                        int16_t dc_val = 0;
                        if (dc_raw > 0) {
                            uint32_t v = br_read(&b, (uint8_t)dc_raw);
                            if (b.err)
                                return false;
                            /* JPEG DC difference is range-bounded (dc_raw
                             * <= 11 => |diff| <= 2047), so the explicit
                             * int16_t casts below never truncate. */
                            // NOLINTBEGIN(bugprone-narrowing-conversions)
                            dc_val = (v < (1U << (dc_raw - 1)))
                                         ? (int16_t)(int32_t)((int32_t)v - ((1 << dc_raw) - 1))
                                         : (int16_t)(uint16_t)v;
                            // NOLINTEND(bugprone-narrowing-conversions)
                        }
                        /* DC prediction accumulates within one MCU only
                         * (dc_pred resets each MCU at the top of the loop):
                         * at most 4 diffs of <= 2047, so the int16_t
                         * compound assignment cannot overflow. */
                        // NOLINTNEXTLINE(bugprone-narrowing-conversions)
                        dc_val += comps[i].dc_pred;
                        comps[i].dc_pred = dc_val;

                        /* AC */
                        int16_t acblk[64];
                        if (!decode_ac(&b, &ac[comps[i].ac_ht], acblk))
                            return false;

                        /* Dequantize + zigzag reorder.
                         * acblk[] is in NATURAL order (decode_ac fills
                         * blk[ZZ[pos]]). DQT values arrive in ZIGZAG order
                         * per JPEG spec. So natural position ZZ[z] uses
                         * quantizer qt[z] and lands in qblk[ZZ[z]]. */
                        int16_t qblk[64];
                        uint8_t z;
                        qblk[0] = (int16_t)((int)dc_val * (int)qt[qtid].table[0]);
                        for (z = 1; z < 64; z++) {
                            qblk[ZZ[z]] = (int16_t)((int)acblk[ZZ[z]] * (int)qt[qtid].table[z]);
                        }

                        /* IDCT */
                        idct8(qblk, pix);

                        /* Store into component buffer. */
                        if (i == 0) {
                            uint8_t idx = (uint8_t)(dy * hv + dx);
                            if (idx < 4)
                                memcpy(yblk[idx], pix, sizeof(pix));
                        } else if (i == 1) {
                            memcpy(cbblk, pix, sizeof(pix));
                        } else {
                            memcpy(crblk, pix, sizeof(pix));
                        }
                    }
                }
            }

            /* Convert MCU to RGB565. */
            for (uint16_t py = 0; py < mcu_h; py++) {
                for (uint16_t px = 0; px < mcu_w; px++) {
                    uint16_t sx = (uint16_t)(mx * mcu_w + px);
                    uint16_t sy = (uint16_t)(my * mcu_h + py);
                    if (sx >= w || sy >= h)
                        continue;

                    /* Y from the appropriate sub-block. */
                    uint8_t ybix = 0;
                    if (maxh == 2 && maxv == 2)
                        ybix = (uint8_t)((py / 8) * 2 + (px / 8));
                    else if (maxh == 2)
                        ybix = (uint8_t)(px / 8);
                    else if (maxv == 2)
                        ybix = (uint8_t)(py / 8);
                    if (ybix > 3)
                        ybix = 3;
                    int yv = (int)yblk[ybix][(py & 7) * 8 + (px & 7)] + 128;
                    /* The IDCT outputs centered samples (Y-128, Cb-128,
                     * Cr-128); add 128 to recover the 0..255 JFIF range. */

                    /* Chroma: subsampled position. */
                    uint8_t cy = (uint8_t)(py / maxv);
                    uint8_t cx = (uint8_t)(px / maxh);
                    if (cy > 7)
                        cy = 7;
                    if (cx > 7)
                        cx = 7;
                    int cbv = (nc > 1) ? ((int)cbblk[cy * 8 + cx] + 128) : 128;
                    int crv = (nc > 2) ? ((int)crblk[cy * 8 + cx] + 128) : 128;

                    if (yv < 0)
                        yv = 0;
                    else if (yv > 255)
                        yv = 255;
                    if (cbv < 0)
                        cbv = 0;
                    else if (cbv > 255)
                        cbv = 255;
                    if (crv < 0)
                        crv = 0;
                    else if (crv > 255)
                        crv = 255;

                    uint16_t rgb = ycbcr565(yv, cbv - 128, crv - 128);

                    uint16_t dx, dy;
                    if (tw == w && th == h) {
                        dx = sx;
                        dy = sy;
                    } else {
                        dx = (uint16_t)((uint32_t)sx * (uint32_t)tw / (uint32_t)w);
                        dy = (uint16_t)((uint32_t)sy * (uint32_t)th / (uint32_t)h);
                    }
                    if (dx < tw && dy < th) {
                        out[(size_t)dy * stride + dx] = rgb;
                    }
                }
            }
        }
    }
    return !b.err;
}
