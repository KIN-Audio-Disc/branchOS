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
    0x01,                   /* Number of PAC records */
    0x00, 0x00, 0x00, 0x00, /* Audio_Channel_Allocation: mono */
    0x01, 0x00, 0x00, 0x00, /* Audio_Location: Front Left */
    0x80, 0x00,             /* Supported_Sampling_Frequencies: 48 kHz */
    0x02,                   /* Supported_Frame_Durations: 10 ms */
    0x01,                   /* Supported_Audio_Channel_Counts: 1 */
    0x28, 0x00,             /* Supported_Octets_Per_Codec_Frame: 40 */
    0x01,                   /* Supported_Max_Codec_Frames_Per_SDU: 1 */
    0x00,                   /* Codec_Specific_Configuration_Length */
};

static const uint8_t s_source_pac[] = {
    0x00, /* no source PAC records (KIN captures no audio) */
};

/* Contexts: Media. */
static const uint8_t s_available_ctx[] = {0x02, 0x00};
static const uint8_t s_supported_ctx[] = {0x02, 0x00};

/* ---- ASCS v1.0 ASE state machine ----
 * Sink ASE state machine per ASCS v1.0 §3.6. ASE_State values are the
 * seven-value Table 3.5 model (verified against the authoritative Zephyr
 * BAP implementation, zephyrproject-rtos/zephyr
 * include/zephyr/bluetooth/audio/bap.h bt_bap_ep_state):
 *   Idle(0x00) → Codec Configured(0x01) → QoS Configured(0x02)
 *   → Enabling(0x03) → Streaming(0x04) → Disabling(0x05) → Releasing(0x06)
 * There is no "Configuring" state (0x03 is Enabling) and no state 0x07.
 *
 * Control Point opcodes (ASCS v1.0 Table 3.6):
 *   Config ASE = 0x01, Config ASE and Start = 0x02 (recognized, not
 *   implemented by this host subset), Disable ASE = 0x03, Release ASE = 0x04,
 *   Update Metadata = 0x05, Start = 0x06, Receiver Start Ready = 0x07
 *   (server→client, never accepted from the client), Stop = 0x08
 *
 * Response codes (ASCS v1.0 Table 3.7):
 *   0x00 Success, 0x01 Op Code Not Supported, 0x02 Invalid ASE ID,
 *   0x03 No Reason, 0x04 ASE Direction Not Supported,
 *   0x05 ASE Not in Idle State, 0x06 Invalid ASE State,
 *   0x07 Invalid ASE State Change, 0x08 Invalid Codec,
 *   0x09 Invalid Codec Configuration, 0x0A Invalid QoS,
 *   0x0B Invalid Metadata, 0x0C Invalid ASE Parameter
 *   This host subset emits Success / Op Code Not Supported / Invalid ASE ID /
 *   No Reason (defensive default) / ASE Direction Not Supported / Invalid
 *   ASE State / Invalid ASE State Change / Invalid QoS. The remaining codes
 *   (0x05, 0x08-0x0C) are defined in Table 3.7 but are unreachable here
 *   because the subset does not validate codec/metadata content or the
 *   Idle-state restriction.
 *
 * Per ASCS v1.0 §3.6.1.3: if a response code is 0x01 (Op Code Not Supported)
 * or 0x02 (Invalid ASE ID), the Control Point response carries
 * Number_of_ASEs = 0xFF and omits the per-ASE list. Unsupported opcodes
 * (Config ASE and Start 0x02, Receiver Start Ready 0x07, unknown bytes) are
 * whole-request rejections: [opcode][0xFF], no state changes. A request that
 * mixes valid ASEs with an invalid ASE ID still applies the valid per-ASE
 * operations (matching the reference implementations) but its response still
 * collapses to [opcode][0xFF].
 *
 * Implemented sink flow (ASCS §3.6.2, simplified to the host layer — no
 * real CIS teardown, so Disabling/Releasing are terminal until the next
 * opcode):
 *   Config ASE(0x01) with codec config : Idle → Codec Configured
 *   Config ASE(0x01) with QoS config   : Codec Configured → QoS Configured
 *   Start(0x06)                        : QoS Configured → Enabling
 *   LE CIS Established (HCI LE Meta 0x1B): Enabling → Streaming
 *   Disable ASE(0x03)                  : Streaming → Disabling
 *   Stop(0x08)                         : Disabling → Releasing
 *   Release ASE(0x04)                  : Releasing → Idle (immediate
 *                                        simplification; real ASCS holds
 *                                        Releasing until the CIS is
 *                                        disconnected)
 *   Update Metadata(0x05)              : no state change; valid from
 *                                        Codec Configured / QoS Configured /
 *                                        Enabling / Streaming
 *
 * Config ASE (0x01) is used for BOTH the codec config and the QoS config;
 * the handler discriminates by the current state (Idle ⇒ codec config;
 * Codec Configured ⇒ QoS config), which is the natural client ordering. The
 * QoS config fields ride inside the Config ASE PDU (a host-layer model
 * choice; in the full ASCS flow the QoS arrives via the CIG parameters).
 */

