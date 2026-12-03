/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * KDP fixture builder.
 *
 * Generates the conformance corpus under tests/fixtures/kdp/ from the REAL
 * encoder (src/kdp_encoder.c) and the REAL length table (src/kdp_protocol.h).
 *
 * For every scenario it:
 *   1. encodes one display list with kdp_encode_* into a raw frame
 *      (tests/fixtures/kdp/frames/<name>.kdp),
 *   2. chunks the frame with kdp_transport (payload_capacity = 240, the
 *      post-MTU-negotiation capacity) into a stream
 *      (tests/fixtures/kdp/streams/<name>.kdp),
 *   3. walks the frame with kdp_op_payload_length() and writes a canonical
 *      text dump (tests/fixtures/kdp/<name>.dump). tools/kdp_fixtures.py
 *      turns the dump into the <name>.json oracle for non-C clients, and
 *      tests/test_kdp_fixtures.c compares its own walk against the dump.
 *
 * The dump is the single source of truth: C test and JSON oracle both
 * derive from it, so the C reference decoder is what every client must
 * match byte-for-byte.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kdp_encoder.h"
#include "kdp_transport.h"
#include "kdp_fixture_dump.h"

#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const char *out_root = "tests/fixtures/kdp";

static int write_file(const char *name, const uint8_t *data, size_t length) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", out_root, name);
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    if (length > 0 && fwrite(data, 1, length, f) != length) {
        fclose(f);
        return 1;
    }
    fclose(f);
    return 0;
}

/* ── canonical dump emitter ────────────────────────────────────────
 * Provided by kdp_fixture_dump.h (single source of truth).
 */

/* ── scenario table ─────────────────────────────────────────────────────── */

typedef struct {
    const char *name;
    size_t frame_capacity;
    uint8_t frame[1536];
    size_t frame_length;
} scenario_t;

static int build_shapes(scenario_t *s) {
    kdp_encoder_t enc;
    kdp_encoder_init(&enc, s->frame, sizeof(s->frame));
    kdp_encode_clear(&enc, kdp_rgb565(0x00, 0x00, 0x00));
    kdp_encode_clip(&enc, 4, 4, 232, 232);
    kdp_encode_rect(&enc, 10, 10, 80, 40, kdp_rgb565(0xFF, 0x40, 0x00));
    kdp_encode_rect_round(&enc, 100, 10, 80, 40, kdp_rgb565(0x00, 0xAA, 0x40), 8);
    kdp_encode_circle(&enc, 60, 140, 36, kdp_rgb565(0x00, 0x60, 0xFF));
    kdp_encode_line(&enc, 0, 0, 239, 239, 3, kdp_rgb565(0xFF, 0xFF, 0xFF));
    kdp_encode_clip_reset(&enc);
    kdp_encode_end_frame(&enc);
    if (!kdp_encoder_ok(&enc)) {
        return 1;
    }
    s->frame_length = kdp_encoder_length(&enc);
    return 0;
}

static int build_text_fallback(scenario_t *s) {
    kdp_encoder_t enc;
    static const char family[] = "KIN Sans";
    static const char label[] = "KIN \xe2\x99\xab"; /* "KIN ♫" */
    kdp_encoder_init(&enc, s->frame, sizeof(s->frame));
    kdp_encode_font_face(&enc, 0, KDP_FONT_FLAG_HAS_ATLAS, 700, KDP_FONT_FALLBACK_SYSTEM, family,
                         sizeof(family) - 1);
    kdp_encode_text_run(&enc, 12, 200, 0, (uint8_t)KDP_TEXT_SIZE_DRAWABLE,
                        kdp_rgb565(0xFF, 0xFF, 0xFF), label, sizeof(label) - 1);
    kdp_encode_end_frame(&enc);
    if (!kdp_encoder_ok(&enc)) {
        return 1;
    }
    s->frame_length = kdp_encoder_length(&enc);
    return 0;
}

