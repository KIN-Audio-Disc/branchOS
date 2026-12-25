/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * branchOS streetpass adapter — transport-neutral front door to the portable
 * kin-streetpass/1 codec, encounter state machine and A/B generation peer store
 * in FIRMWARE/kin-wireless/streetpass/. No radio, HCI, pin or wire access lives
 * in this file.
 *
 * Hardware reality (branchOS/docs/STATUS.md:179-187): installed Apollo510L
 * BTDM v1.4.0 has NO PAwR (feature bit 5.2 = 0, no HCI 0x2069-0x206C
 * handlers). Every PaWr transport entry returns refusal 2,
 * PAWR_TRANSPORT_UNSUPPORTED. No on-device RF, HIL, flash or power claim is
 * made. Real PaWr requires a vendor-signed BLE 5.4 controller plus owner-run
 * flash/HIL/RF.
 *
 * Refusal vocabulary, consent bits and encounter dedupe rules come solely from
 * the portable engine's abi/abi.json; this adapter never invents a code or a
 * global identity.
 */
#ifndef AP510_STREETPASS_ADAPTER_H
#define AP510_STREETPASS_ADAPTER_H

#include <stdbool.h>
#include <stdint.h>

#include "streetpass/streetpass_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AP510_STREETPASS_NO_PAWR 1U

typedef struct {
    sp_engine_t engine;
    sp_peer_store_t store;
    uint32_t seen_generation; /* base generation for replay-guarded commits */
    sp_refusal_t last_refusal;
} streetpass_adapter_t;

void streetpass_adapter_init(streetpass_adapter_t *adapter);

/* Honest no-RF PaWr entry: always refuses with PAWR_TRANSPORT_UNSUPPORTED (2)
 * on BTDM v1.4.0. */
sp_refusal_t streetpass_adapter_pawr_open(streetpass_adapter_t *adapter);

/* Transport-neutral codec surface (delegates to the portable engine). */
sp_refusal_t streetpass_adapter_encode_avatar(const sp_avatar_profile_t *profile, uint8_t *frame,
                                              uint16_t cap, uint16_t *len);
sp_refusal_t streetpass_adapter_decode_avatar(const uint8_t *frame, uint16_t len,
                                              sp_avatar_profile_t *out);
sp_refusal_t streetpass_adapter_encode_chunks(const sp_avatar_profile_t *profile,
                                              sp_chunk_t *chunks, uint16_t cap, uint16_t *count);

/* Deliver transport bytes into the pure encounter state machine. transport=1
 * (paWr) is refused with 2 here while BTDM v1.4.0 lacks PAwR; transport=2
 * (periodic_adv_lite) and transport=3 (offline_file) are accepted. */
sp_refusal_t streetpass_adapter_submit(streetpass_adapter_t *adapter, const uint8_t *bytes,
                                       uint16_t len, uint8_t transport, uint32_t seen_at_ticks,
                                       int8_t rssi_i8, sp_refusal_t *refusals, uint16_t cap,
                                       uint16_t *count);

/* Host-side offline file transport (transport=3 for .kin / SHARE-BUNDLE bytes):
 * extracts the encoded Avatar from a user.delta.json "streetpass_avatar_hex"
 * field, or accepts raw COBS Avatar bytes, then delivers it with
 * transport=SP_TRANSPORT_OFFLINE_FILE. This is NOT a .kin container parser and
 * adds no metadata or global ID; the share bundle remains the authority. */
bool streetpass_adapter_is_offline_frame(const uint8_t *bundle, uint16_t len, uint8_t *frame,
                                         uint16_t cap, uint16_t *frame_len);
sp_refusal_t streetpass_adapter_offline_file_deliver(streetpass_adapter_t *adapter,
                                                     const uint8_t *bundle, uint16_t len,
                                                     uint32_t seen_at_ticks, int8_t rssi_i8,
                                                     sp_refusal_t *refusals, uint16_t cap,
                                                     uint16_t *count);

/* A/B generation + CRC-32 peer store projection of the encounter table. */
sp_refusal_t streetpass_adapter_commit(streetpass_adapter_t *adapter, uint32_t *generation_out);
sp_refusal_t streetpass_adapter_load(streetpass_adapter_t *adapter, uint32_t *generation_out);

sp_refusal_t streetpass_adapter_last_refusal(const streetpass_adapter_t *adapter);
const char *streetpass_adapter_refusal_name(sp_refusal_t refusal);
const char *streetpass_adapter_transport_name(uint8_t transport);

#ifdef __cplusplus
}
#endif

#endif /* AP510_STREETPASS_ADAPTER_H */