/* ASE_State values are the ASCS v1.0 Table 3.5 seven-state model, defined
 * in le_audio_services.h (shared with mini_iso.c and the host tests):
 * ASCS_ASE_STATE_IDLE(0x00) / _CODEC_CONFIGURED(0x01) / _QOS_CONFIGURED(0x02)
 * / _ENABLING(0x03) / _STREAMING(0x04) / _DISABLING(0x05) / _RELEASING(0x06). */

#define ASCS_CP_OPCODE_CONFIG_ASE 0x01
#define ASCS_CP_OPCODE_CONFIG_ASE_AND_START 0x02 /* recognized, not implemented */
#define ASCS_CP_OPCODE_DISABLE_ASE 0x03
#define ASCS_CP_OPCODE_RELEASE_ASE 0x04
#define ASCS_CP_OPCODE_UPDATE_METADATA 0x05
#define ASCS_CP_OPCODE_START 0x06
#define ASCS_CP_OPCODE_RECEIVER_START_READY 0x07 /* server→client, not accepted */
#define ASCS_CP_OPCODE_STOP 0x08

/* ASCS v1.0 §3.6.1.3: a Control Point response whose response code is 0x01
 * (Op Code Not Supported) or 0x02 (Invalid ASE ID) carries
 * Number_of_ASEs = 0xFF and no per-ASE list. */
#define ASCS_CP_NUM_ASE_UNSUPP_OR_INVALID 0xFF

#define ASCS_RSP_SUCCESS 0x00
#define ASCS_RSP_OPCODE_NOT_SUPPORTED 0x01
#define ASCS_RSP_INVALID_ASE_ID 0x02
#define ASCS_RSP_NO_REASON 0x03
#define ASCS_RSP_ASE_DIRECTION_NOT_SUPPORTED 0x04
#define ASCS_RSP_ASE_NOT_IN_IDLE_STATE 0x05
#define ASCS_RSP_INVALID_ASE_STATE 0x06
#define ASCS_RSP_INVALID_ASE_STATE_CHANGE 0x07
#define ASCS_RSP_INVALID_CODEC 0x08
#define ASCS_RSP_INVALID_CODEC_CONFIG 0x09
#define ASCS_RSP_INVALID_QOS 0x0A
#define ASCS_RSP_INVALID_METADATA 0x0B
#define ASCS_RSP_INVALID_ASE_PARAM 0x0C

/* Max Control Point responses per write (ASCS servers have a handful of
 * ASEs; a response is one (ASE_ID, Response_Code) pair per ASE in the
 * request). Larger requests are answered for the first 8 ASEs. */
#define MAX_ASE_RESPONSES 8

/* QoS block carried by Config ASE from Codec Config: SDU_Interval(3) +
 * Max_SDU(2) + RTN(1) + PHY(1) + Max_Transport_Latency(2) + CIG_ID(1) +
 * CIS_ID(1). */
#define QOS_PARAMS_LEN 11

#define SINK_ASE_ID 0x01
#define SOURCE_ASE_ID 0x02

