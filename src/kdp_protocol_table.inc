/* SPDX-License-Identifier: BSD-3-Clause */
/* GENERATED from tools/check_generated.py - do not edit by hand.
 *
 * Provenance: the wire op surface below is derived from the vendored
 * kin-graphics tree third_party/kin-graphics/, pinned commit
 * 7d3f2cb3d47c3b4c7fa04cb2c63058b7a5aacc3e (third_party/PINS.json), and from nothing
 * else. The two pinned inputs are
 *
 *   kdp/ops/ops.json
 *   kdp/ops/generated/ops_layout.inc
 *
 * cross-checked against the GFX_OP_* opcodes and framing constants in
 * kdp/ops/generated/ops_wire.h. Upstream generates that header from the
 * same ops.json, so this file is a projection of the pinned KDP authority,
 * never a second opinion about it.
 *
 * Regenerate with:
 *
 *     python3 tools/check_generated.py --write
 *
 * and verify with:
 *
 *     python3 tools/check_generated.py
 *
 * Pin: 7d3f2cb3d47c - 35 wire ops.
 *
 * The pinned table spells its opcodes GFX_OP_*; this repository spells them
 * KDP_OP_*. That is a rename of the pin's own names (KDP_OP_CD_DISC is
 * GFX_OP_CD_DISC and nothing else).
 * #included by src/kdp_protocol.h (firmware) and desktop/kdp_decoder.h
 * (desktop client): one table, shared by both ends of the wire.
 *
 * Core opcodes 0x00-0xBF keep their frozen lengths in both dialect walks.
 * KDP v0.0.1 declares the extension walk in the pin: header flags bit 0 makes
 * 0xC0+ ops carry a generated u8 payload length, checked against the table for
 * a known op and used to skip an unknown one. With the bit clear the extension
 * range is CLOSED. kdp_op_payload_length_dialect() implements both walks;
 * kdp_frame_op_payload_length() reads the flag from a 6-byte frame header.
 * The four-argument kdp_op_payload_length() is the legacy flagged-channel
 * wrapper this template's existing clients still call.
 *
 * No C source in this repository spells a payload length, a field offset, a CRC
 * range, a record id or a wire version: they are projected from the same rows
 * (KDP_OP_<NAME>_PAYLOAD, KDP_OP_<NAME>_<FIELD>_OFF, KDP_CRC_OFFSET,
 * KDP_RECORD_<NAME>_ID_<FIELD> and KDP_OP_<NAME>_FIELD_COUNT), and each of
 * them is cross-checked name by name against the pin's own GFX_OP_*_PAYLOAD /
 * _OFF / _FIELD_COUNT / _ID_* macros, so a derivation that disagrees with the
 * pin's generator fails by name instead of writing a different wire.
 *
 * A record op (blob kind TLV: `state_core`, `state_host`, and whatever carries
 * an IMU or a world state later) has no fixed fields and no in-payload length:
 * its extent IS the flagged walk's u8 length byte. kdp_record_next() walks
 * it, skips an id the table does not declare by that id's own width, and
 * refuses a known id whose declared width disagrees with the table.
 */
#ifndef AP510_KDP_PROTOCOL_TABLE_INC
#define AP510_KDP_PROTOCOL_TABLE_INC

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    /* --- core drawing, 0x00-0x3F ------------------------------------------------------------- */
    KDP_OP_END_FRAME = 0x00,      /* u16 crc16 */
    KDP_OP_CLEAR = 0x01,          /* u16 colour */
    KDP_OP_STYLE = 0x0C,          /* u8 mask, u8 fill_r, u8 fill_g, u8 fill_b, u8 fill_a, u8 stroke_r, u8 stroke_g, u8 stroke_b, u8 stroke_a, u8 text_r, u8 text_g, u8 text_b, u8 text_a, u8 stroke_weight, u8 text_stroke_weight, u8 cap, u8 join, u8 blend */
    KDP_OP_RECT = 0x13,           /* i16 x, i16 y, u16 w, u16 h, u8 radius */
    KDP_OP_LINE = 0x10,           /* i16 x0, i16 y0, i16 x1, i16 y1 */
    KDP_OP_TRIANGLE = 0x11,       /* i16 x0, i16 y0, i16 x1, i16 y1, i16 x2, i16 y2 */
    KDP_OP_GRADIENT_LINEAR = 0x09, /* i16 x0, i16 y0, i16 x1, i16 y1, u8 count, u8 reserved, stops stops */
    KDP_OP_GRADIENT_RADIAL = 0x0A, /* i16 cx, i16 cy, u16 r, u8 count, u8 reserved, stops stops */
    KDP_OP_CD_DISC = 0x12,        /* i16 cx, i16 cy, u16 radius, u16 phase, u16 light, u8 gain, u8 flags, u8 seed */

    /* --- render state, 0x40-0x7F ------------------------------------------------------------- */
    KDP_OP_CLIP = 0x40,           /* i16 x, i16 y, u16 w, u16 h */
    KDP_OP_CLIP_RESET = 0x41,     /* no payload */
    KDP_OP_TRANSFORM = 0x43,      /* blob matrix36 */
    KDP_OP_TRANSFORM_RESET = 0x44, /* no payload */
    KDP_OP_PUSH = 0x45,           /* no payload */
    KDP_OP_POP = 0x46,            /* no payload */
    KDP_OP_RING = 0x4B,           /* i16 cx, i16 cy, u16 r */
    KDP_OP_ARC = 0x4C,            /* i16 cx, i16 cy, u16 r, u16 ang0, u16 ang1 */
    KDP_OP_ELLIPSE = 0x4D,        /* i16 cx, i16 cy, u16 rx, u16 ry */
    KDP_OP_POLYGON = 0x4E,        /* u8 count, blob verts */
    KDP_OP_CURVE = 0x4F,          /* u8 kind, u8 closed, u8 tol, u8 count, blob pts */

    /* --- resource streaming, 0x80-0xBF ------------------------------------------------------- */
    KDP_OP_RES_DECLARE = 0x80,    /* u16 res, u8 kind, u8 lod, u16 w, u16 h, u8 fmt, u32 bytes */
    KDP_OP_RES_CHUNK = 0x81,      /* u16 res, u32 offset, u16 n, blob data */
    KDP_OP_RES_COMMIT = 0x82,     /* u16 res, u32 crc32 */
    KDP_OP_RES_EVICT = 0x83,      /* u16 res */
    KDP_OP_FONT_FACE = 0x84,      /* u8 font, u8 flags, u16 weight, u8 fallback, u8 n, blob name */

    /* --- extension range, 0xC0-0xFF ---------------------------------------------------------- */
    KDP_OP_INPUT_DESC = 0xC0,     /* u8 encoders, u8 buttons, u8 flags, u16 encoder_resolution */
    KDP_OP_INPUT_STATE = 0xC1,    /* u8 enc, i16 position, u8 pressed_mask, u8 last_btn_seq */
    KDP_OP_TEXT = 0xD0,           /* i16 x, i16 y, u16 angle_bam16, u16 em_q8, u8 font, u8 align, u8 n, i16 tracking_q8, i16 word_q8, u8 flags, blob utf8 */
    KDP_OP_TEXT_SHADOW = 0xD5,    /* u8 enable, u8 colour, u8 opacity, u8 reserved, u16 angle_bam16, i16 distance_q8, u16 blur_q8, i16 grow_q8 */
    KDP_OP_POINT = 0xD2,          /* i16 x, i16 y */
    KDP_OP_COVERAGE_BLIT = 0xD3,  /* i16 x, i16 y, u16 w, u16 h, u16 stride, u16 n, u8 ink, blob cov */
    KDP_OP_IMAGE = 0xD4,          /* u16 res, i16 x, i16 y, u16 w, u16 h, u16 angle, u8 flags, u8 dither, u8 alpha */
    KDP_OP_STATE_CORE = 0xCD,     /* no payload */
    KDP_OP_STATE_HOST = 0xCB,     /* no payload */
    KDP_OP_MOTION_STATE = 0xCF,   /* no payload */

} kdp_opcode_t;

