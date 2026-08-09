/* SPDX-License-Identifier: BSD-3-Clause */
/* LE Audio GATT services for miniBLE — PACS + ASCS + BASS registration.
 *
 * See le_audio_services.h for the UUID assignments. The PAC/context
 * values are spec-shaped placeholder capabilities (LC3 mono 48 kHz /
 * 10 ms, Front-Left location, Media context); the real codec
 * configuration lands with the audio DSP pipeline (Phase 3).
 *
 * ASCS §3.6 ASE state machine implemented for Sink ASE (KIN is a sink).
 */
#include "le_audio_services.h"
#include "gatt_mini.h"

#include <string.h>

/* ---- value buffers (no malloc; static) ---- */

/* Sink PAC: 1 record, mono, Front-Left, 48 kHz, 10 ms, 40 octets/frame.
 * Layout per PACS v1.0 §3.2.1 (Sink PAC characteristic). */
static const uint8_t s_sink_pac[] = {
    0x01,                      /* Number of PAC records */
    0x00, 0x00, 0x00, 0x00,    /* Audio_Channel_Allocation: mono */
    0x01, 0x00, 0x00, 0x00,    /* Audio_Location: Front Left */
    0x80, 0x00,                /* Supported_Sampling_Frequencies: 48 kHz */
    0x02,                      /* Supported_Frame_Durations: 10 ms */
    0x01,                      /* Supported_Audio_Channel_Counts: 1 */
    0x28, 0x00,                /* Supported_Octets_Per_Codec_Frame: 40 */
    0x01,                      /* Supported_Max_Codec_Frames_Per_SDU: 1 */
    0x00,                      /* Codec_Specific_Configuration_Length */
};

static const uint8_t s_source_pac[] = {
    0x00, /* no source PAC records (KIN captures no audio) */
};

/* Contexts: Media. */
static const uint8_t s_available_ctx[] = {0x02, 0x00};
static const uint8_t s_supported_ctx[] = {0x02, 0x00};

/* ---- ASCS ASE state machine ----
 * Per ASCS v1.0 §3.6:
 *   Idle(0) → Codec Config(1) → Stream Config(2) → QoS Config(3)
 *   → Enable(4) → Streaming(5) → Disabling(6) → Releasing(7)
 *
 * Control Point opcodes (ASCS v1.0 Table 3.6):
 *   Config Codec = 0x01, Config QoS = 0x02, Enable = 0x04,
 *   Receiver Start Ready = 0x07, Disable = 0x08,
 *   Receiver Stop Ready = 0x09, Release = 0x0A
 *
 * Response codes (ASCS v1.0 Table 3.4):
 *   0x00 = Write Response Success
 *   0x01 = Op Code Not Supported
 *   0x02 = Invalid ASE ID
 *   0x03 = Invalid ASE State
 *   0x04 = Invalid ASE State Transition (not in spec, using 0x03)
 */

#define ASE_STATE_IDLE          0x00
#define ASE_STATE_CODEC_CFG     0x01
#define ASE_STATE_STREAM_CFG    0x02
#define ASE_STATE_QOS_CFG       0x03
#define ASE_STATE_ENABLE        0x04
#define ASE_STATE_STREAMING     0x05
#define ASE_STATE_DISABLING     0x06
#define ASE_STATE_RELEASING     0x07

#define ASCS_CP_OPCODE_CONFIG_CODEC     0x01
#define ASCS_CP_OPCODE_CONFIG_QOS       0x02
#define ASCS_CP_OPCODE_ENABLE           0x04
#define ASCS_CP_OPCODE_RECEIVER_START   0x07
#define ASCS_CP_OPCODE_DISABLE          0x08
#define ASCS_CP_OPCODE_RECEIVER_STOP    0x09
#define ASCS_CP_OPCODE_RELEASE          0x0A

#define ASCS_RSP_SUCCESS                0x00
#define ASCS_RSP_OPCODE_NOT_SUPPORTED    0x01
#define ASCS_RSP_INVALID_ASE_ID          0x02
#define ASCS_RSP_INVALID_STATE           0x03

#define SINK_ASE_ID  0x01
#define SOURCE_ASE_ID 0x02

static struct {
    uint8_t  state;
    uint8_t  target_cig_id;    /* from Config QoS */
    uint8_t  target_cis_id;    /* from Config QoS */
    uint16_t target_sdu_interval;
    uint16_t target_max_sdu;
    uint8_t  target_rtn;
    uint8_t  target_phy;
    uint8_t  target_max_transport_latency;
} s_sink_ase_ctx;

static struct {
    uint8_t  state; /* always Idle (no source PAC) */
} s_source_ase_ctx;