static struct {
    uint8_t state;
    uint8_t target_cig_id; /* from Config QoS */
    uint8_t target_cis_id; /* from Config QoS */
    uint16_t target_sdu_interval;
    uint16_t target_max_sdu;
    uint8_t target_rtn;
    uint8_t target_phy;
    uint8_t target_max_transport_latency;
} s_sink_ase_ctx;

static struct {
    uint8_t state; /* always Idle (no source PAC) */
} s_source_ase_ctx;

static uint8_t s_ase_ctrl_pt[64]; /* full Config ASE PDU (codec + QoS + metadata) fits */

/* ---- ASE state transition logic ---- */

/* ASCS v1.0 §3.6.2 sink-flow transitions implemented by this host subset:
 *   Config ASE(0x01)          : Idle → Codec Configured; Codec Configured →
 *                               QoS Configured (QoS accepted)
 *   Start(0x06)               : QoS Configured → Enabling
 *   Disable ASE(0x03)         : Streaming → Disabling
 *   Stop(0x08)                : Disabling → Releasing
 *   Release ASE(0x04)         : Releasing → Idle (immediate simplification)
 *   Update Metadata(0x05)     : no state change; valid from Codec Configured /
 *                               QoS Configured / Enabling / Streaming
 *
 * Returns the new ASE state on success (>= 0), or the NEGATIVE of an ASCS
 * Table 3.7 response code when the transition is rejected. (A plain response
 * code cannot be used as the error return because the state values 0x00-0x06
 * overlap the response-code values 0x00-0x0C.)
 *
 * Response-code assignment for the simplified machine (verified against the
 * reference Zephyr ascs.c, which uses its Invalid-ASE-State code for every
 * invalid-state operation — in the KIN Table 3.7 numbering that is 0x06):
 *   - Config ASE from a state other than Idle/Codec Configured → Invalid
 *     ASE State (0x06): the state does not permit configuration.
 *   - Update Metadata from a state outside Codec Configured/QoS Configured/
 *     Enabling/Streaming → Invalid ASE State (0x06): metadata is not valid in
 *     that state; no state change is requested, so it is the state itself
 *     that is invalid.
 *   - Start/Disable/Stop/Release from a state without that transition →
 *     Invalid ASE State Change (0x07): the requested transition is not
 *     permitted from the current state.
 *   - Unsupported opcodes (Config ASE and Start 0x02, Receiver Start Ready
 *     0x07, unknown bytes) → Op Code Not Supported (0x01); the caller
 *     rejects the whole request before any per-ASE processing.
 */
static int ase_transition(uint8_t state, uint8_t opcode) {
    switch (opcode) {
    case ASCS_CP_OPCODE_CONFIG_ASE:
        /* One opcode for both config steps: Idle ⇒ codec config, Codec
         * Configured ⇒ QoS config (see the header comment). */
        if (state == ASCS_ASE_STATE_IDLE)
            return ASCS_ASE_STATE_CODEC_CONFIGURED;
        if (state == ASCS_ASE_STATE_CODEC_CONFIGURED)
            return ASCS_ASE_STATE_QOS_CONFIGURED;
        return -ASCS_RSP_INVALID_ASE_STATE;
    case ASCS_CP_OPCODE_START:
        return (state == ASCS_ASE_STATE_QOS_CONFIGURED) ? ASCS_ASE_STATE_ENABLING
                                                        : -ASCS_RSP_INVALID_ASE_STATE_CHANGE;
    case ASCS_CP_OPCODE_DISABLE_ASE:
        return (state == ASCS_ASE_STATE_STREAMING) ? ASCS_ASE_STATE_DISABLING
                                                   : -ASCS_RSP_INVALID_ASE_STATE_CHANGE;
    case ASCS_CP_OPCODE_STOP:
        return (state == ASCS_ASE_STATE_DISABLING) ? ASCS_ASE_STATE_RELEASING
                                                   : -ASCS_RSP_INVALID_ASE_STATE_CHANGE;
    case ASCS_CP_OPCODE_RELEASE_ASE:
        /* The host subset has no real CIS teardown, so Release is only
         * accepted from Releasing and completes to Idle immediately (real
         * ASCS holds Releasing until the CIS is disconnected). */
        return (state == ASCS_ASE_STATE_RELEASING) ? ASCS_ASE_STATE_IDLE
                                                   : -ASCS_RSP_INVALID_ASE_STATE_CHANGE;
    case ASCS_CP_OPCODE_UPDATE_METADATA:
        switch (state) {
        case ASCS_ASE_STATE_CODEC_CONFIGURED:
        case ASCS_ASE_STATE_QOS_CONFIGURED:
        case ASCS_ASE_STATE_ENABLING:
        case ASCS_ASE_STATE_STREAMING:
            return state; /* metadata only: the ASE stays in its state */
        default:
            return -ASCS_RSP_INVALID_ASE_STATE;
        }
    default:
        /* Unreachable: handle_ase_ctrl_pt() rejects unsupported opcodes
         * (Config ASE and Start 0x02, Receiver Start Ready 0x07, unknown
         * bytes) before calling ase_transition(). Kept as a defensive
         * fallback. */
        return -ASCS_RSP_OPCODE_NOT_SUPPORTED;
    }
}

