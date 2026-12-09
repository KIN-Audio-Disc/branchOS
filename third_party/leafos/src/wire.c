/* wire.c — the shared little-endian and CRC helpers (leafos_wire.h).
 *
 * One implementation for both frozen images: a drift between the LK01 and
 * LU01 copies is a format change nobody declared. */
#include "leafos_wire.h"

void lk_wire_put_u16(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

void lk_wire_put_u32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
  p[2] = (uint8_t)((v >> 16) & 0xFFu);
  p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

uint32_t lk_wire_get_u16(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

uint32_t lk_wire_get_u32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

uint32_t lk_wire_crc_step(uint32_t crc, const uint8_t *buf, size_t n) {
  size_t i;
  int k;
  for (i = 0; i < n; i++) {
    crc ^= buf[i];
    for (k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (LK_WIRE_CRC_POLY & (0u - (crc & 1u)));
  }
  return crc;
}

uint32_t lk_wire_crc32(const uint8_t *buf, size_t n) {
  return lk_wire_crc_step(LK_WIRE_CRC_INIT, buf, n) ^ LK_WIRE_CRC_INIT;
}
