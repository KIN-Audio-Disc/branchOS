/* test_frame.c — gate `frame-dialect`.
 *
 * Known-answer gate for the two walks, with no renderer linked:
 *  1. the committed flag-clear core vectors are reproduced and decoded with
 *     their original bytes and CRC untouched;
 *  2. flagged extension vectors carry a generated u8 length that the table
 *     validates, and the CRC covers that length byte;
 *  3. a table length mismatch, and extension bytes too short to table-check,
 *     refuse the WHOLE frame by name with no op handed to the consumer;
 *  4. an unknown extension is skipped by name and the rest of the frame runs;
 *  5. a flag-blind decoder refuses every flagged frame by name, not by guess.
 */
#include <stdio.h>
#include <string.h>

#include "kdp_frame.h"
#include "ops_wire.h"

#define CAP 512

static int failures = 0;

#define CHECK(cond, msg)                                                      \
  do {                                                                        \
    if (!(cond)) {                                                            \
      printf("CHECK FAILED: %s [%s:%d]\n", (msg), __FILE__, __LINE__);        \
      failures++;                                                             \
    }                                                                         \
  } while (0)

/* Verbatim payload lines of gyrfalcon/ops/vectors/kdp_v2_core.hex and
 * kdp_v2_scene.hex. These bytes are a committed conformance pin: only the
 * harness that generated them may rewrite them. */
static const char k_core_hex[] =
    "02 03 00 01 00 00 01 41 08 02 0a 00 14 00 1e 00 "
    "28 00 00 f8 04 78 00 78 00 28 00 e0 07 08 3c 00 "
    "3c 00 b4 00 3c 00 78 00 aa 00 1f f8 03 96 00 14 "
    "00 3c 00 28 00 ff 07 0c 05 0a 00 0a 00 c8 00 64 "
    "00 01 1f 00 06 14 00 c8 00 00 01 ff ff 07 4b 49 "
    "4e 20 6f 70 73 40 00 00 00 00 78 00 78 00 02 00 "
    "00 00 00 f0 00 f0 00 08 42 41 02 c8 00 c8 00 14 "
    "00 14 00 e0 ff 00 8a 03";

static const char k_scene_hex[] =
    "02 03 00 01 00 00 01 41 08 02 0a 00 14 00 1e 00 "
    "28 00 00 f8 04 78 00 78 00 28 00 e0 07 08 3c 00 "
    "3c 00 b4 00 3c 00 78 00 aa 00 1f f8 03 96 00 14 "
    "00 3c 00 28 00 ff 07 0c 05 0a 00 0a 00 c8 00 64 "
    "00 01 1f 00 06 14 00 c8 00 00 01 ff ff 07 4b 49 "
    "4e 20 6f 70 73 0b 78 00 78 00 3c 00 00 20 00 10 "
    "80 01 07 40 00 00 00 00 78 00 78 00 02 00 00 00 "
    "00 f0 00 f0 00 08 42 41 02 c8 00 c8 00 14 00 14 "
    "00 e0 ff 00 4a 78";

/* Known-answer flagged frames. The length byte after 0xC7 is the generated
 * GFX_OP_POINT_RGBA_EXT_LENGTH (8); the CRC covers it. */
static const char k_flagged_ext_hex[] =
    "02 07 00 01 01 00 01 41 08 c7 08 0a 00 14 00 ff "
    "00 00 80 00 8d e5";
static const char k_unknown_skip_hex[] =
    "02 08 00 01 01 00 c7 08 0a 00 14 00 ff 00 00 80 "
    "fe 03 de ad be 02 1e 00 1e 00 14 00 1e 00 f8 07 "
    "00 3f e4";
static const char k_bad_length_hex[] =
    "02 09 00 01 01 00 01 41 08 c7 07 0a 00 14 00 ff "
    "00 00 80 00 d9 7d";
static const char k_unvalidatable_hex[] =
    "02 0a 00 01 01 00 c2 01 00 00 3a b7";