/* ---- Control Point handler ---- */

/* ASCS attribute handles — derived from the s_ascs_attrs table below
 * (service base 0x0020 + attr index):
 *   0x0022 Sink ASE value, 0x0023 Sink ASE CCCD,
 *   0x0025 Source ASE value, 0x0026 Source ASE CCCD,
 *   0x0028 ASE Control Point value. */
#define SINK_ASE_HANDLE 0x0022
#define ASE_CTRL_PT_HANDLE 0x0028

/* Parse the QoS block that a Config ASE from Codec Config carries (11 octets
 * after the ASE ID). Layout matches the test PDU and the hci_cig_params_t
 * field names in hci_mini.h. */
static void ase_parse_qos_params(const uint8_t *p) {
    s_sink_ase_ctx.target_sdu_interval = p[0] | (p[1] << 8) | (p[2] << 16);
    s_sink_ase_ctx.target_max_sdu = p[3] | (p[4] << 8);
    s_sink_ase_ctx.target_rtn = p[5];
    s_sink_ase_ctx.target_phy = p[6];
    s_sink_ase_ctx.target_max_transport_latency = p[7] | (p[8] << 8);
    s_sink_ase_ctx.target_cig_id = p[9];
    s_sink_ase_ctx.target_cis_id = p[10];
}

/* Notify the Sink ASE characteristic (0x0022) with the new state octet after
 * a successful state change, per ASCS v1.0 §3.6.1.4.
 *
 * NOTE: gatt_mini_send_notify() does not gate on the Sink ASE CCCD — the
 * miniBLE GATT server sends notifications unconditionally for every
 * characteristic (s_attr_cccd in gatt_mini.c is stored but never consulted
 * on the send path). The ASE notification therefore follows the stack's
 * existing send behavior; a stack-level CCCD gate (Sink ASE CCCD 0x0023)
 * would apply here automatically once it exists. */
static void le_audio_ase_notify_sink_ase(uint16_t conn) {
    uint8_t state = s_sink_ase_ctx.state;
    gatt_mini_send_notify(conn, SINK_ASE_HANDLE, &state, 1);
}

