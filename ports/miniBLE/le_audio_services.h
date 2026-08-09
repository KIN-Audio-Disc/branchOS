/* SPDX-License-Identifier: BSD-3-Clause */
/* LE Audio GATT services for miniBLE — Published Audio Capabilities
 * Service (PACS) and Audio Stream Control Service (ASCS).
 *
 * UUIDs are the Bluetooth SIG assigned numbers (Assigned Numbers doc,
 * 2026-07-22): PACS = 0x1850, ASCS = 0x184E; characteristics 0x2BC4..0x2BCE.
 *
 * These services advertise the device's *capability* for LE Audio
 * unicast (CIS via the ISO HCI primitives in hci_mini.c). The KIN
 * device is a music player: it exposes sink PACs (playback) and source
 * PACs (microphone-less; the mirror link needs no capture). ASE state
 * machines live on top of ASCS once a CIG is established.
 */
#ifndef LE_AUDIO_SERVICES_H
#define LE_AUDIO_SERVICES_H

#include <stdint.h>

/* -- Service UUIDs (16-bit SIG assigned numbers) -- */
#define LE_AUDIO_SVC_PACS 0x1850 /* Published Audio Capabilities Service */
#define LE_AUDIO_SVC_ASCS 0x184E /* Audio Stream Control Service */
#define LE_AUDIO_SVC_BASS 0x184F /* Broadcast Audio Scan Service */

/* -- PACS characteristics -- */
#define LE_AUDIO_CHAR_SINK_PAC              0x2BC9
#define LE_AUDIO_CHAR_SINK_AUDIO_LOCATIONS  0x2BCA
#define LE_AUDIO_CHAR_SOURCE_PAC            0x2BCB
#define LE_AUDIO_CHAR_SOURCE_AUDIO_LOCATIONS 0x2BCC
#define LE_AUDIO_CHAR_AVAILABLE_AUDIO_CTX   0x2BCD
#define LE_AUDIO_CHAR_SUPPORTED_AUDIO_CTX   0x2BCE

/* -- ASCS characteristics -- */
#define LE_AUDIO_CHAR_SINK_ASE      0x2BC4
#define LE_AUDIO_CHAR_SOURCE_ASE    0x2BC5
#define LE_AUDIO_CHAR_ASE_CTRL_PT   0x2BC6

/* -- BASS characteristics -- */
#define LE_AUDIO_CHAR_BRCAST_SCAN_CTRL_PT 0x2BC7
#define LE_AUDIO_CHAR_BRCAST_RECV_STATE   0x2BC8

/* -- Audio context bit masks (ASCS v1.0 Table 4.2) -- */
#define LE_AUDIO_CTX_UNSPECIFIED 0x0000
#define LE_AUDIO_CTX_CONVERSATIONAL 0x0001
#define LE_AUDIO_CTX_MEDIA 0x0002
#define LE_AUDIO_CTX_GAME 0x0004
#define LE_AUDIO_CTX_INSTRUCTIONAL 0x0008
#define LE_AUDIO_CTX_VOICE_ASSISTANTS 0x0010
#define LE_AUDIO_CTX_LIVE 0x0020
#define LE_AUDIO_CTX_SOUND_EFFECTS 0x0040
#define LE_AUDIO_CTX_NOTIFICATIONS 0x0080
#define LE_AUDIO_CTX_RINGTONE 0x0100
#define LE_AUDIO_CTX_ALERTS 0x0200
#define LE_AUDIO_CTX_EMERGENCY_ALARM 0x0400

/* Audio location bit (ASCS v1.0 Table 4.4): Front Left. */
#define LE_AUDIO_LOC_FRONT_LEFT 0x00000001

/* Register PACS + ASCS into the miniBLE GATT stack. Call once after
 * gatt_mini_init() and before the peripheral is connectable. */
void le_audio_services_init(void);

/* ASE state machine query/manipulation (for CIG lifecycle and ISO layer) */
uint8_t le_audio_ase_get_state(void);
void le_audio_ase_set_state(uint8_t new_state);
void le_audio_ase_get_cis_params(uint8_t *cig_id, uint8_t *cis_id);
uint16_t le_audio_ase_get_sdu_interval(void);

#endif /* LE_AUDIO_SERVICES_H */
