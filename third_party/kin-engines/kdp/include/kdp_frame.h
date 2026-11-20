/* kdp_frame.h — the KDP v2 frame writer, decoder and dialect refusals.
 *
 * KDP v0.0.1 owns the op table (ops/ops.json) and the framing; gyrfalcon owns
 * every pixel verb. This header is protocol only: a decoder calls back with
 * decoded ops, it never rasterises and never imports the renderer.
 *
 * Wire (docs/KDP_V0.0.1_ADR.md):
 *
 *   header := u8 version(2), u8 frame_seq, u8 chunk_index, u8 chunk_count,
 *             u8 flags, u8 reserved(0)          -- 6 bytes, outside the CRC
 *   op     := u8 opcode, payload fields in table order, blob when declared
 *   ext    := u8 opcode(0xC0+), u8 n, payload[n]  -- only when flags bit 0 set
 *   frame  := header op* END_FRAME(u16 crc16)
 *
 * Flags bit 0 clear is the CLOSED fixed walk: payload sizes come from the
 * generated table, and an unknown opcode is MALFORMED. Bit 0 set opens the
 * extension walk for 0xC0+ only: the generated u8 length n must equal the
 * table's payload bytes for a KNOWN extension, and an UNKNOWN extension is
 * skipped and named. Core opcodes are fixed-walk in both dialects, so a
 * flagged frame may mix them with extensions without changing their bytes.
 *
 * CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflection, no final xor)
 * covers all payload bytes after the header, including generated length
 * bytes, up to but excluding END_FRAME. Known answer for "123456789": 0x29B1.
 * The header is outside it, so a flipped flag cannot be detected by CRC: a
 * flagged frame whose extension bytes cannot be table-validated is refused
 * by name, and a flag-blind older decoder refuses every flagged frame by
 * name instead of guessing a walk.
 */
#ifndef KDP_FRAME_H
#define KDP_FRAME_H

#include <stddef.h>
#include <stdint.h>

#include "kdp_version.h"

#define KDP_WIRE_VERSION       2U
#define KDP_WIRE_HEADER_BYTES  6U
#define KDP_FRAME_MIN_BYTES    9U /* header + END_FRAME opcode + CRC */

enum {
  KDP_HDR_VERSION = 0,
  KDP_HDR_FRAME_SEQ = 1,
  KDP_HDR_CHUNK_INDEX = 2,
  KDP_HDR_CHUNK_COUNT = 3,
  KDP_HDR_FLAGS = 4,
  KDP_HDR_RESERVED = 5
};

#define KDP_FLAG_EXTENSIONS    0x01U
#define KDP_EXT_MIN_OPCODE     0xC0U

/* End frame is framing, never content: its CRC covers the payload before it.
 * Its payload is the two CRC bytes; the opcode itself is not counted as an
 * emitted op. */
#define KDP_OP_END_FRAME       0x00U

typedef enum {
  KDP_FRAME_OK = 0,
  KDP_FRAME_BAD_ARG,
  KDP_FRAME_FULL,
  KDP_FRAME_NOT_OPEN,
  KDP_FRAME_TOO_SHORT,
  KDP_FRAME_BAD_VERSION,
  KDP_FRAME_BAD_FLAGS,
  KDP_FRAME_MALFORMED,
  KDP_FRAME_BAD_CRC,
  KDP_FRAME_EXT_LENGTH_MISMATCH,
  KDP_FRAME_EXT_UNVALIDATABLE,
  KDP_FRAME_EXT_TOO_LONG
} kdp_frame_status;

/* Stable refusal names, for logs and for named-refusal gates. */
const char *kdp_frame_status_name(kdp_frame_status status);

/* CRC-16/CCITT-FALSE. Freestanding, byte-wise, table-free. */
uint16_t kdp_crc16(const uint8_t *bytes, size_t count);

/* ---- Writer ------------------------------------------------------------- */

typedef struct {
  uint8_t *buf;      /* caller-owned arena, >= cap bytes */
  size_t cap;
  size_t len;        /* bytes committed, including the 6-byte header */
  uint8_t frame_seq;
  uint8_t flags;     /* KDP_FLAG_EXTENSIONS or 0 */
  int open;
  int ops;           /* content ops; END_FRAME is not one */
  int dropped;       /* appends refused because the arena was short */
} kdp_frame_writer;

/* Start a frame. `flags` must be 0 or KDP_FLAG_EXTENSIONS; any other bit and
 * a nonzero reserved byte are refused by name. */
kdp_frame_status kdp_frame_begin(kdp_frame_writer *writer, uint8_t *buf,
                                 size_t cap, uint8_t frame_seq, uint8_t flags);

/* Transport chunk fields are carried by the header but not owned by it. */
kdp_frame_status kdp_frame_set_chunk(kdp_frame_writer *writer,
                                     uint8_t chunk_index, uint8_t chunk_count);

/* Append one KNOWN op. `payload` is the table's field bytes (without the
 * opcode and without an extension length). The length byte, when the dialect
 * needs one, comes from the generated layout row in ops/generated/ops_layout.inc;
 * a caller cannot supply it. The payload size is checked against that row, so
 * a field-order drift cannot produce a frame the decoder misreads. */
kdp_frame_status kdp_frame_append(kdp_frame_writer *writer, uint8_t opcode,
                                  const uint8_t *payload, size_t payload_len);

/* Append an op absent from the table under the extension dialect. This is the
 * only API that takes an explicit wire length: there is no generated length
 * to use for an opcode the table does not declare. Known opcodes are refused
 * here so no caller can bypass the table-derived length. */
kdp_frame_status kdp_frame_append_unknown_ext(kdp_frame_writer *writer,
                                              uint8_t opcode,
                                              const uint8_t *payload,
                                              size_t payload_len);

/* Append END_FRAME + CRC. On KDP_FRAME_FULL the frame is still open, so the
 * caller may drop ops and retry. */
kdp_frame_status kdp_frame_end(kdp_frame_writer *writer);

size_t kdp_frame_len(const kdp_frame_writer *writer);

/* ---- Decoder ------------------------------------------------------------ */

typedef void (*kdp_frame_op_fn)(uint8_t opcode, const uint8_t *payload,
                                size_t payload_len, void *ctx);

typedef struct {
  kdp_frame_status status;
  const char *reason;          /* a named refusal, or NULL when OK */
  const char *op_name;         /* generated table name, when known */
  uint8_t flags;
  uint8_t opcode;
  size_t offset;
  int ops_seen;                /* content ops walked */
  int ops_handed;              /* ops delivered to the callback */
  int ops_skipped;             /* unknown extensions, skipped by name */
  int ext_ops;                 /* extension-range ops seen */
  int ext_validated;           /* known extension lengths checked vs table */
  uint8_t first_skipped_opcode;
  const char *first_skipped_reason;
} kdp_frame_result;

/* Validate the whole frame first (layout, lengths, CRC), then call `op` for
 * each content op in a second pass, so a refused frame has no side effects.
 * `op` may be NULL for validation only. */
kdp_frame_result kdp_frame_decode(const uint8_t *frame, size_t len,
                                  kdp_frame_op_fn op, void *ctx);

/* What an older, flag-blind decoder does: it refuses a flagged frame BY NAME
 * before reading any op. Returns NULL only for a frame it may decode. */
const char *kdp_frame_flag_blind(const uint8_t *frame, size_t len);

/* Table-derived payload size for one op, from the generated layout row.
 * Returns SIZE_MAX for an unknown opcode or a truncated variable payload. */
size_t kdp_op_payload_size(uint8_t opcode, const uint8_t *payload,
                           size_t available);

#endif /* KDP_FRAME_H */