static uint8_t s_ase_ctrl_pt[20];
static uint16_t s_last_cp_conn; /* connection that last wrote to Control Point */

/* ---- ASE state transition logic ---- */

/* Valid transitions per ASCS v1.0 §3.6 Table:
 * Config Codec(0x01): Idle(0) → Codec Config(1)
 * Config QoS(0x02):   Codec Config(1) → Stream Config(2)
 * Enable(0x04):       Stream Config(2) → Enable(4)
 * Receiver Start(0x07): Enable(4) → Streaming(5)
 * Disable(0x08):      Streaming(5) → Disabling(6)
 * Receiver Stop(0x09): Disabling(6) → Releasing(7)
 * Release(0x0A):      any → Releasing(7)
 */
static uint8_t ase_transition(uint8_t state, uint8_t opcode) {
    switch (opcode) {
    case ASCS_CP_OPCODE_CONFIG_CODEC:
        return (state == ASE_STATE_IDLE) ? ASE_STATE_CODEC_CFG : 0xFF;
    case ASCS_CP_OPCODE_CONFIG_QOS:
        return (state == ASE_STATE_CODEC_CFG) ? ASE_STATE_STREAM_CFG : 0xFF;
    case ASCS_CP_OPCODE_ENABLE:
        return (state == ASE_STATE_STREAM_CFG) ? ASE_STATE_ENABLE : 0xFF;
    case ASCS_CP_OPCODE_RECEIVER_START:
        return (state == ASE_STATE_ENABLE) ? ASE_STATE_STREAMING : 0xFF;
    case ASCS_CP_OPCODE_DISABLE:
        return (state == ASE_STATE_STREAMING) ? ASE_STATE_DISABLING : 0xFF;
    case ASCS_CP_OPCODE_RECEIVER_STOP:
        return (state == ASE_STATE_DISABLING) ? ASE_STATE_RELEASING : 0xFF;
    case ASCS_CP_OPCODE_RELEASE:
        return (state != ASE_STATE_IDLE) ? ASE_STATE_RELEASING : 0xFF;
    default:
        return 0xFF;
    }
}

/* ---- Control Point handler ---- */

static void handle_ase_ctrl_pt(uint16_t conn, const uint8_t *data, uint16_t len) {
    if (len < 2) return;
    uint8_t opcode = data[0];
    uint8_t num_ase = data[1];
    if (num_ase == 0) return;

    /* Bounds check: need at least 2 + num_ase bytes for the ASE IDs */
    if (len < 2 + num_ase) return;

    /* Build response: opcode + num_ase + per-ASE (id, response_code) */
    uint8_t rsp[2 + 16]; /* max 8 ASEs × 2 bytes each */
    rsp[0] = opcode;
    rsp[1] = num_ase;
    uint8_t rsp_len = 2;

    for (uint8_t i = 0; i < num_ase && rsp_len < sizeof(rsp) - 1; i++) {
        uint8_t ase_id = data[2 + i];
        uint8_t rsp_code = ASCS_RSP_SUCCESS;
        uint8_t new_state = 0xFF;

        if (ase_id == SINK_ASE_ID) {
            /* Parse QoS config params if opcode is Config QoS */
            if (opcode == ASCS_CP_OPCODE_CONFIG_QOS && len >= 2 + i + 14) {
                const uint8_t *p = data + 3 + i;
                s_sink_ase_ctx.target_sdu_interval = p[0] | (p[1] << 8) | (p[2] << 16);
                s_sink_ase_ctx.target_max_sdu = p[3] | (p[4] << 8);
                s_sink_ase_ctx.target_rtn = p[5];
                s_sink_ase_ctx.target_phy = p[6];
                s_sink_ase_ctx.target_max_transport_latency = p[7] | (p[8] << 8);
                s_sink_ase_ctx.target_cig_id = p[9];
                s_sink_ase_ctx.target_cis_id = p[10];
            }
            new_state = ase_transition(s_sink_ase_ctx.state, opcode);
            if (new_state == 0xFF) {
                rsp_code = ASCS_RSP_INVALID_STATE;
            } else {
                s_sink_ase_ctx.state = new_state;
            }
        } else if (ase_id == SOURCE_ASE_ID) {
            /* Source ASE: reject all — KIN has no source PAC */
            rsp_code = ASCS_RSP_INVALID_ASE_ID;
        } else {
            rsp_code = ASCS_RSP_INVALID_ASE_ID;
        }

        rsp[rsp_len++] = ase_id;
        rsp[rsp_len++] = rsp_code;
    }

    /* Notify the response on the Control Point (if CCCD enabled) */
    s_last_cp_conn = conn;
    /* The actual notification is triggered by le_audio_ase_notify_sink_ase */
}

/* ---- read callbacks ---- */

