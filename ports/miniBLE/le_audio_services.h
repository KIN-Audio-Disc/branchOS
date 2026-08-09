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

/* -- ASCS v1.0 Table 3.5 ASE_State values (seven states) --
 * The authoritative seven-value model (verified against
 * zephyrproject-rtos/zephyr include/zephyr/bluetooth/audio/bap.h
 * bt_bap_ep_state). There is no "Configuring" state and no 0x07 state:
 *   0x00 Idle, 0x01 Codec Configured, 0x02 QoS Configured,
 *   0x03 Enabling, 0x04 Streaming, 0x05 Disabling, 0x06 Releasing.
 * Shared by le_audio_services.c (the state machine), mini_iso.c (the
 * LE CIS Established Enabling → Streaming transition) and the host tests. */
#define ASCS_ASE_STATE_IDLE             0x00
#define ASCS_ASE_STATE_CODEC_CONFIGURED 0x01
#define ASCS_ASE_STATE_QOS_CONFIGURED   0x02
#define ASCS_ASE_STATE_ENABLING         0x03
#define ASCS_ASE_STATE_STREAMING        0x04
#define ASCS_ASE_STATE_DISABLING        0x05
#define ASCS_ASE_STATE_RELEASING        0x06

/* Register PACS + ASCS into the miniBLE GATT stack. Call once after
 * gatt_mini_init() and before the peripheral is connectable. */
void le_audio_services_init(void);

/* ASE state machine query/manipulation (for CIG lifecycle and ISO layer).
 * States are the ASCS v1.0 Table 3.5 values (ASCS_ASE_STATE_* above): the
 * sink flow is Idle → Codec Configured → QoS Configured → Enabling →
 * Streaming → Disabling → Releasing → Idle. le_audio_ase_set_state() is the
 * hook mini_iso.c uses to drive Enabling → Streaming on LE CIS Established. */
uint8_t le_audio_ase_get_state(void);
void le_audio_ase_set_state(uint8_t new_state);
void le_audio_ase_get_cis_params(uint8_t *cig_id, uint8_t *cis_id);
uint16_t le_audio_ase_get_sdu_interval(void);

#endif /* LE_AUDIO_SERVICES_H */