static int build_multi_chunk(scenario_t *s) {
    /* 25 rects ≈ 25*11 + 2 + 1 = 278 bytes > 240-byte payload capacity. */
    kdp_encoder_t enc;
    kdp_encoder_init(&enc, s->frame, sizeof(s->frame));
    kdp_encode_clear(&enc, kdp_rgb565(0x11, 0x22, 0x33));
    for (unsigned i = 0; i < 25; i++) {
        kdp_encode_rect(&enc, (int16_t)(i * 9), (int16_t)(i * 7), 60, 40,
                        kdp_rgb565((uint8_t)(i * 9), 0x40, 0x80));
    }
    kdp_encode_end_frame(&enc);
    if (!kdp_encoder_ok(&enc)) {
        return 1;
    }
    s->frame_length = kdp_encoder_length(&enc);
    return 0;
}

static int build_progressive(scenario_t *s) {
    kdp_encoder_t enc;
    static const uint8_t lod0_pixels[] = {0x00, 0xF0, 0x0F, 0xFF, 0xAA, 0x55, 0x11, 0xEE};
    static const uint8_t lod1_pixels[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
    kdp_encoder_init(&enc, s->frame, sizeof(s->frame));
    kdp_encode_clear(&enc, kdp_rgb565(0x00, 0x00, 0x00));
    kdp_encode_res_declare(&enc, 7, KDP_RES_KIND_IMAGE, 0, 32, 32, KDP_RES_FMT_RGB565,
                           (uint32_t)sizeof(lod0_pixels));
    kdp_encode_res_chunk(&enc, 7, 0, lod0_pixels, (uint16_t)sizeof(lod0_pixels));
    kdp_encode_res_commit(&enc, 7, 0x12345678U);
    kdp_encode_image(&enc, 7, 8, 8, 32, 32, 0U, 0U, 0U, 255);
    /* LOD 1 declared and partially streamed, never committed. */
    kdp_encode_res_declare(&enc, 7, KDP_RES_KIND_IMAGE, 1, 240, 240, KDP_RES_FMT_JPEG, 18000U);
    kdp_encode_res_chunk(&enc, 7, 0, lod1_pixels, (uint16_t)sizeof(lod1_pixels));
    kdp_encode_image(&enc, 7, 8, 8, 32, 32, 0U, 0U, 0U, 255);
    kdp_encode_end_frame(&enc);
    if (!kdp_encoder_ok(&enc)) {
        return 1;
    }
    s->frame_length = kdp_encoder_length(&enc);
    return 0;
}

/*
 * The recovery signal lives in an op, not in the chunk header. This fixture
 * is the wire shape the device emits for a CHECKPOINT|RESYNC answer: the
 * reserved FONT_FACE op first, then ordinary ops, then END_FRAME. Its header
 * flags stay 0, so the signal bytes are inside the payload-only CRC.
 */
static int build_checkpoint(scenario_t *s) {
    kdp_encoder_t enc;
    const uint8_t sync_flags =
        (uint8_t)(KDP_FONT_FLAG_CHECKPOINT | KDP_FONT_FLAG_RESYNC);

    kdp_encoder_init(&enc, s->frame, sizeof(s->frame));
    kdp_encode_font_face(&enc, KDP_SYNC_FONT_ID, sync_flags, 0U, KDP_FONT_FALLBACK_SYSTEM, "",
                         0U);
    kdp_encode_clear(&enc, kdp_rgb565(0x10, 0x20, 0x30));
    kdp_encode_rect(&enc, 12, 12, 100, 100, kdp_rgb565(0xFF, 0x00, 0x80));
    kdp_encode_end_frame(&enc);
    if (!kdp_encoder_ok(&enc)) {
        return 1;
    }
    s->frame_length = kdp_encoder_length(&enc);
    return 0;
}

static int build_extension_skip(scenario_t *s, uint8_t frame_seq) {
    kdp_encoder_t enc;
    static const uint8_t ext_payload[] = {0xDE, 0xAD, 0xBE, 0xEF};
    kdp_encoder_init(&enc, s->frame, sizeof(s->frame));
    /*
     * The frame's OWN header must be the header that ships, byte for byte,
     * because a flagged frame's CRC covers those six bytes. That includes
     * frame_seq: the transport stamps its own counter into byte 1 of every
     * chunk header (src/kdp_transport.c), so the encoder is told the seq this
     * frame will be carried at - the documented use of
     * kdp_encoder_set_frame_seq(), which applies to the next reset().
     *
     * This is what the pin's writer does too: kdp_frame_begin(writer, buf, cap,
     * frame_seq, flags) takes the seq as an argument because the header the
     * writer CRCs from is the header the frame ships with
     * (third_party/kin-engines/kdp/include/kdp_frame.h).
     */
    kdp_encoder_set_frame_seq(&enc, frame_seq);
    kdp_encoder_reset(&enc);
    /*
     * This is the one fixture whose frame declares the extension dialect.
     * kdp_encode_extension() emits the flagged 1+n shape, so the frame header
     * must say so or the flag-clear walk refuses the 0xE7 row by name.
     *
     * The flags byte is written BEFORE kdp_encode_end_frame(), not after, and
     * that ordering is the whole point: the END_FRAME CRC starts at
     * KDP_CRC_OFFSET(header flags), i.e. 6 for a flag-clear frame and 0 for a
     * flagged one, so a flagged frame's CRC covers its 6-byte header too.
     * Stamping 0x01 into the header after the CRC was computed stored the
     * flag-clear (payload-only) CRC 0xC6E0 under a header claiming the flagged
     * walk, where a pin-conformant peer computes 0x004A and rejects the frame
     * KDP_FRAME_BAD_CRC. s->frame is the encoder's buffer
     * (kdp_encoder_init(&enc, s->frame, ...)), so this is the header byte the
     * encoder CRCs from; the encoder has no dialect setter and this is the one
     * caller that needs one.
     */
    s->frame[KDP_FRAME_HDR_FLAGS] = (uint8_t)KDP_FLAG_EXTENSIONS;
    kdp_encode_clear(&enc, kdp_rgb565(0x00, 0x00, 0x00));
    /*
     * Unknown opcodes only: 0xE7 with a payload and 0xF2 empty. A KNOWN
     * extension would carry its table payload bytes in the flag-clear walk, so
     * input_desc (0xC0) with a 4-byte payload would be refused by the table's
     * 5-byte check - the point of this scenario is "an op this decoder does not
     * know", which is exactly what the flagged walk skips by its length byte.
     */
    kdp_encode_extension(&enc, 0xE7, ext_payload, sizeof(ext_payload));
    kdp_encode_rect(&enc, 20, 20, 60, 60, kdp_rgb565(0xFF, 0x00, 0x00));
    kdp_encode_extension(&enc, 0xF2, NULL, 0);
    kdp_encode_end_frame(&enc);
    if (!kdp_encoder_ok(&enc)) {
        return 1;
    }
    s->frame_length = kdp_encoder_length(&enc);
    return 0;
}

/* ── stream emission ────────────────────────────────────────────────────── */

typedef struct {
    const char *name;
    uint8_t chunk[512];
    size_t chunk_length;
    uint8_t seq;
    uint8_t index;
    uint8_t count;
    uint8_t flags;
} stream_chunk_t;

static int drain_transport(kdp_transport_t *transport, stream_chunk_t *out, size_t *out_count) {
    size_t n = 0;
    while (kdp_transport_busy(transport)) {
        size_t got = 0;
        if (!kdp_transport_next_chunk(transport, out[n].chunk, sizeof(out[n].chunk), &got)) {
            return 1;
        }
        if (n + 1 > 8) {
            return 1; /* scenarios never need more than 8 chunks */
        }
        out[n].chunk_length = got;
        /* Wire header: version, frame_seq, chunk_index, chunk_count, flags,
         * reserved (src/kdp_transport.c). */
        out[n].seq = out[n].chunk[1];
        out[n].index = out[n].chunk[2];
        out[n].count = out[n].chunk[3];
        out[n].flags = out[n].chunk[4];
        n++;
    }
    *out_count = n;
    return 0;
}

/*
 * The encoder's six-byte header IS the wire frame header, and the transport
 * writes that same header per chunk, so frames/ and streams/ carry OPS ONLY -
 * the rule src/kdp_stream.c applies on the device path. The encoder's header
 * byte stays readable in `s->frame` for the walk, which is how a dump knows
 * which dialect its frame uses.
 */
static const uint8_t *ops_of(const scenario_t *s, size_t *length) {
    if (s->frame_length <= (size_t)KDP_FRAME_HEADER_SIZE) {
        *length = 0U;
        return s->frame + s->frame_length;
    }
    *length = s->frame_length - (size_t)KDP_FRAME_HEADER_SIZE;
    return s->frame + KDP_FRAME_HEADER_SIZE;
}

static int chunk_frame(const uint8_t *ops, size_t length, uint8_t flags, stream_chunk_t *out,
                       size_t *out_count) {
    kdp_transport_t tx;
    kdp_transport_init(&tx, 240);
    if (!kdp_transport_submit(&tx, ops, length, flags)) {
        return 1;
    }
    return drain_transport(&tx, out, out_count);
}

static int write_stream(const char *name, const stream_chunk_t *chunks, size_t count) {
    uint8_t stream[4096];
    size_t used = 0;
    for (size_t i = 0; i < count; i++) {
        /* Container framing only: u16 LE payload length, then the chunk's
         * wire bytes (4-byte header + payload) untouched. */
        stream[used++] = (uint8_t)(chunks[i].chunk_length & 0xFFU);
        stream[used++] = (uint8_t)(chunks[i].chunk_length >> 8);
        memcpy(stream + used, chunks[i].chunk, chunks[i].chunk_length);
        used += chunks[i].chunk_length;
    }
    return write_file(name, stream, used);
}

/* ── main ───────────────────────────────────────────────────────────────── */

int main(int argc, char **argv) {
    if (argc > 1) {
        out_root = argv[1];
    }

    static scenario_t scenarios[6];
    size_t scenario_count = 0;

    if (build_shapes(&scenarios[0]) || build_text_fallback(&scenarios[1]) ||
        build_multi_chunk(&scenarios[2]) || build_progressive(&scenarios[3]) ||
        build_checkpoint(&scenarios[4]) ||
        /* A fresh transport stamps seq 1 into the first frame it submits, so
         * extension_skip's own stream carries it at seq 1. */
        build_extension_skip(&scenarios[5], 1U)) {
        fprintf(stderr, "scenario encode failed\n");
        return 1;
    }
    scenario_count = 6;
    static const char *scenario_names[6] = {"shapes",          "text_fallback", "multi_chunk",
                                            "progressive",    "checkpoint",    "extension_skip"};
    for (size_t i = 0; i < scenario_count; i++) {
        scenarios[i].name = scenario_names[i];
    }

    for (size_t i = 0; i < scenario_count; i++) {
        scenario_t *s = &scenarios[i];
        char frame_path[512];
        char dump_path[512];

        snprintf(frame_path, sizeof(frame_path), "frames/%s.kdp", s->name);
        snprintf(dump_path, sizeof(dump_path), "%s.dump", s->name);
        size_t ops_length = 0U;
        const uint8_t *ops = ops_of(s, &ops_length);
        if (write_file(frame_path, ops, ops_length)) {
            return 1;
        }

        char dump[16384];
        size_t dump_used = kdp_dump_full(dump, sizeof(dump), s->frame, s->frame_length, s->name);

        stream_chunk_t chunks[8];
        size_t chunk_count = 0;
        if (chunk_frame(ops, ops_length, s->frame[KDP_FRAME_HDR_FLAGS], chunks, &chunk_count)) {
            fprintf(stderr, "chunking failed for %s\n", s->name);
            return 1;
        }
        /* Stream meta from the wire bytes themselves: seq/count from the
         * first chunk header, completeness from chunk_index + 1 == chunk_count
         * on the last chunk (the header has no FINAL bit). */
        dump_used = kdp_dump_append(dump, sizeof(dump), dump_used, "# stream seq=%u chunks=%u complete=%u\n",
                                    chunks[0].chunk[1], chunks[0].chunk[3],
                                    chunks[chunk_count - 1].chunk[2] + 1U ==
                                            chunks[chunk_count - 1].chunk[3]
                                        ? 1
                                        : 0);
        if (write_file(dump_path, (const uint8_t *)dump, dump_used)) {
            return 1;
        }
        char stream_path[512];
        snprintf(stream_path, sizeof(stream_path), "streams/%s.kdp", s->name);
        if (write_stream(stream_path, chunks, chunk_count)) {
            return 1;
        }
    }

    /* drop_stale: both frames come from ONE transport so the wire seqs
     * differ (submit increments frame_seq): A -> seq 1, B -> seq 2. The
     * interleave A0(1) B0(2) B1(2) A1(1) exercises the reassembly
     * rule "seq mismatch discards the partial frame": only B completes. */
    {
        scenario_t *a = &scenarios[2]; /* multi_chunk, 2+ chunks */
        /* extension_skip is carried HERE at seq 2, not at the seq 1 it has in
         * its own stream, so it is encoded again for this use: a flagged
         * frame's CRC covers the header, frame_seq included, so the seq-2 copy
         * differs from scenarios[4] in exactly that header byte and the two CRC
         * bytes. Reusing the seq-1 bytes here would ship a frame whose CRC only
         * verifies if the client canonicalises the seq - which no pin-conformant
         * peer does (third_party/kin-engines/kdp/src/frame.c CRCs from
         * KDP_CRC_OFFSET(flags) over the header it was handed). */
        static scenario_t b_at_seq_2;
        scenario_t *b = &b_at_seq_2;
        stream_chunk_t ca[8], cb[8];
        size_t na = 0, nb = 0;
        kdp_transport_t tx;
        kdp_transport_init(&tx, 240);
        if (build_extension_skip(b, 2U)) {
            fprintf(stderr, "drop_stale flagged frame encode failed\n");
            return 1;
        }
        size_t a_ops_length = 0U;
        size_t b_ops_length = 0U;
        const uint8_t *a_ops = ops_of(a, &a_ops_length);
        const uint8_t *b_ops = ops_of(b, &b_ops_length);
        if (!kdp_transport_submit(&tx, a_ops, a_ops_length, a->frame[KDP_FRAME_HDR_FLAGS]) ||
            drain_transport(&tx, ca, &na) || na < 2 ||
            !kdp_transport_submit(&tx, b_ops, b_ops_length, b->frame[KDP_FRAME_HDR_FLAGS]) ||
            drain_transport(&tx, cb, &nb) || nb < 1) {
            fprintf(stderr, "drop_stale chunking failed\n");
            return 1;
        }
        /* The corpus's frame file for this scenario is B as it actually ships
         * (seq 2 + its own CRC), which is the completed frame clients decode. */
        if (write_file("frames/drop_stale.kdp", b_ops, b_ops_length)) {
            return 1;
        }
        stream_chunk_t mix[16];
        size_t n = 0;
        mix[n++] = ca[0];
        for (size_t i = 0; i < nb; i++) {
            mix[n++] = cb[i];
        }
        mix[n++] = ca[1];
        if (write_stream("streams/drop_stale.kdp", mix, n)) {
            return 1;
        }
        /* Canonical dump documents the completed frame and BOTH streams:
         * seq 1 (two chunks, A0+A1) never completes, seq 2 completes. */
        char dump[16384];
        size_t dump_used =
            kdp_dump_full(dump, sizeof(dump), b->frame, b->frame_length, "drop_stale (completed frame)");
        dump_used = kdp_dump_append(dump, sizeof(dump), dump_used, "# stream seq=%u chunks=%u complete=0\n",
                                    ca[0].chunk[1], ca[0].chunk[3]);
        dump_used = kdp_dump_append(dump, sizeof(dump), dump_used, "# stream seq=%u chunks=%u complete=1\n",
                                    cb[0].chunk[1], cb[0].chunk[3]);
        dump_used = kdp_dump_append(dump, sizeof(dump), dump_used,
                                    "# drop_stale: A0 (seq 1, partial) arrives, B0 (seq 2) discards it, "
                                    "B's last chunk (seq 2) completes, trailing A1 (seq 1) is stale\n");
        if (write_file("drop_stale.dump", (const uint8_t *)dump, dump_used)) {
            return 1;
        }
    }

    printf("kdp fixtures: %zu scenarios written under %s\n", scenario_count, out_root);
    return 0;
}
