/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * cdc_firmware_adapter.h — boot binding for the CDC line protocol's backends.
 *
 * src/cdc_protocol.c owns every reply byte; this only installs its TinyUSB
 * rx callback and initialises the player through its one owner
 * (src/audio_player.c). No persistence or second player state is claimed.
 */
#ifndef AP510_CDC_FIRMWARE_ADAPTER_H
#define AP510_CDC_FIRMWARE_ADAPTER_H

void cdc_firmware_adapter_init(void);

#endif /* AP510_CDC_FIRMWARE_ADAPTER_H */