static size_t parse_hex(const char *text, uint8_t *out, size_t cap) {
  size_t n = 0U;
  int high = -1;
  const unsigned char *p = (const unsigned char *)text;

  for (; *p != 0U; ++p) {
    int v;
    unsigned char c = *p;
    if (c == '#') {
      while (*p != 0U && *p != '\n') {
        ++p;
      }
      continue;
    }
    if (c >= '0' && c <= '9') {
      v = (int)(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      v = (int)(c - 'a') + 10;
    } else if (c >= 'A' && c <= 'F') {
      v = (int)(c - 'A') + 10;
    } else {
      continue; /* whitespace */
    }
    if (high < 0) {
      high = v;
    } else if (n < cap) {
      out[n++] = (uint8_t)((high << 4) | v);
      high = -1;
    }
  }
  return n;
}

static void put_u16(uint8_t *p, unsigned v) {
  p[0] = (uint8_t)(v & 0xFFU);
  p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

/* ---- The op callback: what a consumer is (and is not) handed ------------- */

typedef struct {
  uint8_t opcodes[32];
  size_t lengths[32];
  int count;
} seen_ops;

static void note_op(uint8_t opcode, const uint8_t *payload, size_t len,
                    void *ctx) {
  seen_ops *seen = (seen_ops *)ctx;
  (void)payload;
  if (seen->count < (int)(sizeof(seen->opcodes) / sizeof(seen->opcodes[0]))) {
    seen->opcodes[seen->count] = opcode;
    seen->lengths[seen->count] = len;
  }
  seen->count++;
}

/* ---- 1. committed flag-clear vectors ----------------------------------- */

static void check_committed_vector(const char *what, const char *hex,
                                   int expected_ops) {
  uint8_t frame[CAP];
  size_t len = parse_hex(hex, frame, sizeof(frame));
  kdp_frame_result result;
  seen_ops seen;
  uint8_t flagged[CAP];
  kdp_frame_result flagged_result;
  uint16_t crc;

  memset(&seen, 0, sizeof(seen));
  CHECK(len > 0U && len <= sizeof(frame), "the vector parses into the arena");
  CHECK(len > (size_t)KDP_FRAME_MIN_BYTES,
        "a committed vector is longer than a bare frame");
  if (len <= (size_t)KDP_FRAME_MIN_BYTES) {
    return;
  }
  CHECK(frame[KDP_HDR_VERSION] == (uint8_t)KDP_WIRE_VERSION,
        "the committed vector is wire version 2");
  CHECK(frame[KDP_HDR_FLAGS] == 0U,
        "the committed vector has flags bit 0 clear");

  crc = (uint16_t)((uint16_t)frame[len - 2U] |
                   (uint16_t)((uint16_t)frame[len - 1U] << 8));
  CHECK(crc == kdp_crc16(frame + KDP_WIRE_HEADER_BYTES,
                         len - (size_t)KDP_WIRE_HEADER_BYTES - 3U),
        "the committed vector's CRC still covers exactly the payload bytes");

  result = kdp_frame_decode(frame, len, note_op, &seen);
  CHECK(result.status == KDP_FRAME_OK, what);
  CHECK(result.flags == 0U && result.ext_ops == 0 && result.ops_skipped == 0,
        "a flag-clear vector walks fixed core ops only");
  CHECK(result.ops_seen == expected_ops && result.ops_handed == expected_ops &&
        seen.count == expected_ops,
        "every content op of the committed vector is decoded once");
  CHECK(kdp_frame_flag_blind(frame, len) == NULL,
        "a flag-blind decoder accepts a flag-clear frame");

  /* The header is outside the CRC: flipping only the flag keeps the same
   * bytes valid, and a core-only flagged frame is legal (owner decision 3). */
  memcpy(flagged, frame, len);
  flagged[KDP_HDR_FLAGS] = (uint8_t)KDP_FLAG_EXTENSIONS;
  memset(&seen, 0, sizeof(seen));
  flagged_result = kdp_frame_decode(flagged, len, note_op, &seen);
  CHECK(flagged_result.status == KDP_FRAME_OK,
        "a flagged frame carrying only core ops stays valid");
  CHECK(flagged_result.flags == KDP_FLAG_EXTENSIONS &&
        flagged_result.ext_ops == 0 &&
        flagged_result.ops_seen == expected_ops &&
        flagged_result.ops_handed == expected_ops,
        "the fixed walk covers core ops in either dialect");
  CHECK(strcmp(kdp_frame_flag_blind(flagged, len),
               "KDP_FLAG_BLIND_REFUSED_FLAGGED_FRAME") == 0,
        "a flag-blind decoder refuses a flagged frame BY NAME");
}

/* ---- 2. CRC known answer ------------------------------------------------ */

static void test_crc(void) {
  static const char digits[] = "123456789";
  CHECK(kdp_crc16((const uint8_t *)digits, sizeof(digits) - 1U) == 0x29B1U,
        "CRC-16/CCITT-FALSE known answer is 0x29B1");
}

/* ---- 3. generated extension lengths, emission and validation ----------- */

static void test_flagged_frame(void) {
  uint8_t frame[CAP];
  uint8_t emitted[CAP];
  size_t len = parse_hex(k_flagged_ext_hex, frame, sizeof(frame));
  kdp_frame_result result;
  seen_ops seen;
  kdp_frame_writer w;
  uint8_t clear_payload[GFX_OP_CLEAR_PAYLOAD];
  uint8_t point_payload[GFX_OP_POINT_RGBA_PAYLOAD];

  CHECK(GFX_OP_POINT_RGBA_EXT_LENGTH == GFX_OP_POINT_RGBA_PAYLOAD,
        "the generated extension length is the table's payload byte count");
  CHECK(GFX_OP_POINT_RGBA_EXT_LENGTH == 8U,
        "the pinned extension length is 8 bytes");
  CHECK(GFX_OP_INPUT_DESC_EXT_LENGTH == 5U &&
        GFX_OP_TEXT_ANGLE_EXT_LENGTH(3U) == 14U,
        "the generator derives fixed and blob extension lengths from the table");

  memset(&seen, 0, sizeof(seen));
  result = kdp_frame_decode(frame, len, note_op, &seen);
  CHECK(result.status == KDP_FRAME_OK, "the flagged extension vector decodes");
  CHECK(result.flags == KDP_FLAG_EXTENSIONS && result.ext_ops == 1 &&
        result.ext_validated == 1 && result.ops_skipped == 0,
        "a known extension's generated length is validated against the table");
  CHECK(result.ops_seen == 2 && result.ops_handed == 2 && seen.count == 2,
        "the core op and the extension op are both handed to the consumer");
  CHECK(seen.opcodes[0] == (uint8_t)GFX_OP_CLEAR &&
        seen.lengths[0] == GFX_OP_CLEAR_PAYLOAD,
        "the core op keeps its fixed payload");
  CHECK(seen.opcodes[1] == (uint8_t)GFX_OP_POINT_RGBA &&
        seen.lengths[1] == GFX_OP_POINT_RGBA_EXT_LENGTH,
        "the extension callback sees payload bytes without the length byte");
  CHECK(strcmp(kdp_frame_flag_blind(frame, len),
               "KDP_FLAG_BLIND_REFUSED_FLAGGED_FRAME") == 0,
        "a flagged extension frame is refused by name by a flag-blind decoder");

  /* Emit the same picture with kdp. The writer takes only table payload bytes;
   * it writes the generated length itself. */
  CHECK(kdp_frame_begin(&w, emitted, sizeof(emitted), 0x07U,
                        KDP_FLAG_EXTENSIONS) == KDP_FRAME_OK,
        "a flagged frame begins");
  clear_payload[0] = 0x41U;
  clear_payload[1] = 0x08U;
  put_u16(point_payload + GFX_OP_POINT_RGBA_X_OFF, 10U);
  put_u16(point_payload + GFX_OP_POINT_RGBA_Y_OFF, 20U);
  point_payload[GFX_OP_POINT_RGBA_R_OFF] = 0xFFU;
  point_payload[GFX_OP_POINT_RGBA_G_OFF] = 0x00U;
  point_payload[GFX_OP_POINT_RGBA_B_OFF] = 0x00U;
  point_payload[GFX_OP_POINT_RGBA_A_OFF] = 0x80U;
  CHECK(kdp_frame_append(&w, (uint8_t)GFX_OP_CLEAR, clear_payload,
                         sizeof(clear_payload)) == KDP_FRAME_OK,
        "the core op is appended");
  CHECK(kdp_frame_append(&w, (uint8_t)GFX_OP_POINT_RGBA, point_payload,
                         sizeof(point_payload)) == KDP_FRAME_OK,
        "the extension op is appended without a caller-written length");
  CHECK(kdp_frame_end(&w) == KDP_FRAME_OK, "the flagged frame closes");
  CHECK(kdp_frame_len(&w) == len && memcmp(emitted, frame, len) == 0,
        "kdp emission reproduces the flagged vector byte for byte");
}

/* ---- 4. named refusals -------------------------------------------------- */

static void expect_named_refusal(const char *what, const char *hex,
                                 kdp_frame_status want, const char *status_name,
                                 const char *reason) {
  uint8_t frame[CAP];
  size_t len = parse_hex(hex, frame, sizeof(frame));
  kdp_frame_result result;
  seen_ops seen;

  memset(&seen, 0, sizeof(seen));
  result = kdp_frame_decode(frame, len, note_op, &seen);
  CHECK(result.status == want, what);
  CHECK(result.reason != NULL && strcmp(result.reason, reason) == 0,
        "the refusal carries its own name");
  CHECK(strcmp(kdp_frame_status_name(result.status), status_name) == 0,
        "the status name agrees with the named refusal");
  CHECK(seen.count == 0 && result.ops_handed == 0,
        "a refused frame hands no op to the consumer");
}

static void test_refusals(void) {
  expect_named_refusal(
      "a known extension whose length does not match the table is refused",
      k_bad_length_hex, KDP_FRAME_EXT_LENGTH_MISMATCH,
      "KDP_FRAME_EXT_LENGTH_MISMATCH", "KDP_EXT_LENGTH_MISMATCH");
  expect_named_refusal(
      "extension bytes too short for a table length check are refused",
      k_unvalidatable_hex, KDP_FRAME_EXT_UNVALIDATABLE,
      "KDP_FRAME_EXT_UNVALIDATABLE", "KDP_EXT_LENGTH_UNVALIDATABLE");
}

/* ---- 5. unknown extension skip ---------------------------------------- */

static void test_unknown_skip(void) {
  uint8_t frame[CAP];
  size_t len = parse_hex(k_unknown_skip_hex, frame, sizeof(frame));
  kdp_frame_result result;
  seen_ops seen;

  memset(&seen, 0, sizeof(seen));
  result = kdp_frame_decode(frame, len, note_op, &seen);
  CHECK(result.status == KDP_FRAME_OK,
        "a flagged frame with an unknown extension still decodes");
  CHECK(result.ops_skipped == 1 && result.first_skipped_opcode == 0xFEU &&
        strcmp(result.first_skipped_reason,
               "KDP_UNKNOWN_EXTENSION_SKIPPED") == 0,
        "the unknown extension is skipped BY NAME");
  CHECK(result.ext_ops == 2 && result.ext_validated == 1 &&
        result.ops_seen == 3 && result.ops_handed == 2,
        "the known extension is validated and both known ops still run");
  CHECK(seen.opcodes[0] == (uint8_t)GFX_OP_POINT_RGBA &&
        seen.opcodes[1] == (uint8_t)GFX_OP_FILL_RECT,
        "skipping the unknown op keeps the rest of the frame in step");
}

int main(void) {
  test_crc();
  check_committed_vector("the portable core vector decodes unchanged",
                         k_core_hex, 11);
  check_committed_vector("the full core vector decodes unchanged",
                         k_scene_hex, 12);
  test_flagged_frame();
  test_refusals();
  test_unknown_skip();
  if (failures != 0) {
    printf("FAILURES: %d (gate frame-dialect)\n", failures);
    return 1;
  }
  printf("OK frame-dialect\n");
  return 0;
}
