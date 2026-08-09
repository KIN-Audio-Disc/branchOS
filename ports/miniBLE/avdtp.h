/* SPDX-License-Identifier: BSD-3-Clause */
/* AVDTP transport for miniBLE A2DP sink.
 * Minimal AVDTP 1.3 for receiving audio streams. */
#ifndef AVDTP_H
#define AVDTP_H

#include <stdint.h>
#include <stdbool.h>

/* AVDTP signaling messages */
#define AVDTP_MSG_DISCOVER         0x01
#define AVDTP_MSG_GET_CAPABILITIES 0x02
#define AVDTP_MSG_SET_CONFIGURATION 0x03
#define AVDTP_MSG_GET_CONFIGURATION 0x04
#define AVDTP_MSG_RECONFIGURE      0x05
#define AVDTP_MSG_OPEN             0x06
#define AVDTP_MSG_START            0x07
#define AVDTP_MSG_CLOSE            0x08
#define AVDTP_MSG_SUSPEND          0x09
#define AVDTP_MSG_ABORT            0x0A
#define AVDTP_MSG_SECURITY_CONTROL 0x0B
#define AVDTP_MSG_GET_ALL_CAPABILITIES 0x0C
#define AVDTP_MSG_DELAY_REPORT     0x0D

/* AVDTP message types */
#define AVDTP_TYPE_SINGLE    0x00
#define AVDTP_TYPE_START     0x02
#define AVDTP_TYPE_CONTINUE  0x01
#define AVDTP_TYPE_END       0x03

/* AVDTP signal identifiers */
#define AVDTP_SIG_DISCOVER        0x01
#define AVDTP_SIG_GET_CAP         0x02
#define AVDTP_SIG_SET_CONFIG       0x03
#define AVDTP_SIG_GET_CONFIG       0x04
#define AVDTP_SIG_RECONFIG         0x05
#define AVDTP_SIG_OPEN             0x06
#define AVDTP_SIG_START            0x07
#define AVDTP_SIG_CLOSE            0x08
#define AVDTP_SIG_SUSPEND          0x09
#define AVDTP_SIG_ABORT            0x0A
#define AVDTP_SIG_SEC_CTRL         0x0B
#define AVDTP_SIG_GET_ALL_CAP      0x0C
#define AVDTP_SIG_DELAY_REPORT     0x0D

/* Media types */
#define AVDTP_MEDIA_TYPE_AUDIO     0x00
#define AVDTP_MEDIA_TYPE_VIDEO     0x01
#define AVDTP_MEDIA_TYPE_MULTIMEDIA 0x02

/* Codec types */
#define AVDTP_CODEC_SBC    0x00
#define AVDTP_CODEC_MPEG1  0x01
#define AVDTP_CODEC_MPEG2  0x02
#define AVDTP_CODEC_AAC    0x02
#define AVDTP_CODEC_ATRAC  0x03
#define AVDTP_CODEC_LDAC   0xFF /* vendor */
#define AVDTP_CODEC_LC3    0x06

/* Service categories */
#define AVDTP_CAT_MEDIA_TRANSPORT    0x01
#define AVDTP_CAT_REPORTING          0x02
#define AVDTP_CAT_RECOVERY           0x03
#define AVDTP_CAT_CONTENT_PROTECTION 0x04
#define AVDTP_CAT_HEADER_COMPRESSION 0x05
#define AVDTP_CAT_MULTIPLEXING       0x06
#define AVDTP_CAT_CODEC_SPECIFIC     0x07
#define AVDTP_CAT_DELAY_REPORTING    0x08

/* SBC codec params */
typedef struct {
    uint8_t  sampling_freq;  /* 0x80=16k, 0x40=32k, 0x20=44.1k, 0x10=48k */
    uint8_t  channel_mode;   /* 0x80=Mono, 0x40=Dual, 0x20=Stereo, 0x10=Joint Stereo */
    uint8_t  block_length;   /* 0x80=4, 0x40=8, 0x20=12, 0x10=16 */
    uint8_t  subbands;       /* 0x80=4, 0x40=8 */
    uint8_t  alloc_method;   /* 0x80=Loudness, 0x40=SNR */
    uint8_t  min_bitpool;
    uint8_t  max_bitpool;
} avdtp_sbc_config_t;

/* AVDTP stream endpoint info */
typedef struct {
    uint8_t  seid;           /* Stream Endpoint Identifier */
    uint8_t  in_use;         /* 0=available, 1=in use */
    uint8_t  media_type;     /* AVDTP_MEDIA_TYPE_* */
    uint8_t  tsep;           /* 0=Source, 1=Sink */
} avdtp_sep_info_t;

#define AVDTP_MAX_SEPS  4

/* AVDTP state */
typedef enum {
    AVDTP_STATE_IDLE = 0,
    AVDTP_STATE_CONFIGURED,
    AVDTP_STATE_OPEN,
    AVDTP_STATE_STREAMING,
    AVDTP_STATE_CLOSING,
} avdtp_state_t;

void avdtp_init(void);

/* Handle incoming AVDTP data from L2CAP */
void avdtp_process_data(uint16_t handle, const uint8_t *data, uint16_t len);

/* Send AVDTP signaling */
int avdtp_send_discover(uint16_t handle);
int avdtp_send_get_capabilities(uint16_t handle, uint8_t seid);
int avdtp_send_set_configuration(uint16_t handle, uint8_t int_seid, uint8_t acc_seid,
                                  const avdtp_sbc_config_t *sbc);
int avdtp_send_open(uint16_t handle, uint8_t seid);
int avdtp_send_start(uint16_t handle);
int avdtp_send_suspend(uint16_t handle);
int avdtp_send_close(uint16_t handle);
int avdtp_send_abort(uint16_t handle);

#endif
