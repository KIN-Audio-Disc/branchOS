/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef STREETPASS_MODULES_H
#define STREETPASS_MODULES_H

#include "streetpass/streetpass_abi.h"

/* src/streetpass_codec.c — reflected CRC-32, COBS, TLV, UTF-8 and consent. */
uint16_t sp_u16_le(const uint8_t *source);
uint32_t sp_u32_le(const uint8_t *source);
void sp_u16_le_write(uint8_t *destination, uint16_t value);
void sp_u32_le_write(uint8_t *destination, uint32_t value);
bool sp_utf8_valid(const uint8_t *data, uint16_t len);
sp_refusal_t sp_avatar_from_tlv(const uint8_t *tlv, uint16_t len, sp_avatar_profile_t *out);

/* src/streetpass_encounter.c — pure state machine over sp_event_t inputs. */
void sp_encounter_from_avatar(const sp_avatar_profile_t *avatar, uint8_t transport,
                              uint32_t seen_at_ticks, int8_t rssi_i8,
                              sp_encounter_t *out);
sp_refusal_t sp_state_step(sp_engine_t *engine, const sp_event_t *event,
                           sp_refusal_t *refusals, uint16_t cap, uint16_t *count);

/* src/streetpass_store.c — A/B generation + CRC-32 serialization. */
void sp_store_write_u16(uint8_t *destination, uint16_t value);
void sp_store_write_u32(uint8_t *destination, uint32_t value);
uint32_t sp_store_crc32_update(uint32_t crc, const uint8_t *data, uint16_t length);

#endif /* STREETPASS_MODULES_H */