/* The pinned extension-range rows above are the table half of the flag-aware
 * walk below: their payload bytes are the lengths a flagged frame must declare. */

/*
 * Fixed payload bytes per wire op, exactly as the pin's own generator declares
 * them (its GFX_OP_<NAME>_PAYLOAD macros). The op's blob, when it has one, is
 * EXTRA. A producer that reserves or a decoder that steps one of these instead of
 * a literal follows the table: a row that grows moves the macro, not the caller.
 */
#define KDP_OP_END_FRAME_PAYLOAD 2U
#define KDP_OP_CLEAR_PAYLOAD 2U
#define KDP_OP_STYLE_PAYLOAD 18U
#define KDP_OP_RECT_PAYLOAD 9U
#define KDP_OP_LINE_PAYLOAD 8U
#define KDP_OP_TRIANGLE_PAYLOAD 12U
#define KDP_OP_GRADIENT_LINEAR_PAYLOAD 10U
#define KDP_OP_GRADIENT_RADIAL_PAYLOAD 8U
#define KDP_OP_CD_DISC_PAYLOAD 13U
#define KDP_OP_CLIP_PAYLOAD 8U
#define KDP_OP_CLIP_RESET_PAYLOAD 0U
#define KDP_OP_TRANSFORM_PAYLOAD 0U
#define KDP_OP_TRANSFORM_RESET_PAYLOAD 0U
#define KDP_OP_PUSH_PAYLOAD 0U
#define KDP_OP_POP_PAYLOAD 0U
#define KDP_OP_RING_PAYLOAD 6U
#define KDP_OP_ARC_PAYLOAD 10U
#define KDP_OP_ELLIPSE_PAYLOAD 8U
#define KDP_OP_POLYGON_PAYLOAD 1U
#define KDP_OP_CURVE_PAYLOAD 4U
#define KDP_OP_RES_DECLARE_PAYLOAD 13U
#define KDP_OP_RES_CHUNK_PAYLOAD 8U
#define KDP_OP_RES_COMMIT_PAYLOAD 6U
#define KDP_OP_RES_EVICT_PAYLOAD 2U
#define KDP_OP_FONT_FACE_PAYLOAD 6U
#define KDP_OP_INPUT_DESC_PAYLOAD 5U
#define KDP_OP_INPUT_STATE_PAYLOAD 5U
#define KDP_OP_TEXT_PAYLOAD 16U
#define KDP_OP_TEXT_SHADOW_PAYLOAD 12U
#define KDP_OP_POINT_PAYLOAD 4U
#define KDP_OP_COVERAGE_BLIT_PAYLOAD 13U
#define KDP_OP_IMAGE_PAYLOAD 15U
#define KDP_OP_STATE_CORE_PAYLOAD 0U
#define KDP_OP_STATE_HOST_PAYLOAD 0U
#define KDP_OP_MOTION_STATE_PAYLOAD 0U

/* The flagged walk's length byte is a u8, so a payload it describes can never
 * exceed this. It is the only wire-level cap on a variable payload, and it
 * comes from the wire's own length byte rather than a producer's guess: a
 * comment bounded by it (a record's extent, a text run's byte count) is capped
 * by the same number the wire is. */
#define KDP_WIRE_EXT_PAYLOAD_MAX 255U

/*
 * A fixed field's byte offset inside its op's payload, one macro per layout
 * field, in the pin's own field-name spelling. A blob entry (stops, verts, utf8,
 * ...) has no fixed width and takes no offset.
 */
