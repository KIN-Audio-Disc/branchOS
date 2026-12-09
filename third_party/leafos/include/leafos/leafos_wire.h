/* leafos_wire.h — the ONE byte-order and CRC authority for persisted images.
 *
 * The LK01 settings blob (src/save.c) and the LU01 user image (src/user.c) are
 * FROZEN wire formats. These helpers must keep producing exactly the bytes
 * each file produced when it owned a private copy: little-endian u16/u32 and
 * the reflected CRC-32 (poly 0xEDB88320, init and final 0xFFFFFFFF).
 *
 * INTEGER ONLY (AGENTS.md §2): no float, no heap, no host byte-order
 * dependence.
 */
#ifndef LEAFOS_WIRE_H
#define LEAFOS_WIRE_H

#include <stddef.h>
#include <stdint.h>

#define LK_WIRE_CRC_POLY 0xEDB88320u
#define LK_WIRE_CRC_INIT 0xFFFFFFFFu

void lk_wire_put_u16(uint8_t *p, uint32_t v);
void lk_wire_put_u32(uint8_t *p, uint32_t v);
uint32_t lk_wire_get_u16(const uint8_t *p);
uint32_t lk_wire_get_u32(const uint8_t *p);
/* Incremental step; lk_wire_crc32 is the init/final wrapper callers want. */
uint32_t lk_wire_crc_step(uint32_t crc, const uint8_t *buf, size_t n);
uint32_t lk_wire_crc32(const uint8_t *buf, size_t n);

#endif
