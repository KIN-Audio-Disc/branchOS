/* frame.c — KDP framing over the generated op table.
 *
 * No renderer, no allocation, no libc, no clock. The only authority for an
 * op's payload bytes is ops/generated/ops_layout.inc, emitted from
 * ops/ops.json by tools/genops/genops.py; this file adds only the two walks,
 * CRC, bounds and the named refusals described in kdp_frame.h.
 */
#include "kdp_frame.h"

#include "ops_wire.h"

typedef struct {
  uint8_t opcode;
  uint8_t blob;
  uint16_t fixed;
  uint16_t unit;
  uint8_t len_off;
  const char *name;
} kdp_op_layout;

static const kdp_op_layout g_layouts[] = {
#define GFX_WIRE_ROW(ident, opcode, fixed, blob, unit, len_off, name) \
  {(uint8_t)(opcode), (uint8_t)(blob), (uint16_t)(fixed), (uint16_t)(unit), \
   (uint8_t)(len_off), name},
#include "ops_layout.inc"
#undef GFX_WIRE_ROW
};

#define LAYOUT_COUNT (sizeof(g_layouts) / sizeof(g_layouts[0]))

static const kdp_op_layout *find_layout(uint8_t opcode) {
  size_t i;
  for (i = 0U; i < LAYOUT_COUNT; ++i) {
    if (g_layouts[i].opcode == opcode) {
      return &g_layouts[i];
    }
  }
  return NULL;
}

/* Table payload bytes, given the bytes AFTER the opcode (and, for a known
 * extension under the flagged walk, AFTER its length byte). */
static size_t layout_payload_size(const kdp_op_layout *layout,
                                  const uint8_t *payload, size_t available) {
  size_t total;

  if (layout == NULL || payload == NULL) {
    return SIZE_MAX;
  }
  total = (size_t)layout->fixed;
  if (available < total) {
    return SIZE_MAX;
  }
  switch (layout->blob) {
  case GFX_BLOB_NONE:
    break;
  case GFX_BLOB_LEN8:
    if ((size_t)layout->len_off >= total) {
      return SIZE_MAX;
    }
    total += (size_t)payload[layout->len_off] * (size_t)layout->unit;
    break;
  case GFX_BLOB_LEN16: {
    size_t need = (size_t)layout->len_off + 2U;
    if (need > total) {
      return SIZE_MAX;
    }
    total += (size_t)((uint16_t)payload[layout->len_off] |
                      (uint16_t)((uint16_t)payload[layout->len_off + 1U] << 8)) *
             (size_t)layout->unit;
    break;
  }
  case GFX_BLOB_CONST:
    total += (size_t)layout->unit;
    break;
  default:
    return SIZE_MAX;
  }
  if (total > available) {
    return SIZE_MAX;
  }
  return total;
}

size_t kdp_op_payload_size(uint8_t opcode, const uint8_t *payload,
                           size_t available) {
  return layout_payload_size(find_layout(opcode), payload, available);
}

const char *kdp_frame_status_name(kdp_frame_status status) {
  switch (status) {
  case KDP_FRAME_OK:                   return "KDP_FRAME_OK";
  case KDP_FRAME_BAD_ARG:              return "KDP_FRAME_BAD_ARG";
  case KDP_FRAME_FULL:                 return "KDP_FRAME_FULL";
  case KDP_FRAME_NOT_OPEN:             return "KDP_FRAME_NOT_OPEN";
  case KDP_FRAME_TOO_SHORT:            return "KDP_FRAME_TOO_SHORT";
  case KDP_FRAME_BAD_VERSION:          return "KDP_FRAME_BAD_VERSION";
  case KDP_FRAME_BAD_FLAGS:            return "KDP_FRAME_BAD_FLAGS";
  case KDP_FRAME_MALFORMED:            return "KDP_FRAME_MALFORMED";
  case KDP_FRAME_BAD_CRC:              return "KDP_FRAME_BAD_CRC";
  case KDP_FRAME_EXT_LENGTH_MISMATCH:  return "KDP_FRAME_EXT_LENGTH_MISMATCH";
  case KDP_FRAME_EXT_UNVALIDATABLE:    return "KDP_FRAME_EXT_UNVALIDATABLE";
  case KDP_FRAME_EXT_TOO_LONG:         return "KDP_FRAME_EXT_TOO_LONG";
  default:                             return "KDP_FRAME_UNKNOWN_STATUS";
  }
}

/* ---- CRC ---------------------------------------------------------------- */

