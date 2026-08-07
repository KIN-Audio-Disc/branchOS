/* SPDX-License-Identifier: BSD-3-Clause */
/* LE Audio GATT services for miniBLE — PACS + ASCS registration.
 *
 * See le_audio_services.h for the UUID assignments. The PAC/context
 * values are spec-shaped placeholder capabilities (LC3 mono 48 kHz /
 * 10 ms, Front-Left location, Media context); the real codec
 * configuration lands with the audio DSP pipeline (Phase 3).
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

/* ASE state: 1 octet, 0x00 = Idle (ASCS v1.0 §3.6). */
static uint8_t s_sink_ase = 0x00;
static uint8_t s_source_ase = 0x00;

/* ASE Control Point: last written opcode+params (ASCS v1.0 §3.6.1.3). */
static uint8_t s_ase_ctrl_pt[20];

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
    return read_fixed(&s_sink_ase, sizeof(s_sink_ase), buf, len);
}

static int read_source_ase(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    return read_fixed(&s_source_ase, sizeof(s_source_ase), buf, len);
}

static int write_ase_ctrl_pt(uint16_t conn, uint16_t attr, const uint8_t *data, uint16_t len) {
    (void)conn;
    (void)attr;
    if (len > sizeof(s_ase_ctrl_pt))
        len = sizeof(s_ase_ctrl_pt);
    memcpy(s_ase_ctrl_pt, data, len);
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
     sizeof(s_sink_ase), read_sink_ase, NULL},
    {0x2902, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL},
    /* Source ASE (read + notify) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_SOURCE_ASE, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_NOTIFY,
     sizeof(s_source_ase), read_source_ase, NULL},
    {0x2902, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL},
    /* ASE Control Point (write) */
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {LE_AUDIO_CHAR_ASE_CTRL_PT, NULL, 0x0000, GATT_PERM_WRITE,
     sizeof(s_ase_ctrl_pt), NULL, write_ase_ctrl_pt},
};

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