#define KDP_OP_END_FRAME_CRC16_OFF 0U
#define KDP_OP_CLEAR_COLOUR_OFF 0U
#define KDP_OP_STYLE_MASK_OFF 0U
#define KDP_OP_STYLE_FILL_R_OFF 1U
#define KDP_OP_STYLE_FILL_G_OFF 2U
#define KDP_OP_STYLE_FILL_B_OFF 3U
#define KDP_OP_STYLE_FILL_A_OFF 4U
#define KDP_OP_STYLE_STROKE_R_OFF 5U
#define KDP_OP_STYLE_STROKE_G_OFF 6U
#define KDP_OP_STYLE_STROKE_B_OFF 7U
#define KDP_OP_STYLE_STROKE_A_OFF 8U
#define KDP_OP_STYLE_TEXT_R_OFF 9U
#define KDP_OP_STYLE_TEXT_G_OFF 10U
#define KDP_OP_STYLE_TEXT_B_OFF 11U
#define KDP_OP_STYLE_TEXT_A_OFF 12U
#define KDP_OP_STYLE_STROKE_WEIGHT_OFF 13U
#define KDP_OP_STYLE_TEXT_STROKE_WEIGHT_OFF 14U
#define KDP_OP_STYLE_CAP_OFF 15U
#define KDP_OP_STYLE_JOIN_OFF 16U
#define KDP_OP_STYLE_BLEND_OFF 17U
#define KDP_OP_RECT_X_OFF 0U
#define KDP_OP_RECT_Y_OFF 2U
#define KDP_OP_RECT_W_OFF 4U
#define KDP_OP_RECT_H_OFF 6U
#define KDP_OP_RECT_RADIUS_OFF 8U
#define KDP_OP_LINE_X0_OFF 0U
#define KDP_OP_LINE_Y0_OFF 2U
#define KDP_OP_LINE_X1_OFF 4U
#define KDP_OP_LINE_Y1_OFF 6U
#define KDP_OP_TRIANGLE_X0_OFF 0U
#define KDP_OP_TRIANGLE_Y0_OFF 2U
#define KDP_OP_TRIANGLE_X1_OFF 4U
#define KDP_OP_TRIANGLE_Y1_OFF 6U
#define KDP_OP_TRIANGLE_X2_OFF 8U
#define KDP_OP_TRIANGLE_Y2_OFF 10U
#define KDP_OP_GRADIENT_LINEAR_X0_OFF 0U
#define KDP_OP_GRADIENT_LINEAR_Y0_OFF 2U
#define KDP_OP_GRADIENT_LINEAR_X1_OFF 4U
#define KDP_OP_GRADIENT_LINEAR_Y1_OFF 6U
#define KDP_OP_GRADIENT_LINEAR_COUNT_OFF 8U
#define KDP_OP_GRADIENT_LINEAR_RESERVED_OFF 9U
#define KDP_OP_GRADIENT_RADIAL_CX_OFF 0U
#define KDP_OP_GRADIENT_RADIAL_CY_OFF 2U
#define KDP_OP_GRADIENT_RADIAL_R_OFF 4U
#define KDP_OP_GRADIENT_RADIAL_COUNT_OFF 6U
#define KDP_OP_GRADIENT_RADIAL_RESERVED_OFF 7U
#define KDP_OP_CD_DISC_CX_OFF 0U
#define KDP_OP_CD_DISC_CY_OFF 2U
#define KDP_OP_CD_DISC_RADIUS_OFF 4U
#define KDP_OP_CD_DISC_PHASE_OFF 6U
#define KDP_OP_CD_DISC_LIGHT_OFF 8U
#define KDP_OP_CD_DISC_GAIN_OFF 10U
#define KDP_OP_CD_DISC_FLAGS_OFF 11U
#define KDP_OP_CD_DISC_SEED_OFF 12U
#define KDP_OP_CLIP_X_OFF 0U
#define KDP_OP_CLIP_Y_OFF 2U
#define KDP_OP_CLIP_W_OFF 4U
#define KDP_OP_CLIP_H_OFF 6U
#define KDP_OP_RING_CX_OFF 0U
#define KDP_OP_RING_CY_OFF 2U
#define KDP_OP_RING_R_OFF 4U
#define KDP_OP_ARC_CX_OFF 0U
#define KDP_OP_ARC_CY_OFF 2U
#define KDP_OP_ARC_R_OFF 4U
#define KDP_OP_ARC_ANG0_OFF 6U
#define KDP_OP_ARC_ANG1_OFF 8U
#define KDP_OP_ELLIPSE_CX_OFF 0U
#define KDP_OP_ELLIPSE_CY_OFF 2U
#define KDP_OP_ELLIPSE_RX_OFF 4U
#define KDP_OP_ELLIPSE_RY_OFF 6U
#define KDP_OP_POLYGON_COUNT_OFF 0U
#define KDP_OP_CURVE_KIND_OFF 0U
#define KDP_OP_CURVE_CLOSED_OFF 1U
#define KDP_OP_CURVE_TOL_OFF 2U
#define KDP_OP_CURVE_COUNT_OFF 3U
#define KDP_OP_RES_DECLARE_RES_OFF 0U
#define KDP_OP_RES_DECLARE_KIND_OFF 2U
#define KDP_OP_RES_DECLARE_LOD_OFF 3U
#define KDP_OP_RES_DECLARE_W_OFF 4U
#define KDP_OP_RES_DECLARE_H_OFF 6U
#define KDP_OP_RES_DECLARE_FMT_OFF 8U
#define KDP_OP_RES_DECLARE_BYTES_OFF 9U
#define KDP_OP_RES_CHUNK_RES_OFF 0U
#define KDP_OP_RES_CHUNK_OFFSET_OFF 2U
#define KDP_OP_RES_CHUNK_N_OFF 6U
#define KDP_OP_RES_COMMIT_RES_OFF 0U
#define KDP_OP_RES_COMMIT_CRC32_OFF 2U
#define KDP_OP_RES_EVICT_RES_OFF 0U
#define KDP_OP_FONT_FACE_FONT_OFF 0U
#define KDP_OP_FONT_FACE_FLAGS_OFF 1U
#define KDP_OP_FONT_FACE_WEIGHT_OFF 2U
#define KDP_OP_FONT_FACE_FALLBACK_OFF 4U
#define KDP_OP_FONT_FACE_N_OFF 5U
#define KDP_OP_INPUT_DESC_ENCODERS_OFF 0U
#define KDP_OP_INPUT_DESC_BUTTONS_OFF 1U
#define KDP_OP_INPUT_DESC_FLAGS_OFF 2U
#define KDP_OP_INPUT_DESC_ENCODER_RESOLUTION_OFF 3U
#define KDP_OP_INPUT_STATE_ENC_OFF 0U
#define KDP_OP_INPUT_STATE_POSITION_OFF 1U
#define KDP_OP_INPUT_STATE_PRESSED_MASK_OFF 3U
#define KDP_OP_INPUT_STATE_LAST_BTN_SEQ_OFF 4U
#define KDP_OP_TEXT_X_OFF 0U
#define KDP_OP_TEXT_Y_OFF 2U
#define KDP_OP_TEXT_ANGLE_BAM16_OFF 4U
#define KDP_OP_TEXT_EM_Q8_OFF 6U
#define KDP_OP_TEXT_FONT_OFF 8U
#define KDP_OP_TEXT_ALIGN_OFF 9U
#define KDP_OP_TEXT_N_OFF 10U
#define KDP_OP_TEXT_TRACKING_Q8_OFF 11U
#define KDP_OP_TEXT_WORD_Q8_OFF 13U
#define KDP_OP_TEXT_FLAGS_OFF 15U
#define KDP_OP_TEXT_SHADOW_ENABLE_OFF 0U
#define KDP_OP_TEXT_SHADOW_COLOUR_OFF 1U
#define KDP_OP_TEXT_SHADOW_OPACITY_OFF 2U
#define KDP_OP_TEXT_SHADOW_RESERVED_OFF 3U
#define KDP_OP_TEXT_SHADOW_ANGLE_BAM16_OFF 4U
#define KDP_OP_TEXT_SHADOW_DISTANCE_Q8_OFF 6U
#define KDP_OP_TEXT_SHADOW_BLUR_Q8_OFF 8U
#define KDP_OP_TEXT_SHADOW_GROW_Q8_OFF 10U
#define KDP_OP_POINT_X_OFF 0U
#define KDP_OP_POINT_Y_OFF 2U
#define KDP_OP_COVERAGE_BLIT_X_OFF 0U
#define KDP_OP_COVERAGE_BLIT_Y_OFF 2U
#define KDP_OP_COVERAGE_BLIT_W_OFF 4U
#define KDP_OP_COVERAGE_BLIT_H_OFF 6U
#define KDP_OP_COVERAGE_BLIT_STRIDE_OFF 8U
#define KDP_OP_COVERAGE_BLIT_N_OFF 10U
#define KDP_OP_COVERAGE_BLIT_INK_OFF 12U
#define KDP_OP_IMAGE_RES_OFF 0U
#define KDP_OP_IMAGE_X_OFF 2U
#define KDP_OP_IMAGE_Y_OFF 4U
#define KDP_OP_IMAGE_W_OFF 6U
#define KDP_OP_IMAGE_H_OFF 8U
#define KDP_OP_IMAGE_ANGLE_OFF 10U
#define KDP_OP_IMAGE_FLAGS_OFF 12U
#define KDP_OP_IMAGE_DITHER_OFF 13U
#define KDP_OP_IMAGE_ALPHA_OFF 14U

/* ---- Record field ids ---------------------------------------------
 * A record op carries a TLV record instead of fixed fields; these are its
 * ids, named. A reader SKIPS an id it does not know by that id's declared
 * width, so a field appended later is non-breaking: there is no global
 * version byte, and adding an id is a re-pin, never a C change here. */
/* state_core (0xCD) - 23 field(s) */
#define KDP_RECORD_STATE_CORE_ID_SCREEN 1U
#define KDP_RECORD_STATE_CORE_ID_PLAYING 2U
#define KDP_RECORD_STATE_CORE_ID_SELECTION 3U
#define KDP_RECORD_STATE_CORE_ID_MEDIA_POS 4U
#define KDP_RECORD_STATE_CORE_ID_MEDIA_DUR 5U
#define KDP_RECORD_STATE_CORE_ID_SEEK 6U
#define KDP_RECORD_STATE_CORE_ID_SCRUB 7U
#define KDP_RECORD_STATE_CORE_ID_VOLUME 8U
#define KDP_RECORD_STATE_CORE_ID_QUEUE_INDEX 9U
#define KDP_RECORD_STATE_CORE_ID_QUEUE_COUNT 10U
#define KDP_RECORD_STATE_CORE_ID_REPEAT 11U
#define KDP_RECORD_STATE_CORE_ID_PACK_STATUS 12U
#define KDP_RECORD_STATE_CORE_ID_PACK_COUNT 13U
#define KDP_RECORD_STATE_CORE_ID_COVER_ID 14U
#define KDP_RECORD_STATE_CORE_ID_REASON 15U
#define KDP_RECORD_STATE_CORE_ID_NAV_SCREEN 16U
#define KDP_RECORD_STATE_CORE_ID_NAV_ZONE 17U
#define KDP_RECORD_STATE_CORE_ID_NAV_ANGLE_BAM16 18U
#define KDP_RECORD_STATE_CORE_ID_NAV_SEQ 19U
#define KDP_RECORD_STATE_CORE_ID_NAV_RADIUS 20U
#define KDP_RECORD_STATE_CORE_ID_NAV_HIT_SECTOR 21U
#define KDP_RECORD_STATE_CORE_ID_NAV_HIT_TARGET 22U
#define KDP_RECORD_STATE_CORE_ID_NAV_HIT_ACTION 23U
#define KDP_OP_STATE_CORE_FIELD_COUNT 23U