uint16_t kdp_crc16(const uint8_t *bytes, size_t count) {
  uint16_t crc = 0xFFFFU;
  size_t i;
  int bit;

  for (i = 0U; i < count; ++i) {
    crc ^= (uint16_t)((uint16_t)bytes[i] << 8);
    for (bit = 0; bit < 8; ++bit) {
      if ((crc & 0x8000U) != 0U) {
        crc = (uint16_t)((uint16_t)(crc << 1) ^ 0x1021U);
      } else {
        crc = (uint16_t)(crc << 1);
      }
    }
  }
  return crc;
}

static void put_u16(uint8_t *dst, uint16_t v) {
  dst[0] = (uint8_t)(v & 0xFFU);
  dst[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static uint16_t get_u16(const uint8_t *src) {
  return (uint16_t)((uint16_t)src[0] | (uint16_t)((uint16_t)src[1] << 8));
}

static void copy_bytes(uint8_t *dst, const uint8_t *src, size_t count) {
  size_t i;
  for (i = 0U; i < count; ++i) {
    dst[i] = src[i];
  }
}

/* ---- Writer ------------------------------------------------------------- */

static uint8_t *reserve_op(kdp_frame_writer *writer, size_t payload) {
  uint8_t *slot;

  if (writer == NULL || writer->buf == NULL || !writer->open) {
    return NULL;
  }
  if (writer->len >= writer->cap ||
      payload > writer->cap - writer->len - 1U) {
    writer->dropped++;
    return NULL;
  }
  slot = writer->buf + writer->len;
  writer->len += payload + 1U; /* +1 for the opcode */
  writer->ops++;
  return slot;
}

kdp_frame_status kdp_frame_begin(kdp_frame_writer *writer, uint8_t *buf,
                                 size_t cap, uint8_t frame_seq, uint8_t flags) {
  if (writer == NULL || buf == NULL || cap < (size_t)KDP_FRAME_MIN_BYTES ||
      (flags & (uint8_t)~KDP_FLAG_EXTENSIONS) != 0U) {
    return KDP_FRAME_BAD_ARG;
  }
  writer->buf = buf;
  writer->cap = cap;
  writer->len = (size_t)KDP_WIRE_HEADER_BYTES;
  writer->frame_seq = frame_seq;
  writer->flags = flags;
  writer->open = 1;
  writer->ops = 0;
  writer->dropped = 0;

  buf[KDP_HDR_VERSION] = (uint8_t)KDP_WIRE_VERSION;
  buf[KDP_HDR_FRAME_SEQ] = frame_seq;
  buf[KDP_HDR_CHUNK_INDEX] = 0U;
  buf[KDP_HDR_CHUNK_COUNT] = 1U;
  buf[KDP_HDR_FLAGS] = flags;
  buf[KDP_HDR_RESERVED] = 0U;
  return KDP_FRAME_OK;
}

kdp_frame_status kdp_frame_set_chunk(kdp_frame_writer *writer,
                                     uint8_t chunk_index, uint8_t chunk_count) {
  if (writer == NULL || writer->buf == NULL || !writer->open ||
      chunk_count == 0U || chunk_index >= chunk_count) {
    return KDP_FRAME_BAD_ARG;
  }
  writer->buf[KDP_HDR_CHUNK_INDEX] = chunk_index;
  writer->buf[KDP_HDR_CHUNK_COUNT] = chunk_count;
  return KDP_FRAME_OK;
}

kdp_frame_status kdp_frame_append(kdp_frame_writer *writer, uint8_t opcode,
                                  const uint8_t *payload, size_t payload_len) {
  const kdp_op_layout *layout;
  size_t expected;
  uint8_t *slot;
  int flagged_ext;

  if (writer == NULL || writer->buf == NULL || !writer->open ||
      opcode == (uint8_t)KDP_OP_END_FRAME ||
      (payload_len != 0U && payload == NULL)) {
    return KDP_FRAME_BAD_ARG;
  }
  layout = find_layout(opcode);
  if (layout == NULL) {
    /* Unknown ops have no generated length; append_unknown_ext is the only
     * way onto the wire for them, and only in the extension dialect. */
    return KDP_FRAME_BAD_ARG;
  }
  expected = layout_payload_size(layout, payload, payload_len);
  if (expected != payload_len) {
    return KDP_FRAME_BAD_ARG;
  }
  flagged_ext = ((writer->flags & KDP_FLAG_EXTENSIONS) != 0U &&
                 opcode >= (uint8_t)KDP_EXT_MIN_OPCODE);
  if (flagged_ext && payload_len > 255U) {
    /* The generated u8 length cannot express it; refuse the op whole. */
    return KDP_FRAME_EXT_TOO_LONG;
  }

  slot = reserve_op(writer, payload_len + (flagged_ext ? 1U : 0U));
  if (slot == NULL) {
    return KDP_FRAME_FULL;
  }
  slot[0] = opcode;
  if (flagged_ext) {
    /* No caller supplies this byte: it is the table's payload size. */
    slot[1] = (uint8_t)expected;
    copy_bytes(slot + 2U, payload, payload_len);
  } else {
    copy_bytes(slot + 1U, payload, payload_len);
  }
  return KDP_FRAME_OK;
}

kdp_frame_status kdp_frame_append_unknown_ext(kdp_frame_writer *writer,
                                              uint8_t opcode,
                                              const uint8_t *payload,
                                              size_t payload_len) {
  uint8_t *slot;

  if (writer == NULL || writer->buf == NULL || !writer->open ||
      opcode < (uint8_t)KDP_EXT_MIN_OPCODE ||
      (writer->flags & KDP_FLAG_EXTENSIONS) == 0U ||
      find_layout(opcode) != NULL || payload_len > 255U ||
      (payload_len != 0U && payload == NULL)) {
    return KDP_FRAME_BAD_ARG;
  }
  slot = reserve_op(writer, payload_len + 1U); /* opcode + u8 length + payload */
  if (slot == NULL) {
    return KDP_FRAME_FULL;
  }
  slot[0] = opcode;
  slot[1] = (uint8_t)payload_len;
  copy_bytes(slot + 2U, payload, payload_len);
  return KDP_FRAME_OK;
}

kdp_frame_status kdp_frame_end(kdp_frame_writer *writer) {
  uint8_t *p;
  size_t payload_len;
  uint16_t crc;

  if (writer == NULL || writer->buf == NULL || !writer->open) {
    return KDP_FRAME_NOT_OPEN;
  }
  p = reserve_op(writer, 2U); /* END_FRAME carries only the u16 CRC */
  if (p == NULL) {
    return KDP_FRAME_FULL;
  }
  writer->ops--; /* framing, not content */
  payload_len = (writer->len - 3U) - (size_t)KDP_WIRE_HEADER_BYTES;
  crc = kdp_crc16(writer->buf + KDP_WIRE_HEADER_BYTES, payload_len);
  p[0] = (uint8_t)KDP_OP_END_FRAME;
  put_u16(p + 1U, crc);
  writer->open = 0;
  return KDP_FRAME_OK;
}

size_t kdp_frame_len(const kdp_frame_writer *writer) {
  return (writer == NULL) ? 0U : writer->len;
}

/* ---- Decoder ------------------------------------------------------------ */

static kdp_frame_result walk(const uint8_t *frame, size_t len,
                             kdp_frame_op_fn op, void *ctx) {
  kdp_frame_result result;
  size_t offset;
  size_t frame_end = 0U;
  int saw_end = 0;
  uint8_t flags;

  result.status = KDP_FRAME_OK;
  result.reason = NULL;
  result.op_name = NULL;
  result.flags = 0U;
  result.opcode = 0U;
  result.offset = 0U;
  result.ops_seen = 0;
  result.ops_handed = 0;
  result.ops_skipped = 0;
  result.ext_ops = 0;
  result.ext_validated = 0;
  result.first_skipped_opcode = 0U;
  result.first_skipped_reason = NULL;

  if (frame == NULL || len < (size_t)KDP_FRAME_MIN_BYTES) {
    result.status = KDP_FRAME_TOO_SHORT;
    result.reason = "KDP_FRAME_TOO_SHORT";
    result.offset = len;
    return result;
  }
  if (frame[KDP_HDR_VERSION] != (uint8_t)KDP_WIRE_VERSION) {
    result.status = KDP_FRAME_BAD_VERSION;
    result.reason = "KDP_FRAME_BAD_VERSION";
    result.opcode = frame[KDP_HDR_VERSION];
    return result;
  }
  flags = frame[KDP_HDR_FLAGS];
  result.flags = flags;
  if ((flags & (uint8_t)~KDP_FLAG_EXTENSIONS) != 0U ||
      frame[KDP_HDR_RESERVED] != 0U) {
    result.status = KDP_FRAME_BAD_FLAGS;
    result.reason = "KDP_FRAME_BAD_FLAGS";
    result.offset = (size_t)KDP_HDR_FLAGS;
    return result;
  }

  offset = (size_t)KDP_WIRE_HEADER_BYTES;
  while (offset < len) {
    uint8_t opcode = frame[offset];
    const kdp_op_layout *layout;
    const uint8_t *payload = NULL;
    size_t payload_len = 0U;
    size_t advance;

    if (opcode == (uint8_t)KDP_OP_END_FRAME) {
      if (len - offset != 3U) {
        result.status = KDP_FRAME_MALFORMED;
        result.reason = "KDP_END_FRAME_NOT_LAST";
        result.opcode = opcode;
        result.offset = offset;
        return result;
      }
      frame_end = offset;
      saw_end = 1;
      break;
    }

    layout = find_layout(opcode);
    result.opcode = opcode;
    result.offset = offset;
    result.op_name = (layout != NULL) ? layout->name : NULL;

    if ((flags & KDP_FLAG_EXTENSIONS) != 0U &&
        opcode >= (uint8_t)KDP_EXT_MIN_OPCODE) {
      uint8_t n;
      size_t expected;

      /* The length byte is inside the CRC and outside the header, so it is
       * the only thing that can tell a known extension's payload size. */
      if (len - offset < 2U) {
        result.status = KDP_FRAME_MALFORMED;
        result.reason = "KDP_EXT_MISSING_LENGTH";
        return result;
      }
      n = frame[offset + 1U];
      result.ext_ops++;
      if (layout != NULL) {
        expected = layout_payload_size(layout, frame + offset + 2U,
                                       len - offset - 2U);
        if (expected == SIZE_MAX) {
          result.status = KDP_FRAME_EXT_UNVALIDATABLE;
          result.reason = "KDP_EXT_LENGTH_UNVALIDATABLE";
          return result;
        }
        if ((size_t)n != expected) {
          result.status = KDP_FRAME_EXT_LENGTH_MISMATCH;
          result.reason = "KDP_EXT_LENGTH_MISMATCH";
          return result;
        }
        result.ext_validated++;
        payload = frame + offset + 2U;
        payload_len = (size_t)n;
      } else {
        if (len - offset - 2U < (size_t)n) {
          result.status = KDP_FRAME_MALFORMED;
          result.reason = "KDP_UNKNOWN_EXT_TRUNCATED";
          return result;
        }
        payload_len = (size_t)n;
        if (result.ops_skipped == 0) {
          result.first_skipped_opcode = opcode;
          result.first_skipped_reason = "KDP_UNKNOWN_EXTENSION_SKIPPED";
        }
        result.ops_skipped++;
      }
      advance = 2U + payload_len;
    } else {
      size_t expected;

      if (layout == NULL) {
        result.status = KDP_FRAME_MALFORMED;
        result.reason = "KDP_UNKNOWN_CORE_OPCODE";
        return result;
      }
      expected = layout_payload_size(layout, frame + offset + 1U,
                                     len - offset - 1U);
      if (expected == SIZE_MAX) {
        result.status = KDP_FRAME_MALFORMED;
        result.reason = "KDP_TRUNCATED_PAYLOAD";
        return result;
      }
      payload = frame + offset + 1U;
      payload_len = expected;
      advance = 1U + expected;
    }

    result.ops_seen++;
    if (payload != NULL && op != NULL) {
      op(opcode, payload, payload_len, ctx);
      result.ops_handed++;
    }
    offset += advance;
  }

  if (!saw_end) {
    result.status = KDP_FRAME_MALFORMED;
    result.reason = "KDP_MISSING_END_FRAME";
    result.offset = len;
    return result;
  }
  if (get_u16(frame + frame_end + 1U) !=
      kdp_crc16(frame + KDP_WIRE_HEADER_BYTES,
                frame_end - (size_t)KDP_WIRE_HEADER_BYTES)) {
    result.status = KDP_FRAME_BAD_CRC;
    result.reason = "KDP_FRAME_BAD_CRC";
    result.opcode = (uint8_t)KDP_OP_END_FRAME;
    result.offset = frame_end;
    return result;
  }
  result.offset = frame_end;
  result.opcode = 0U;
  result.op_name = NULL;
  return result;
}

kdp_frame_result kdp_frame_decode(const uint8_t *frame, size_t len,
                                  kdp_frame_op_fn op, void *ctx) {
  kdp_frame_result checked = walk(frame, len, NULL, NULL);

  if (checked.status != KDP_FRAME_OK) {
    return checked;
  }
  return walk(frame, len, op, ctx);
}

const char *kdp_frame_flag_blind(const uint8_t *frame, size_t len) {
  if (frame == NULL || len < (size_t)KDP_WIRE_HEADER_BYTES) {
    return "KDP_FLAG_BLIND_TOO_SHORT";
  }
  if (frame[KDP_HDR_VERSION] != (uint8_t)KDP_WIRE_VERSION) {
    return "KDP_FLAG_BLIND_BAD_VERSION";
  }
  /* A flag-blind decoder does not parse lengths or ops: the header flag is
   * enough to refuse the frame, by name, before any guess is made. */
  if ((frame[KDP_HDR_FLAGS] & KDP_FLAG_EXTENSIONS) != 0U) {
    return "KDP_FLAG_BLIND_REFUSED_FLAGGED_FRAME";
  }
  return NULL;
}
