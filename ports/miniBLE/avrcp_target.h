/* SPDX-License-Identifier: BSD-3-Clause */
/* AVRCP Target for miniBLE — phone controls KIN playback. */
#ifndef AVRCP_TARGET_H
#define AVRCP_TARGET_H

#include <stdint.h>
#include <stdbool.h>

/* AVRCP PDU IDs */
#define AVRCP_PDU_GET_CAPABILITIES     0x10
#define AVRCP_PDU_LIST_PLAYER_APP      0x11
#define AVRCP_PDU_LIST_PLAYER_APP_RESP 0x12
#define AVRCP_PDU_GET_PLAYER_STATUS    0x30
#define AVRCP_PDU_GET_PLAYER_STATUS_RSP 0x31
#define AVRCP_PDU_SET_ABSOLUTE_VOLUME  0x50
#define AVRCP_PDU_REGISTER_NOTIFICATION 0x31
#define AVRCP_PDU_NOTIFICATION         0x31

/* AVRCP capabilities */
#define AVRCP_CAP_COMPANY_ID    0x02
#define AVRCP_CAP_EVENTS_SUPPORTED 0x03

/* AVRCP event IDs */
#define AVRCP_EVT_PLAYBACK_STATUS_CHANGED  0x01
#define AVRCP_EVT_TRACK_CHANGED            0x02
#define AVRCP_EVT_TRACK_REACHED_END        0x03
#define AVRCP_EVT_TRACK_REACHED_START      0x04
#define AVRCP_EVT_PLAYBACK_POS_CHANGED     0x05
#define AVRCP_EVT_BATT_STATUS_CHANGED      0x06
#define AVRCP_EVT_SYSTEM_STATUS_CHANGED    0x07
#define AVRCP_EVT_PLAYER_APP_SETTING_CHANGED 0x08
#define AVRCP_EVT_NOW_PLAYING_CONTENT_CHANGED 0x09
#define AVRCP_EVT_AVAILABLE_PLAYERS_CHANGED 0x0A
#define AVRCP_EVT_ADDRESSED_PLAYER_CHANGED  0x0B
#define AVRCP_EVT_UIDS_CHANGED              0x0C
#define AVRCP_EVT_VOLUME_CHANGED            0x0D

/* Playback status values */
#define AVRCP_STATUS_STOPPED    0x00
#define AVRCP_STATUS_PLAYING    0x01
#define AVRCP_STATUS_PAUSED     0x02
#define AVRCP_STATUS_FFW        0x03
#define AVRCP_STATUS_REW        0x04

void avrcp_target_init(void);

/* Handle incoming AVRCP data from L2CAP */
void avrcp_target_process_data(uint16_t handle, const uint8_t *data, uint16_t len);

/* Send playback status notification */
int avrcp_target_send_playback_status(uint16_t handle, uint8_t status);

/* Send volume changed notification */
int avrcp_target_send_volume_changed(uint16_t handle, uint8_t volume);

/* Register for playback status notifications */
int avrcp_target_register_playback_status(uint16_t handle);

/* Register for volume change notifications */
int avrcp_target_register_volume_changed(uint16_t handle);

#endif