/* state_host (0xCB) - 21 field(s) */
#define KDP_RECORD_STATE_HOST_ID_FG 64U
#define KDP_RECORD_STATE_HOST_ID_BG 65U
#define KDP_RECORD_STATE_HOST_ID_ACCENT 66U
#define KDP_RECORD_STATE_HOST_ID_LAYERS 67U
#define KDP_RECORD_STATE_HOST_ID_LABEL 68U
#define KDP_RECORD_STATE_HOST_ID_COVER 69U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_STATUS 70U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_RELEASE_ID 71U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_TRACK_NO 72U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_POS_MS 73U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_DUR_MS 74U
#define KDP_RECORD_STATE_HOST_ID_QUEUE_INDEX 75U
#define KDP_RECORD_STATE_HOST_ID_QUEUE_COUNT 76U
#define KDP_RECORD_STATE_HOST_ID_QUEUE_REPEAT 77U
#define KDP_RECORD_STATE_HOST_ID_QUEUE_CONTEXT 78U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_REFUSAL 79U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_AUDIO_ASSET 80U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_CODEC 81U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_BITS 82U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_CHANNELS 83U
#define KDP_RECORD_STATE_HOST_ID_MEDIA_RATE 84U
#define KDP_OP_STATE_HOST_FIELD_COUNT 21U

/* motion_state (0xCF) - 18 field(s) */
#define KDP_RECORD_MOTION_STATE_ID_MOTION_SLOT 32U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_CURVE 33U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_ACTIVE_MASK 34U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_ELAPSED_TICKS 35U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_DURATION_TICKS 36U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_FROM_Q16 37U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_TO_Q16 38U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_VALUE_Q16 39U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_VELOCITY_Q16 40U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_BOUNCE_Q16 41U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_BRANCH 42U
#define KDP_RECORD_MOTION_STATE_ID_TRANSITION_ACTIVE 43U
#define KDP_RECORD_MOTION_STATE_ID_TRANSITION_KIND 44U
#define KDP_RECORD_MOTION_STATE_ID_TRANSITION_FROM 45U
#define KDP_RECORD_MOTION_STATE_ID_TRANSITION_TO 46U
#define KDP_RECORD_MOTION_STATE_ID_TRANSITION_PROG_Q16 47U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_CURSOR_RESET_GENERATION 48U
#define KDP_RECORD_MOTION_STATE_ID_MOTION_CURSOR_RESET_TARGET_Q16 49U
#define KDP_OP_MOTION_STATE_FIELD_COUNT 18U


/* ---- TLV records: the state channel -----------------------------------
 *
 * A record op's payload is repeated
 *
 *   id u8, width u8, value[width]
 *
 * little-endian, field by field, never a struct cast. The record's extent IS the
 * flagged extension walk's u8 payload length, so the payload carries no length
 * of its own and NO GLOBAL VERSION BYTE exists: an id plus its width identifies
 * a field, and a reader SKIPS an id it does not know by that width, which is
 * what makes a field appended later non-breaking. Nothing here allocates, and
 * there is no floating point on the path.
 */
typedef struct {
    uint8_t id;
    uint8_t width; /* declared value bytes; 0 = self-describing, i.e. the wire's
                    * own width byte is the value's length (str8) */
    const char *name;
} kdp_record_field;

enum {
    KDP_RECORD_OK = 0,
    KDP_RECORD_BAD_ARG,   /* an id the record does not declare, or a width that
                           * disagrees with the type the caller wrote */
    KDP_RECORD_FULL,      /* the caller's buffer cannot hold it: nothing written */
    KDP_RECORD_MALFORMED  /* not a well-formed (id, width, value) walk */
};

typedef struct {
    uint8_t *buf; /* caller-owned, >= cap bytes */
    size_t cap;
    size_t len; /* record bytes committed so far */
    const kdp_record_field *fields;
    size_t count;
} kdp_record_writer;

typedef struct {
    const uint8_t *buf;
    size_t len; /* the record's extent, never more */
    size_t at;  /* walk position; at == len at the record's end */
} kdp_record_reader;

/* A field row by id, or NULL when the table does not declare it. */
static inline const kdp_record_field *kdp_record_find(const kdp_record_field *fields,
                                                      size_t count, uint8_t id) {
    size_t i;

    if (fields == NULL) {
        return NULL;
    }
    for (i = 0U; i < count; ++i) {
        if (fields[i].id == id) {
            return &fields[i];
        }
    }
    return NULL;
}

static inline int kdp_record_init(kdp_record_writer *w, uint8_t *buf, size_t cap,
                                  const kdp_record_field *fields, size_t count) {
    if (w == NULL || buf == NULL || fields == NULL || count == 0U) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    w->buf = buf;
    w->cap = cap;
    w->len = 0U;
    w->fields = fields;
    w->count = count;
    return (int)KDP_RECORD_OK;
}

/* The record's byte count: the number the extension walk's u8 length byte must
 * carry, so no producer computes it by hand. */
static inline size_t kdp_record_len(const kdp_record_writer *w) {
    return (w == NULL) ? 0U : w->len;
}

/* One field's (id, width) header. An id the record does not declare, or a width
 * the table does not have for it, is refused with NOTHING written. */
static inline int kdp_record_head(kdp_record_writer *w, uint8_t id, uint8_t width) {
    const kdp_record_field *field;

    if (w == NULL || w->buf == NULL) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    field = kdp_record_find(w->fields, w->count, id);
    if (field == NULL || field->width != width) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    if (w->cap < w->len || w->cap - w->len < 2U + (size_t)width) {
        return (int)KDP_RECORD_FULL;
    }
    w->buf[w->len] = id;
    w->buf[w->len + 1U] = width;
    w->len += 2U;
    return (int)KDP_RECORD_OK;
}