static void handle_ase_ctrl_pt(uint16_t conn, const uint8_t *data, uint16_t len) {
    if (len < 2)
        return;
    uint8_t opcode = data[0];
    uint8_t num_ase = data[1];
    if (num_ase == 0)
        return;

    /* Bounds check: need at least 2 + num_ase bytes for the ASE IDs */
    if (len < 2 + num_ase)
        return;

    uint8_t rsp[2 + 2 * MAX_ASE_RESPONSES];

    /* ASCS v1.0 Table 3.6 opcodes this subset does not implement: Config ASE
     * and Start (0x02) and Receiver Start Ready (0x07, a server→client
     * opcode that is never valid from the client), plus any unknown opcode
     * byte. These are whole-request rejections — per ASCS v1.0 §3.6.1.3 the
     * response carries Number_of_ASEs = 0xFF and no per-ASE list, and no ASE
     * state changes occur. */
    switch (opcode) {
    case ASCS_CP_OPCODE_CONFIG_ASE:
    case ASCS_CP_OPCODE_DISABLE_ASE:
    case ASCS_CP_OPCODE_RELEASE_ASE:
    case ASCS_CP_OPCODE_UPDATE_METADATA:
    case ASCS_CP_OPCODE_START:
    case ASCS_CP_OPCODE_STOP:
        break;
    default:
        rsp[0] = opcode;
        rsp[1] = ASCS_CP_NUM_ASE_UNSUPP_OR_INVALID; /* 0xFF */
        gatt_mini_send_indicate(conn, ASE_CTRL_PT_HANDLE, rsp, 2);
        return;
    }

    /* Build response: opcode + num_ase + per-ASE (id, response_code).
     * A request lists at most MAX_ASE_RESPONSES ASEs; extra ASE IDs are
     * ignored (a >8-ASE request on a 2-ASE server is non-conformant). */
    rsp[0] = opcode;
    rsp[1] = num_ase;
    uint8_t rsp_len = 2;
    bool sink_changed = false;
    bool global_error = false; /* any 0x01/0x02 response → 0xFF form */

    for (uint8_t i = 0; i < num_ase && i < MAX_ASE_RESPONSES; i++) {
        uint8_t ase_id = data[2 + i];
        uint8_t rsp_code = ASCS_RSP_NO_REASON;

        if (ase_id == SINK_ASE_ID) {
            uint8_t old_state = s_sink_ase_ctx.state;

            /* Config ASE (0x01) from Codec Configured carries the QoS config:
             * parse the QoS block before the transition. */
            if (opcode == ASCS_CP_OPCODE_CONFIG_ASE &&
                old_state == ASCS_ASE_STATE_CODEC_CONFIGURED) {
                if (len < (uint16_t)(3 + i + QOS_PARAMS_LEN)) {
                    rsp_code = ASCS_RSP_INVALID_QOS;
                } else {
                    ase_parse_qos_params(data + 3 + i);
                }
            }

            if (rsp_code == ASCS_RSP_NO_REASON) {
                int ns = ase_transition(old_state, opcode);
                if (ns < 0) {
                    rsp_code = (uint8_t)(-ns);
                } else {
                    s_sink_ase_ctx.state = (uint8_t)ns;
                    rsp_code = ASCS_RSP_SUCCESS;
                    if ((uint8_t)ns != old_state) {
                        sink_changed = true;
                        /* Idle means no configuration: drop the stale
                         * negotiated values when the ASE is released. */
                        if ((uint8_t)ns == ASCS_ASE_STATE_IDLE) {
                            s_sink_ase_ctx.target_cig_id = 0;
                            s_sink_ase_ctx.target_cis_id = 0;
                            s_sink_ase_ctx.target_sdu_interval = 0;
                            s_sink_ase_ctx.target_max_sdu = 0;
                            s_sink_ase_ctx.target_rtn = 0;
                            s_sink_ase_ctx.target_phy = 0;
                            s_sink_ase_ctx.target_max_transport_latency = 0;
                        }
                    }
                }
            }
        } else if (ase_id == SOURCE_ASE_ID) {
            /* KIN is a sink-only device: the Source ASE direction is not
             * supported, so every Control Point opcode targeting it is
             * rejected with ASE Direction Not Supported (0x04). The Source
             * ASE characteristic stays permanently Idle. */
            rsp_code = ASCS_RSP_ASE_DIRECTION_NOT_SUPPORTED;
        } else {
            rsp_code = ASCS_RSP_INVALID_ASE_ID;
        }

        /* ASCS v1.0 §3.6.1.3: when any response code is 0x01 (Op Code Not
         * Supported) or 0x02 (Invalid ASE ID), the response collapses to
         * Number_of_ASEs = 0xFF and omits the per-ASE list. Valid per-ASE
         * operations already applied above are kept (matching the reference
         * implementations); only the response format changes. */
        if (rsp_code == ASCS_RSP_OPCODE_NOT_SUPPORTED || rsp_code == ASCS_RSP_INVALID_ASE_ID) {
            global_error = true;
            continue;
        }

        rsp[rsp_len++] = ase_id;
        rsp[rsp_len++] = rsp_code;
    }

    if (global_error) {
        rsp[1] = ASCS_CP_NUM_ASE_UNSUPP_OR_INVALID; /* 0xFF */
        rsp_len = 2;
    } else {
        rsp[1] = (uint8_t)((rsp_len - 2) / 2); /* entries actually emitted */
    }

    /* ASCS v1.0 §3.6.1.3: the Control Point response is transmitted as an
     * ATT indication on the ASE Control Point characteristic. */
    gatt_mini_send_indicate(conn, ASE_CTRL_PT_HANDLE, rsp, rsp_len);

    /* ASCS v1.0 §3.6.1.4: notify the Sink ASE after a state change. */
    if (sink_changed)
        le_audio_ase_notify_sink_ase(conn);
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
    /* The Control Point value buffer is sized for a full Config ASE PDU
     * (codec + QoS + metadata fields can exceed 20 octets). Never silently
     * truncate a conformant write: 64 octets covers every valid ASCS CP PDU
     * (a Config ASE with codec config + QoS fields + metadata). Only clamp
     * at the true buffer limit for non-conformant oversized writes. */
    if (len > sizeof(s_ase_ctrl_pt))
        len = sizeof(s_ase_ctrl_pt);
    memcpy(s_ase_ctrl_pt, data, len);
    handle_ase_ctrl_pt(conn, s_ase_ctrl_pt, len);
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
    {LE_AUDIO_CHAR_SINK_PAC, NULL, 0x0000, GATT_PERM_READ, sizeof(s_sink_pac), read_sink_pac, NULL},
    /* Source PAC (read) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SOURCE_PAC, NULL, 0x0000, GATT_PERM_READ, sizeof(s_source_pac), read_source_pac,
     NULL},
    /* Available Audio Contexts (read, 2 octets) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_AVAILABLE_AUDIO_CTX, NULL, 0x0000, GATT_PERM_READ, sizeof(s_available_ctx),
     read_available_ctx, NULL},
    /* Supported Audio Contexts (read, 2 octets) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SUPPORTED_AUDIO_CTX, NULL, 0x0000, GATT_PERM_READ, sizeof(s_supported_ctx),
     read_supported_ctx, NULL},
};

static const gatt_attr_def_t s_ascs_attrs[] = {
    /* primary service: ASCS */
    {0x2800, NULL, 0x0000, 0, 0, NULL, NULL},
    /* Sink ASE (read + notify) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SINK_ASE, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_NOTIFY, 1, read_sink_ase,
     NULL},
    {0x2902, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL},
    /* Source ASE (read + notify) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SOURCE_ASE, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_NOTIFY, 1, read_source_ase,
     NULL},
    {0x2902, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL},
    /* ASE Control Point (write, notify response) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_ASE_CTRL_PT, NULL, 0x0000, GATT_PERM_WRITE, sizeof(s_ase_ctrl_pt), NULL,
     write_ase_ctrl_pt},
};

/* ---- public API ---- */

void le_audio_services_init(void) {
    /* Reset the ASE state machine: both ASEs back to Idle with cleared QoS
     * params. Re-init must not inherit state from a previous session. */
    memset(&s_sink_ase_ctx, 0, sizeof(s_sink_ase_ctx));
    memset(&s_source_ase_ctx, 0, sizeof(s_source_ase_ctx));

    static gatt_service_t s_pacs = {
        /* Base 0x0011, not 0x0010: gatt_mini uses global handles
         * (service_handle + attr index) with no overlap allowed — DIS owns
         * 0x000A..0x0010, so PACS (9 attrs) must start at 0x0011 to end at
         * 0x0019 clear of ASCS's 0x0020. With 0x0010 the two services
         * collided and primary-service discovery produced overlapping
         * elements the client rejected. */
        .service_handle = 0x0011,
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
    if (cig_id)
        *cig_id = s_sink_ase_ctx.target_cig_id;
    if (cis_id)
        *cis_id = s_sink_ase_ctx.target_cis_id;
}

uint16_t le_audio_ase_get_sdu_interval(void) {
    return s_sink_ase_ctx.target_sdu_interval;
}
