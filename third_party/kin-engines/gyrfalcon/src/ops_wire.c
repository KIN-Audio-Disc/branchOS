/* ops_wire.c — the frame arena, the byte-wise field codec, the CRC, and the
 * payload-layout table the executor walks.
 *
 * Everything here is generated-from or checked-against ops/ops.json:
 * `ops_layout.inc` is emitted by tools/genops/genops.py, so the sizes in this
 * file cannot disagree with the table without a red `--check`. The hand-written
 * half is only behaviour: bounds, endianness, CRC and the writer's commit rule.
 *
 * Freestanding: no libc calls, no allocation, no float, no clock. The only
 * external state is the caller's arena.
 */
#include "gyrfalcon_ops.h"

/* The layout table. One row per wire op, straight from the generator; the
 * order is the table's order, which is why `gfx_op_layout_at` is stable and
 * the gate can iterate it. */
static const gfx_op_layout g_layouts[] = {
#define GFX_WIRE_ROW(ident, opcode, fixed, blob, unit, len_off, name) \
  {(uint8_t)(opcode), (uint8_t)(blob), (uint16_t)(fixed), (uint16_t)(unit), \
   (uint8_t)(len_off), name},
#include "ops_layout.inc"
#undef GFX_WIRE_ROW
};

#define LAYOUT_COUNT (sizeof(g_layouts) / sizeof(g_layouts[0]))

size_t gfx_op_layout_count(void) { return LAYOUT_COUNT; }

const gfx_op_layout *gfx_op_layout_at(size_t index) {
  if (index >= LAYOUT_COUNT) {
    return NULL;
  }
  return &g_layouts[index];
}

const gfx_op_layout *gfx_op_layout_find(uint8_t opcode) {
  size_t i;
  for (i = 0U; i < LAYOUT_COUNT; ++i) {
    if (g_layouts[i].opcode == opcode) {
      return &g_layouts[i];
    }
  }
  return NULL;
}

size_t gfx_op_payload_size(const gfx_op_layout *layout, const uint8_t *payload,
                           size_t available) {
  size_t total;

  if (layout == NULL || payload == NULL) {
    return SIZE_MAX;
  }
  total = (size_t)layout->fixed;
  if (available < total) {
    /* The fixed part itself is truncated: the length field (if any) may not
     * even be present, so there is nothing safe to read. */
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
    total += (size_t)gfxi_get_u16(payload + layout->len_off) *
             (size_t)layout->unit;
    break;
  }
  case GFX_BLOB_CONST:
    total += (size_t)layout->unit;
    break;
  default:
    /* A blob kind the generator never emits: treat as malformed rather than
     * guess a length, because a guess desynchronises the rest of the frame. */
    return SIZE_MAX;
  }

  if (total > available) {
    return SIZE_MAX;
  }
  return total;
}

/* ---- Byte-wise little-endian field IO ----------------------------------- */

void gfxi_put_u8(uint8_t *dst, uint8_t v) { dst[0] = v; }

void gfxi_put_u16(uint8_t *dst, uint16_t v) {
  dst[0] = (uint8_t)(v & 0xFFU);
  dst[1] = (uint8_t)((v >> 8) & 0xFFU);
}

void gfxi_put_i16(uint8_t *dst, int16_t v) {
  gfxi_put_u16(dst, (uint16_t)v);
}

void gfxi_put_u32(uint8_t *dst, uint32_t v) {
  dst[0] = (uint8_t)(v & 0xFFU);
  dst[1] = (uint8_t)((v >> 8) & 0xFFU);
  dst[2] = (uint8_t)((v >> 16) & 0xFFU);
  dst[3] = (uint8_t)((v >> 24) & 0xFFU);
}

void gfxi_put_i32(uint8_t *dst, int32_t v) { gfxi_put_u32(dst, (uint32_t)v); }

uint8_t gfxi_get_u8(const uint8_t *src) { return src[0]; }

uint16_t gfxi_get_u16(const uint8_t *src) {
  return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8));
}

int16_t gfxi_get_i16(const uint8_t *src) { return (int16_t)gfxi_get_u16(src); }

uint32_t gfxi_get_u32(const uint8_t *src) {
  return (uint32_t)src[0] | ((uint32_t)src[1] << 8) |
         ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
}

int32_t gfxi_get_i32(const uint8_t *src) { return (int32_t)gfxi_get_u32(src); }

/* ---- CRC ---------------------------------------------------------------- */

