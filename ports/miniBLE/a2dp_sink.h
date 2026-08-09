/* SPDX-License-Identifier: BSD-3-Clause */
/* A2DP Sink for miniBLE — receives audio from a phone/source.
 * Connects AVDTP transport → SBC decoder → PCM output. */
#ifndef A2DP_SINK_H
#define A2DP_SINK_H

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    A2DP_SINK_IDLE = 0,
    A2DP_SINK_DISCOVERED,   /* found A2DP source via SDP */
    A2DP_SINK_CONFIGURED,   /* AVDTP Set Configuration done */
    A2DP_SINK_OPEN,         /* AVDTP Open done */
    A2DP_SINK_STREAMING,    /* AVDTP Start done, receiving audio */
} a2dp_sink_state_t;

typedef struct {
    a2dp_sink_state_t state;
    uint16_t handle;        /* ACL connection handle */
    uint8_t  remote_seid;   /* source's SEID */
    uint16_t sample_rate;   /* decoded sample rate */
    uint8_t  channels;      /* 1=mono, 2=stereo */
    uint32_t frames_received;
} a2dp_sink_info_t;

void a2dp_sink_init(void);

/* Start the A2DP sink connection sequence:
 * SDP discovery → AVDTP Set Config → Open → Start */
int a2dp_sink_start(uint16_t handle);

/* Stop A2DP streaming */
int a2dp_sink_stop(void);

/* Process incoming AVDTP media data (SBC frames) */
void a2dp_sink_process_media(const uint8_t *data, uint16_t len);

/* Get current sink info */
const a2dp_sink_info_t *a2dp_sink_get_info(void);

#endif