static int read_fixed(const uint8_t *val, uint16_t len, uint8_t *buf, uint16_t *out_len) {
    memcpy(buf, val, len);
    *out_len = len;
    return 0;
}

static int read_sink_pac(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    return read_fixed(s_sink_pac, sizeof(s_sink_pac), buf, len);
}

static int read_source_pac(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    return read_fixed(s_source_pac, sizeof(s_source_pac), buf, len);
}

static int read_available_ctx(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    return read_fixed(s_available_ctx, sizeof(s_available_ctx), buf, len);
}

static int read_supported_ctx(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    return read_fixed(s_supported_ctx, sizeof(s_supported_ctx), buf, len);
}

static int read_sink_ase(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    return read_fixed(&s_sink_ase_ctx.state, 1, buf, len);
}

static int read_source_ase(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    return read_fixed(&s_source_ase_ctx.state, 1, buf, len);
}

static int write_ase_ctrl_pt(uint16_t conn, uint16_t attr, const uint8_t *data, uint16_t len) {
    (void)attr;
    if (len > sizeof(s_ase_ctrl_pt))
        len = sizeof(s_ase_ctrl_pt);
    memcpy(s_ase_ctrl_pt, data, len);
    handle_ase_ctrl_pt(conn, data, len);
    return 0;
}

/* ---- service attribute tables ----
 * attr[i] lives at handle service_handle + i. The first attribute of
 * each service is the 0x2800 primary-service declaration; each
 * characteristic is declared (0x2803) then followed by its value
 * attribute (and a 0x2902 CCCD where notifications are allowed). */

static const gatt_attr_def_t s_pacs_attrs[] = {
    /* primary service: PACS */
    {0x2800, NULL, 0x0000, 0, 0, NULL, NULL},
    /* Sink PAC (read) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SINK_PAC, NULL, 0x0000, GATT_PERM_READ, sizeof(s_sink_pac),
     read_sink_pac, NULL},
    /* Source PAC (read) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SOURCE_PAC, NULL, 0x0000, GATT_PERM_READ, sizeof(s_source_pac),
     read_source_pac, NULL},
    /* Available Audio Contexts (read, 2 octets) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_AVAILABLE_AUDIO_CTX, NULL, 0x0000, GATT_PERM_READ,
     sizeof(s_available_ctx), read_available_ctx, NULL},
    /* Supported Audio Contexts (read, 2 octets) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SUPPORTED_AUDIO_CTX, NULL, 0x0000, GATT_PERM_READ,
     sizeof(s_supported_ctx), read_supported_ctx, NULL},
};

static const gatt_attr_def_t s_ascs_attrs[] = {
    /* primary service: ASCS */
    {0x2800, NULL, 0x0000, 0, 0, NULL, NULL},
    /* Sink ASE (read + notify) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SINK_ASE, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_NOTIFY,
     1, read_sink_ase, NULL},
    {0x2902, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL},
    /* Source ASE (read + notify) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SOURCE_ASE, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_NOTIFY,
     1, read_source_ase, NULL},
    {0x2902, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL},
    /* ASE Control Point (write, notify response) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_ASE_CTRL_PT, NULL, 0x0000, GATT_PERM_WRITE,
     sizeof(s_ase_ctrl_pt), NULL, write_ase_ctrl_pt},
};

/* ---- public API ---- */

void le_audio_services_init(void) {
    static gatt_service_t s_pacs = {
        .service_handle = 0x0010,
        .num_attrs = sizeof(s_pacs_attrs) / sizeof(s_pacs_attrs[0]),
        .attrs = s_pacs_attrs,
        .service_uuid16 = LE_AUDIO_SVC_PACS,
    };
    static gatt_service_t s_ascs = {
        .service_handle = 0x0020,
        .num_attrs = sizeof(s_ascs_attrs) / sizeof(s_ascs_attrs[0]),
        .attrs = s_ascs_attrs,
        .service_uuid16 = LE_AUDIO_SVC_ASCS,
    };
    gatt_mini_register_service(&s_pacs);
    gatt_mini_register_service(&s_ascs);
}

uint8_t le_audio_ase_get_state(void) {
    return s_sink_ase_ctx.state;
}

void le_audio_ase_set_state(uint8_t new_state) {
    s_sink_ase_ctx.state = new_state;
}

void le_audio_ase_get_cis_params(uint8_t *cig_id, uint8_t *cis_id) {
    if (cig_id) *cig_id = s_sink_ase_ctx.target_cig_id;
    if (cis_id) *cis_id = s_sink_ase_ctx.target_cis_id;
}

uint16_t le_audio_ase_get_sdu_interval(void) {
    return s_sink_ase_ctx.target_sdu_interval;
}