/* One u8 field: 1 wire byte. */
static inline int kdp_record_put_u8(kdp_record_writer *w, uint8_t id, uint8_t value) {
    int rc = kdp_record_head(w, id, 1U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(value & 0xFFU);
    w->len += 1U;
    return (int)KDP_RECORD_OK;
}

/* One i16 field: 2 wire bytes, little-endian, byte by byte. */
static inline int kdp_record_put_i16(kdp_record_writer *w, uint8_t id, int16_t value) {
    uint16_t bits = (uint16_t)value;
    int rc = kdp_record_head(w, id, 2U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(bits & 0xFFU);
    w->buf[w->len + 1U] = (uint8_t)((bits >> 8) & 0xFFU);
    w->len += 2U;
    return (int)KDP_RECORD_OK;
}

/* One u16 field: 2 wire bytes. */
static inline int kdp_record_put_u16(kdp_record_writer *w, uint8_t id, uint16_t value) {
    int rc = kdp_record_head(w, id, 2U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(value & 0xFFU);
    w->buf[w->len + 1U] = (uint8_t)((value >> 8) & 0xFFU);
    w->len += 2U;
    return (int)KDP_RECORD_OK;
}

/* One u32 field: 4 wire bytes. */
static inline int kdp_record_put_u32(kdp_record_writer *w, uint8_t id, uint32_t value) {
    int rc = kdp_record_head(w, id, 4U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(value & 0xFFU);
    w->buf[w->len + 1U] = (uint8_t)((value >> 8) & 0xFFU);
    w->buf[w->len + 2U] = (uint8_t)((value >> 16) & 0xFFU);
    w->buf[w->len + 3U] = (uint8_t)((value >> 24) & 0xFFU);
    w->len += 4U;
    return (int)KDP_RECORD_OK;
}

/* One i32 field: 4 wire bytes. */
static inline int kdp_record_put_i32(kdp_record_writer *w, uint8_t id, int32_t value) {
    return kdp_record_put_u32(w, id, (uint32_t)value);
}

/* One str8 field: the wire's width byte IS the byte count, so the value is
 * exactly those bytes (UTF-8 for a label, no NUL needed). A length the u8 cannot
 * express, or one the buffer cannot hold, is refused whole with nothing
 * written. */
static inline int kdp_record_put_str8(kdp_record_writer *w, uint8_t id,
                                      const char *bytes, size_t count) {
    const kdp_record_field *field;
    size_t i;

    if (w == NULL || w->buf == NULL || (bytes == NULL && count != 0U)) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    field = kdp_record_find(w->fields, w->count, id);
    if (field == NULL || field->width != 0U) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    if (count > 255U) {
        return (int)KDP_RECORD_FULL;
    }
    if (w->cap < w->len || w->cap - w->len < 2U + count) {
        return (int)KDP_RECORD_FULL;
    }
    w->buf[w->len] = id;
    w->buf[w->len + 1U] = (uint8_t)count;
    w->len += 2U;
    for (i = 0U; i < count; ++i) {
        w->buf[w->len + i] = (uint8_t)bytes[i];
    }
    w->len += count;
    return (int)KDP_RECORD_OK;
}

/* Walk one field. Returns 1 when a field was consumed (an id the table does not
 * declare is STILL consumed, skipped by the wire's own declared width), 0 when
 * the record ended exactly here, and -1 when the bytes are not a well-formed
 * (id, width, value[width]) walk. A known id whose declared width disagrees with
 * the table is malformed; a declared width of 0 is self-describing, so any width
 * is accepted for it. */
static inline int kdp_record_next(kdp_record_reader *r, const kdp_record_field *fields,
                                  size_t count, uint8_t *id, uint8_t *width,
                                  const uint8_t **value) {
    size_t left;
    uint8_t declared;
    const kdp_record_field *field;

    if (id != NULL) {
        *id = 0U;
    }
    if (width != NULL) {
        *width = 0U;
    }
    if (value != NULL) {
        *value = NULL;
    }
    if (r == NULL || r->at > r->len) {
        return -1;
    }
    left = r->len - r->at;
    if (left == 0U) {
        return 0;
    }
    if (r->buf == NULL || left < 2U) {
        return -1;
    }
    declared = r->buf[r->at + 1U];
    if (left - 2U < (size_t)declared) {
        return -1;
    }
    field = kdp_record_find(fields, count, r->buf[r->at]);
    if (field != NULL && field->width != 0U && field->width != declared) {
        return -1;
    }
    if (id != NULL) {
        *id = r->buf[r->at];
    }
    if (width != NULL) {
        *width = declared;
    }
    if (value != NULL) {
        *value = r->buf + r->at + 2U;
    }
    r->at += 2U + (size_t)declared;
    return 1;
}

/* Validate a whole record and report ITS END: the extent the walk consumed,
 * which must equal the extent the caller declared. A partial triple, or a width
 * that overruns the record, is MALFORMED - never a guessed length. */
static inline int kdp_record_span(const uint8_t *buf, size_t len,
                                  const kdp_record_field *fields, size_t count,
                                  size_t *end) {
    kdp_record_reader r;
    int rc;

    if (buf == NULL && len != 0U) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    r.buf = buf;
    r.len = len;
    r.at = 0U;
    do {
        rc = kdp_record_next(&r, fields, count, NULL, NULL, NULL);
    } while (rc == 1);
    if (rc != 0) {
        return (int)KDP_RECORD_MALFORMED;
    }
    if (end != NULL) {
        *end = r.at;
    }
    return (int)KDP_RECORD_OK;
}

/* Open a record for reading: OK only when the WHOLE span is a well-formed walk,
 * so a caller cannot read past a truncated record. */
static inline int kdp_record_open(kdp_record_reader *r, const uint8_t *buf, size_t len,
                                  const kdp_record_field *fields, size_t count) {
    int rc;

    if (r == NULL) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    r->buf = buf;
    r->len = len;
    r->at = 0U;
    rc = kdp_record_span(buf, len, fields, count, NULL);
    return rc;
}

/* A field's value as an integer: little-endian, 1..4 bytes, byte by byte and
 * never a cast of a wider object at the buffer. `width` is the record's own
 * width byte, so an unknown id can be read without any table. */
static inline uint32_t kdp_record_get_u(const uint8_t *value, uint8_t width) {
    uint32_t out = 0U;
    uint8_t i;

    if (value == NULL || width == 0U || width > 4U) {
        return 0U;
    }
    for (i = 0U; i < width; ++i) {
        out |= (uint32_t)value[i] << (8U * i);
    }
    return out;
}

/* The same bytes as a SIGNED value of that width: the top bit of the last byte
 * is sign-extended, so a 2-byte 0xFFFF reads as -1 and not as 65535. */
static inline int32_t kdp_record_get_i(const uint8_t *value, uint8_t width) {
    uint32_t raw;

    if (value == NULL || width == 0U || width > 4U) {
        return 0;
    }
    raw = kdp_record_get_u(value, width);
    if (width < 4U && (raw & ((uint32_t)1U << (8U * width - 1U))) != 0U) {
        raw |= ~((((uint32_t)1U) << (8U * width)) - 1U);
    }
    return (int32_t)raw;
}

/* state_core (0xCD): the generated field table. width 0 is a
 * self-describing field, whose wire width byte is its length. */
static const kdp_record_field kdp_record_state_core_fields[] = {
    {1U, 1U, "screen"},
    {2U, 1U, "playing"},
    {3U, 2U, "selection"},
    {4U, 4U, "media_pos"},
    {5U, 4U, "media_dur"},
    {6U, 1U, "seek"},
    {7U, 1U, "scrub"},
    {8U, 1U, "volume"},
    {9U, 2U, "queue_index"},
    {10U, 2U, "queue_count"},
    {11U, 1U, "repeat"},
    {12U, 1U, "pack_status"},
    {13U, 2U, "pack_count"},
    {14U, 2U, "cover_id"},
    {15U, 1U, "reason"},
    {16U, 1U, "nav_screen"},
    {17U, 1U, "nav_zone"},
    {18U, 2U, "nav_angle_bam16"},
    {19U, 2U, "nav_seq"},
    {20U, 2U, "nav_radius"},
    {21U, 1U, "nav_hit_sector"},
    {22U, 1U, "nav_hit_target"},
    {23U, 1U, "nav_hit_action"},
};

#define KDP_RECORD_STATE_CORE_COUNT \
    (sizeof(kdp_record_state_core_fields) / sizeof(kdp_record_state_core_fields[0]))

/* The field row for one id, or NULL when this record does not declare
 * it: a consumer skips what it does not know. */
static inline const kdp_record_field *kdp_record_state_core(uint8_t id) {
    return kdp_record_find(kdp_record_state_core_fields, KDP_RECORD_STATE_CORE_COUNT, id);
}

/* Start a record in the caller's buffer. The walk below is the only
 * thing that knows this record's ids and widths. */
static inline int kdp_record_begin_state_core(kdp_record_writer *w,
                                              uint8_t *buf, size_t cap) {
    return kdp_record_init(w, buf, cap, kdp_record_state_core_fields, KDP_RECORD_STATE_CORE_COUNT);
}

/* state_host (0xCB): the generated field table. width 0 is a
 * self-describing field, whose wire width byte is its length. */
static const kdp_record_field kdp_record_state_host_fields[] = {
    {64U, 4U, "fg"},
    {65U, 4U, "bg"},
    {66U, 4U, "accent"},
    {67U, 4U, "layers"},
    {68U, 0U, "label"},
    {69U, 4U, "cover"},
    {70U, 1U, "media_status"},
    {71U, 4U, "media_release_id"},
    {72U, 2U, "media_track_no"},
    {73U, 4U, "media_pos_ms"},
    {74U, 4U, "media_dur_ms"},
    {75U, 2U, "queue_index"},
    {76U, 2U, "queue_count"},
    {77U, 1U, "queue_repeat"},
    {78U, 1U, "queue_context"},
    {79U, 1U, "media_refusal"},
    {80U, 4U, "media_audio_asset"},
    {81U, 1U, "media_codec"},
    {82U, 1U, "media_bits"},
    {83U, 1U, "media_channels"},
    {84U, 4U, "media_rate"},
};

#define KDP_RECORD_STATE_HOST_COUNT \
    (sizeof(kdp_record_state_host_fields) / sizeof(kdp_record_state_host_fields[0]))

/* The field row for one id, or NULL when this record does not declare
 * it: a consumer skips what it does not know. */
static inline const kdp_record_field *kdp_record_state_host(uint8_t id) {
    return kdp_record_find(kdp_record_state_host_fields, KDP_RECORD_STATE_HOST_COUNT, id);
}

/* Start a record in the caller's buffer. The walk below is the only
 * thing that knows this record's ids and widths. */
static inline int kdp_record_begin_state_host(kdp_record_writer *w,
                                              uint8_t *buf, size_t cap) {
    return kdp_record_init(w, buf, cap, kdp_record_state_host_fields, KDP_RECORD_STATE_HOST_COUNT);
}

/* motion_state (0xCF): the generated field table. width 0 is a
 * self-describing field, whose wire width byte is its length. */
static const kdp_record_field kdp_record_motion_state_fields[] = {
    {32U, 1U, "motion_slot"},
    {33U, 1U, "motion_curve"},
    {34U, 1U, "motion_active_mask"},
    {35U, 2U, "motion_elapsed_ticks"},
    {36U, 2U, "motion_duration_ticks"},
    {37U, 4U, "motion_from_q16"},
    {38U, 4U, "motion_to_q16"},
    {39U, 4U, "motion_value_q16"},
    {40U, 4U, "motion_velocity_q16"},
    {41U, 4U, "motion_bounce_q16"},
    {42U, 1U, "motion_branch"},
    {43U, 1U, "transition_active"},
    {44U, 1U, "transition_kind"},
    {45U, 1U, "transition_from"},
    {46U, 1U, "transition_to"},
    {47U, 4U, "transition_prog_q16"},
    {48U, 2U, "motion_cursor_reset_generation"},
    {49U, 4U, "motion_cursor_reset_target_q16"},
};

#define KDP_RECORD_MOTION_STATE_COUNT \
    (sizeof(kdp_record_motion_state_fields) / sizeof(kdp_record_motion_state_fields[0]))

/* The field row for one id, or NULL when this record does not declare
 * it: a consumer skips what it does not know. */
static inline const kdp_record_field *kdp_record_motion_state(uint8_t id) {
    return kdp_record_find(kdp_record_motion_state_fields, KDP_RECORD_MOTION_STATE_COUNT, id);
}

/* Start a record in the caller's buffer. The walk below is the only
 * thing that knows this record's ids and widths. */
static inline int kdp_record_begin_motion_state(kdp_record_writer *w,
                                              uint8_t *buf, size_t cap) {
    return kdp_record_init(w, buf, cap, kdp_record_motion_state_fields, KDP_RECORD_MOTION_STATE_COUNT);
}

/* A TLV record opcode's payload IS the record: no fixed fields and no
 * in-payload length, so only a flagged frame can carry one. */
static inline bool kdp_extension_is_tlv(uint8_t opcode) {
    switch (opcode) {
    case KDP_OP_STATE_CORE:
    case KDP_OP_STATE_HOST:
    case KDP_OP_MOTION_STATE:
        return true;
    default:
        return false;
    }
}

/* The generated field table for a record opcode, or NULL when the opcode
 * carries fixed fields instead. `count` receives this record's field count. */
static inline const kdp_record_field *kdp_record_table(uint8_t opcode,                                                        size_t *count) {
    if (count != NULL) {
        *count = 0U;
    }
    switch (opcode) {
    case KDP_OP_STATE_CORE:
        if (count != NULL) {
            *count = KDP_RECORD_STATE_CORE_COUNT;
        }
        return kdp_record_state_core_fields;
    case KDP_OP_STATE_HOST:
        if (count != NULL) {
            *count = KDP_RECORD_STATE_HOST_COUNT;
        }
        return kdp_record_state_host_fields;
    case KDP_OP_MOTION_STATE:
        if (count != NULL) {
            *count = KDP_RECORD_MOTION_STATE_COUNT;
        }
        return kdp_record_motion_state_fields;
    default:
        return NULL;
    }
}

/* Well-formedness of a record op's payload over exactly `len` bytes: every
 * field is a known id at the width the table declares (or an unknown id, which
 * is SKIPPED by its own width) and the walk lands exactly on the extent, so a
 * truncated triple is refused rather than length-skipped.
 */
static inline bool kdp_record_span_ok(uint8_t opcode, const uint8_t *buf,                                           size_t len) {
    const kdp_record_field *fields;
    size_t count = 0U;
    size_t end = 0U;

    fields = kdp_record_table(opcode, &count);
    if (fields == NULL) {
        return false;
    }
    return kdp_record_span(buf, len, fields, count, &end) == (int)KDP_RECORD_OK &&
           end == len;
}

/*
 * The pin's own name for an opcode, or NULL when the table declares none.
 * Derived from the layout rows' name column, so a renamed row renames here and a
 * decoder that prints an opcode prints the wire's name.
 */
static inline const char *kdp_op_name(uint8_t opcode) {
    switch (opcode) {
    case KDP_OP_END_FRAME:
        return "end_frame";
    case KDP_OP_CLEAR:
        return "clear";
    case KDP_OP_STYLE:
        return "style";
    case KDP_OP_RECT:
        return "rect";
    case KDP_OP_LINE:
        return "line";
    case KDP_OP_TRIANGLE:
        return "triangle";
    case KDP_OP_GRADIENT_LINEAR:
        return "gradient_linear";
    case KDP_OP_GRADIENT_RADIAL:
        return "gradient_radial";
    case KDP_OP_CD_DISC:
        return "cd_disc";
    case KDP_OP_CLIP:
        return "clip";
    case KDP_OP_CLIP_RESET:
        return "clip_reset";
    case KDP_OP_TRANSFORM:
        return "transform";
    case KDP_OP_TRANSFORM_RESET:
        return "transform_reset";
    case KDP_OP_PUSH:
        return "push";
    case KDP_OP_POP:
        return "pop";
    case KDP_OP_RING:
        return "ring";
    case KDP_OP_ARC:
        return "arc";
    case KDP_OP_ELLIPSE:
        return "ellipse";
    case KDP_OP_POLYGON:
        return "polygon";
    case KDP_OP_CURVE:
        return "curve";
    case KDP_OP_RES_DECLARE:
        return "res_declare";
    case KDP_OP_RES_CHUNK:
        return "res_chunk";
    case KDP_OP_RES_COMMIT:
        return "res_commit";
    case KDP_OP_RES_EVICT:
        return "res_evict";
    case KDP_OP_FONT_FACE:
        return "font_face";
    case KDP_OP_INPUT_DESC:
        return "input_desc";
    case KDP_OP_INPUT_STATE:
        return "input_state";
    case KDP_OP_TEXT:
        return "text";
    case KDP_OP_TEXT_SHADOW:
        return "text_shadow";
    case KDP_OP_POINT:
        return "point";
    case KDP_OP_COVERAGE_BLIT:
        return "coverage_blit";
    case KDP_OP_IMAGE:
        return "image";
    case KDP_OP_STATE_CORE:
        return "state_core";
    case KDP_OP_STATE_HOST:
        return "state_host";
    case KDP_OP_MOTION_STATE:
        return "motion_state";
    default:
        return NULL;
    }
}

/*
 * KDP v0.0.1 framing, from the pinned kdp/ops/generated/ops_wire.h:
 * wire version 8, 6-byte header, flags byte at offset
 * 4, bit 0 (0x01) selects the self-describing extension walk.
 * The header is outside the CRC; every payload byte, including any generated
 * extension length byte, is inside it. A flag-blind decoder refuses a flagged
 * frame by name rather than guessing which walk it carries.
 */
#define KDP_WIRE_VERSION 8U
#define KDP_WIRE_HEADER_BYTES 6U
#define KDP_WIRE_HDR_FLAGS 4U
#define KDP_FLAG_EXTENSIONS 0x01U
/* The range boundary, spelled as the pin spells it (GFX_KDP_EXT_MIN_OPCODE)
 * and deliberately NOT an enum member: the opcode enum above is exactly the
 * pin's op rows, and 0xC0 is already an op (input_desc). A boundary that
 * shared an enum row with an op would make 'count the rows' unanswerable. */
#define KDP_OP_EXTENSION_FIRST 0xC0U
/* The CRC's first covered byte is selected by that same flag, so the flag bit
 * cannot be flipped under a CRC-valid frame: a flagged frame's CRC covers the
 * 6-byte header as well, a flag-clear frame's CRC covers the payload only. That
 * supersedes 'the header is outside the CRC' above, which is the flag-clear
 * rule. The receiver canonicalises chunk_index/chunk_count to (0, 1) on the
 * reassembled frame before verifying, because chunking is the transport's and
 * the CRC is the codec's.
 */
#define KDP_CRC_OFFSET(flags) \
    (((flags) & (uint8_t)KDP_FLAG_EXTENSIONS) != 0U ? 0U : (size_t)KDP_WIRE_HEADER_BYTES)

/*
 * Payload length of a CORE opcode (0x00-0xBF), given the bytes after it.
 *
 * `payload` points just past the opcode byte and `available` is how many bytes
 * remain. Returns false when the opcode is unknown, or when `available` is too
 * small to determine the length of a variable-length opcode. Core payloads are
 * fixed by the pinned table in BOTH dialect walks, so their bytes are unchanged.
 */
static inline bool kdp_op_payload_length_core(uint8_t opcode, const uint8_t *payload,
                                              size_t available, size_t *out_length) {
    size_t length;

    if (out_length == NULL) {
        return false;
    }

    switch (opcode) {
    case KDP_OP_CLIP_RESET: /* no payload */
    case KDP_OP_TRANSFORM_RESET: /* no payload */
    case KDP_OP_PUSH: /* no payload */
    case KDP_OP_POP: /* no payload */
        length = 0U;
        break;

    case KDP_OP_END_FRAME: /* u16 crc16 */
    case KDP_OP_CLEAR: /* u16 colour */
    case KDP_OP_RES_EVICT: /* u16 res */
        length = 2U;
        break;

    case KDP_OP_RING: /* i16 cx, i16 cy, u16 r */
    case KDP_OP_RES_COMMIT: /* u16 res, u32 crc32 */
        length = 6U;
        break;

    case KDP_OP_LINE: /* i16 x0, i16 y0, i16 x1, i16 y1 */
    case KDP_OP_CLIP: /* i16 x, i16 y, u16 w, u16 h */
    case KDP_OP_ELLIPSE: /* i16 cx, i16 cy, u16 rx, u16 ry */
        length = 8U;
        break;

    case KDP_OP_RECT: /* i16 x, i16 y, u16 w, u16 h, u8 radius */
        length = 9U;
        break;

    case KDP_OP_ARC: /* i16 cx, i16 cy, u16 r, u16 ang0, u16 ang1 */
        length = 10U;
        break;

    case KDP_OP_TRIANGLE: /* i16 x0, i16 y0, i16 x1, i16 y1, i16 x2, i16 y2 */
        length = 12U;
        break;

    case KDP_OP_CD_DISC: /* i16 cx, i16 cy, u16 radius, u16 phase, u16 light, u8 gain, u8 flags, u8 seed */
    case KDP_OP_RES_DECLARE: /* u16 res, u8 kind, u8 lod, u16 w, u16 h, u8 fmt, u32 bytes */
        length = 13U;
        break;

    case KDP_OP_STYLE: /* u8 mask, u8 fill_r, u8 fill_g, u8 fill_b, u8 fill_a, u8 stroke_r, u8 stroke_g, u8 stroke_b, u8 stroke_a, u8 text_r, u8 text_g, u8 text_b, u8 text_a, u8 stroke_weight, u8 text_stroke_weight, u8 cap, u8 join, u8 blend */
        length = 18U;
        break;

    case KDP_OP_TRANSFORM: /* blob matrix36 (36 constant bytes) */
        length = 36U;
        break;

    case KDP_OP_GRADIENT_LINEAR: /* i16 x0, i16 y0, i16 x1, i16 y1, u8 count, u8 reserved, stops stops */
        /* The length field at payload[8] must be readable: 9 byte(s) including it. */
        if (payload == NULL || available < 9U) {
            return false;
        }
        length = 10U + 3U * (size_t)payload[8];
        break;

    case KDP_OP_GRADIENT_RADIAL: /* i16 cx, i16 cy, u16 r, u8 count, u8 reserved, stops stops */
        /* The length field at payload[6] must be readable: 7 byte(s) including it. */
        if (payload == NULL || available < 7U) {
            return false;
        }
        length = 8U + 3U * (size_t)payload[6];
        break;

    case KDP_OP_POLYGON: /* u8 count, blob verts */
        /* The length field at payload[0] must be readable: 1 byte(s) including it. */
        if (payload == NULL || available < 1U) {
            return false;
        }
        length = 1U + 4U * (size_t)payload[0];
        break;

    case KDP_OP_CURVE: /* u8 kind, u8 closed, u8 tol, u8 count, blob pts */
        /* The length field at payload[3] must be readable: 4 byte(s) including it. */
        if (payload == NULL || available < 4U) {
            return false;
        }
        length = 4U + 4U * (size_t)payload[3];
        break;

    case KDP_OP_RES_CHUNK: /* u16 res, u32 offset, u16 n, blob data */
        /* The length field at payload[6] must be readable: 8 byte(s) including it. */
        if (payload == NULL || available < 8U) {
            return false;
        }
        length = 8U + 1U * ((size_t)payload[6] | ((size_t)payload[7] << 8));
        break;

    case KDP_OP_FONT_FACE: /* u8 font, u8 flags, u16 weight, u8 fallback, u8 n, blob name */
        /* The length field at payload[5] must be readable: 6 byte(s) including it. */
        if (payload == NULL || available < 6U) {
            return false;
        }
        length = 6U + (size_t)payload[5];
        break;

    default:
        return false;
    }

    *out_length = length;
    return true;
}

/*
 * A KNOWN extension opcode is one the pinned table declares. The table's own
 * payload byte count is recomputed from its layout row below; the generated u8
 * length on the wire is checked against it, never trusted in its place.
 */
static inline bool kdp_extension_is_known(uint8_t opcode) {
    switch (opcode) {
    case KDP_OP_INPUT_DESC:
    case KDP_OP_INPUT_STATE:
    case KDP_OP_TEXT:
    case KDP_OP_TEXT_SHADOW:
    case KDP_OP_POINT:
    case KDP_OP_COVERAGE_BLIT:
    case KDP_OP_IMAGE:
    case KDP_OP_STATE_CORE:
    case KDP_OP_STATE_HOST:
    case KDP_OP_MOTION_STATE:
        break;
    default:
        return false;
    }
    return true;
}

/* Table payload bytes for a known extension. `payload` starts just after the
 * opcode (and, in the flagged walk, just after its generated length byte). */
static inline bool kdp_extension_table_length(uint8_t opcode,
                                              const uint8_t *payload,
                                              size_t available, size_t *out_length) {
    if (out_length == NULL) {
        return false;
    }

    switch (opcode) {
    case KDP_OP_INPUT_DESC: /* u8 encoders, u8 buttons, u8 flags, u16 encoder_resolution */
    case KDP_OP_INPUT_STATE: /* u8 enc, i16 position, u8 pressed_mask, u8 last_btn_seq */
        *out_length = 5U;
        return true;
    case KDP_OP_TEXT: /* i16 x, i16 y, u16 angle_bam16, u16 em_q8, u8 font, u8 align, u8 n, i16 tracking_q8, i16 word_q8, u8 flags, blob utf8 */
        /* The length field at payload[10] needs 11 byte(s). */
        if (payload == NULL || available < 11U) {
            return false;
        }
        *out_length = 16U + (size_t)payload[10];
        return true;
    case KDP_OP_TEXT_SHADOW: /* u8 enable, u8 colour, u8 opacity, u8 reserved, u16 angle_bam16, i16 distance_q8, u16 blur_q8, i16 grow_q8 */
        *out_length = 12U;
        return true;
    case KDP_OP_POINT: /* i16 x, i16 y */
        *out_length = 4U;
        return true;
    case KDP_OP_COVERAGE_BLIT: /* i16 x, i16 y, u16 w, u16 h, u16 stride, u16 n, u8 ink, blob cov */
        /* The length field at payload[10] needs 12 byte(s). */
        if (payload == NULL || available < 12U) {
            return false;
        }
        *out_length = 13U + ((size_t)payload[10] | ((size_t)payload[11] << 8));
        return true;
    case KDP_OP_IMAGE: /* u16 res, i16 x, i16 y, u16 w, u16 h, u16 angle, u8 flags, u8 dither, u8 alpha */
        *out_length = 15U;
        return true;
    case KDP_OP_STATE_CORE: /* no payload */
    case KDP_OP_STATE_HOST: /* no payload */
    case KDP_OP_MOTION_STATE: /* no payload */
        /* A record has no length field inside it: its extent IS the flagged
         * walk's u8 length byte, so this (flag-clear) walk cannot compute it.
         * Refused by name rather than guessed, which is what keeps the rest of
         * the frame in sync. */
        (void)payload;
        (void)available;
        return false;
    default:
        return false;
    }
}

/*
 * Legacy single-walk export, kept byte-for-byte for this template's existing
 * clients (desktop decoder, fixture dump, encoder tests). They emit and read the
 * flagged channel, so 0xC0+ still means opcode + u8 length + payload here.
 * New frame decoders must use kdp_op_payload_length_dialect() with the header
 * flags, or kdp_frame_op_payload_length() which reads the header for them.
 */
static inline bool kdp_op_payload_length(uint8_t opcode, const uint8_t *payload,
                                         size_t available, size_t *out_length) {
    if (out_length == NULL) {
        return false;
    }

    if (opcode >= (uint8_t)KDP_OP_EXTENSION_FIRST) {
        if (payload == NULL || available < 1U) {
            return false;
        }
        *out_length = (size_t)payload[0] + 1U;
        return true;
    }

    return kdp_op_payload_length_core(opcode, payload, available, out_length);
}

/*
 * Flag-aware payload length. Core 0x00-0xBF is fixed in either dialect.
 * With flags bit 0 clear the extension range is CLOSED: a known op takes its
 * table payload bytes and an unknown op is refused. With the bit set an
 * extension carries a generated u8 length; a known op's declared length must
 * equal the table's payload bytes, while an unknown op is skipped by that
 * length. `payload` points just past the opcode byte in both cases.
 */
static inline bool kdp_op_payload_length_dialect(uint8_t opcode,
                                                 const uint8_t *payload,
                                                 size_t available, uint8_t flags,
                                                 size_t *out_length) {
    if (out_length == NULL) {
        return false;
    }

    if (opcode < (uint8_t)KDP_OP_EXTENSION_FIRST) {
        return kdp_op_payload_length_core(opcode, payload, available, out_length);
    }

    if ((flags & (uint8_t)KDP_FLAG_EXTENSIONS) == 0U) {
        return kdp_extension_table_length(opcode, payload, available, out_length);
    }

    if (payload == NULL || available < 1U) {
        return false;
    }
    size_t declared = (size_t)payload[0];
    if (available < 1U + declared) {
        return false;
    }
    if (kdp_extension_is_tlv(opcode)) {
        /* The record's extent is this length byte, so the walk must land
         * exactly on it: a truncated triple is refused, never skipped. */
        if (!kdp_record_span_ok(opcode, payload + 1U, declared)) {
            return false;
        }
        *out_length = 1U + declared;
        return true;
    }
    if (kdp_extension_is_known(opcode)) {
        size_t expected = 0U;
        if (!kdp_extension_table_length(opcode, payload + 1U, available - 1U,
                                        &expected) || expected != declared) {
            return false; /* table mismatch or unvalidatable known extension */
        }
    }
    *out_length = 1U + declared; /* unknown extensions are skippable */
    return true;
}

/* Convenience for a frame decoder holding the pinned 6-byte header: read the
 * frame's own flags byte instead of assuming every 0xC0+ op is length-prefixed.
 * `opcode_offset` indexes the opcode inside `frame`; END_FRAME is handled by
 * the caller as a core opcode with its two CRC bytes.
 */
static inline bool kdp_frame_op_payload_length(const uint8_t *frame,
                                               size_t frame_length,
                                               size_t opcode_offset,
                                               size_t *out_length) {
    if (frame == NULL || frame_length < 6U ||
        opcode_offset >= frame_length) {
        return false;
    }
    return kdp_op_payload_length_dialect(frame[opcode_offset],
                                         frame + opcode_offset + 1U,
                                         frame_length - opcode_offset - 1U,
                                         frame[4U], out_length);
}

#endif