uint16_t gfx_crc16(const uint8_t *bytes, size_t count) {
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

/* ---- Wire colour -------------------------------------------------------- */

lk_rgba gfx_rgb565_to_rgba(uint16_t v565) {
  lk_rgba out;
  uint32_t r5 = (uint32_t)((v565 >> 11) & 0x1FU);
  uint32_t g6 = (uint32_t)((v565 >> 5) & 0x3FU);
  uint32_t b5 = (uint32_t)(v565 & 0x1FU);

  /* Exact integer widening: 0 -> 0, max -> 255, monotone in between, no
   * rounding error a float path could differ on. */
  out.r = (uint8_t)((r5 * 255U + 15U) / 31U);
  out.g = (uint8_t)((g6 * 255U + 31U) / 63U);
  out.b = (uint8_t)((b5 * 255U + 15U) / 31U);
  out.a = 255U;
  return out;
}

uint16_t gfx_rgb565_from_rgba(lk_rgba c) {
  uint16_t r5 = (uint16_t)((uint16_t)c.r >> 3);
  uint16_t g6 = (uint16_t)((uint16_t)c.g >> 2);
  uint16_t b5 = (uint16_t)((uint16_t)c.b >> 3);

  return (uint16_t)((uint16_t)(r5 << 11) | (uint16_t)(g6 << 5) | b5);
}

/* ---- Writer ------------------------------------------------------------- */

int gfx_op_begin(gfx_op_writer *writer, uint8_t *buf, size_t cap,
                 uint8_t frame_seq) {
  if (writer == NULL || buf == NULL ||
      cap < (size_t)GFX_WIRE_HEADER_BYTES + 3U) {
    return GFX_OP_BAD_ARG;
  }

  writer->buf = buf;
  writer->cap = cap;
  writer->len = (size_t)GFX_WIRE_HEADER_BYTES;
  writer->frame_seq = frame_seq;
  writer->open = 1;
  writer->ops = 0;
  writer->dropped = 0;

  buf[GFX_WIRE_HDR_VERSION] = (uint8_t)GFX_WIRE_VERSION;
  buf[GFX_WIRE_HDR_FRAME_SEQ] = frame_seq;
  buf[GFX_WIRE_HDR_CHUNK_INDEX] = 0U;
  buf[GFX_WIRE_HDR_CHUNK_COUNT] = 1U;
  buf[GFX_WIRE_HDR_FLAGS] = 0U;
  buf[GFX_WIRE_HDR_RESERVED] = 0U;
  return GFX_OP_OK;
}

int gfx_op_set_chunk(gfx_op_writer *writer, uint8_t chunk_index,
                     uint8_t chunk_count) {
  if (writer == NULL || writer->buf == NULL || !writer->open ||
      chunk_count == 0U || chunk_index >= chunk_count) {
    return GFX_OP_BAD_ARG;
  }
  writer->buf[GFX_WIRE_HDR_CHUNK_INDEX] = chunk_index;
  writer->buf[GFX_WIRE_HDR_CHUNK_COUNT] = chunk_count;
  return GFX_OP_OK;
}

uint8_t *gfx_op_reserve(gfx_op_writer *writer, size_t payload) {
  uint8_t *slot;

  if (writer == NULL || writer->buf == NULL || !writer->open) {
    return NULL;
  }
  if (payload > writer->cap) {
    writer->dropped++;
    return NULL;
  }
  /* +1 for the opcode byte. payload <= cap, so this cannot wrap. */
  if (writer->len + payload + 1U > writer->cap) {
    writer->dropped++;
    return NULL;
  }

  slot = writer->buf + writer->len;
  writer->len += payload + 1U;
  writer->ops++;
  return slot;
}

int gfx_op_end(gfx_op_writer *writer) {
  uint8_t *p;
  size_t payload_len;
  uint16_t crc;

  if (writer == NULL || writer->buf == NULL || !writer->open) {
    return GFX_OP_NOT_OPEN;
  }
  /* END_FRAME is opcode + u16 CRC: reserve the 2 payload bytes, the opcode
   * byte comes with the reservation. Reserving 3 would leave a stray byte
   * after the CRC, which the decoder (correctly) rejects as a trailing byte. */
  p = gfx_op_reserve(writer, 2U);
  if (p == NULL) {
    return GFX_OP_FULL;
  }
  /* END_FRAME is framing, not content: `ops` counts what a renderer draws. */
  writer->ops--;

  payload_len = (writer->len - 3U) - (size_t)GFX_WIRE_HEADER_BYTES;
  crc = gfx_crc16(writer->buf + GFX_WIRE_HEADER_BYTES, payload_len);

  p[0] = (uint8_t)GFX_OP_END_FRAME;
  gfxi_put_u16(p + 1U, crc);
  writer->open = 0;
  return GFX_OP_OK;
}

size_t gfx_op_frame_len(const gfx_op_writer *writer) {
  if (writer == NULL) {
    return 0U;
  }
  return writer->len;
}
