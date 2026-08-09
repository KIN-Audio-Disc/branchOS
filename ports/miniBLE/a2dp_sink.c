/* SPDX-License-Identifier: BSD-3-Clause */
/* A2DP Sink for miniBLE — implementation. */
#include "a2dp_sink.h"
#include "sbc.h"
#include "avdtp.h"
#include "sdp_client.h"
#include "l2cap_classic.h"
#include <string.h>

static a2dp_sink_info_t s_sink;
static sbc_state_t s_sbc;
static int16_t s_pcm_buf[SBC_MAX_PCM_SAMPLES];
static int s_pcm_len;

void a2dp_sink_init(void) {
    memset(&s_sink, 0, sizeof(s_sink));
    s_sink.state = A2DP_SINK_IDLE;
    sbc_decoder_init(&s_sbc);
    s_pcm_len = 0;
}

int a2dp_sink_start(uint16_t handle) {
    s_sink.handle = handle;
    s_sink.state = A2DP_SINK_DISCOVERED;

    /* Step 1: SDP discovery for A2DP source */
    sdp_discover_services(handle);

    /* Step 2: Find A2DP source service */
    sdp_service_result_t result;
    if (sdp_find_a2dp_sink(handle, &result) == 0) {
        s_sink.remote_seid = 0;
    }

    /* Step 3: Open L2CAP channel for AVDTP */
    l2cap_classic_connect(handle, L2CAP_PSM_AVDTP);

    /* Step 4: AVDTP Set Configuration with SBC */
    avdtp_sbc_config_t sbc_cfg = {
        .sampling_freq = 0x20, /* 44.1 kHz */
        .channel_mode = 0x20,  /* Stereo */
        .block_length = 0x10,  /* 16 blocks */
        .subbands = 0x01,      /* 8 subbands */
        .alloc_method = 0x00,  /* Loudness */
        .min_bitpool = 2,
        .max_bitpool = 53,
    };
    avdtp_send_set_configuration(handle, 1, s_sink.remote_seid, &sbc_cfg);
    s_sink.state = A2DP_SINK_CONFIGURED;

    /* Step 5: AVDTP Open */
    avdtp_send_open(handle, s_sink.remote_seid);
    s_sink.state = A2DP_SINK_OPEN;

    /* Step 6: AVDTP Start */
    avdtp_send_start(handle);
    s_sink.state = A2DP_SINK_STREAMING;

    return 0;
}

int a2dp_sink_stop(void) {
    if (s_sink.state == A2DP_SINK_STREAMING) {
        avdtp_send_suspend(s_sink.handle);
    }
    if (s_sink.state >= A2DP_SINK_OPEN) {
        avdtp_send_close(s_sink.handle);
    }
    s_sink.state = A2DP_SINK_IDLE;
    s_pcm_len = 0;
    return 0;
}

void a2dp_sink_process_media(const uint8_t *data, uint16_t len) {
    if (s_sink.state != A2DP_SINK_STREAMING || len < 1) return;

    /* AVDTP media header: RTP header (12 bytes) + media payload */
    if (len < 13) return;
    const uint8_t *sbc_data = data + 13;
    int sbc_len = len - 13;

    /* Decode SBC frames from media payload */
    while (sbc_len > 0) {
        int decoded = sbc_decode(&s_sbc, sbc_data, sbc_len,
                                  s_pcm_buf + s_pcm_len,
                                  SBC_MAX_PCM_SAMPLES - s_pcm_len);
        if (decoded <= 0) break;

        s_pcm_len += decoded * s_sbc.channels;
        s_sink.frames_received++;
        s_sink.sample_rate = s_sbc.sampling_freq;
        s_sink.channels = s_sbc.channels;

        /* Advance past the decoded frame */
        /* SBC frame length = (4*8 + subbands*8 + bitpool + 7) / 8 */
        int frame_bytes = (32 + s_sbc.subbands * 8 + s_sbc.bitpool + 7) / 8;
        sbc_data += frame_bytes;
        sbc_len -= frame_bytes;
    }
}

const a2dp_sink_info_t *a2dp_sink_get_info(void) {
    return &s_sink;
}
