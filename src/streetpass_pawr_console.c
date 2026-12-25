/* SPDX-License-Identifier: BSD-3-Clause */
/* RTT console binding for the StreetPass PAwR transport:
 *   pawr adv
 *   pawr scan <aa:bb:cc:dd:ee:ff> [adv_sid]
 *   pawr off
 *   pawr status
 * This is the owner-run board proof surface; it makes no RF/HIL claim by
 * itself and prints every HCI result to RTT channel 0. */
#include "streetpass_pawr_console.h"

#include <stdio.h>
#include <string.h>

#include "segger_rtt.h"
#include "streetpass_pawr.h"

static streetpass_adapter_t s_adapter;
static streetpass_pawr_t s_pawr;
static bool s_ready;
static uint16_t s_last_data_requests;
static uint16_t s_last_responses;
static uint16_t s_last_reports;
static uint16_t s_last_sent;

static void ensure_ready(void) {
    if (s_ready) {
        return;
    }
    streetpass_adapter_init(&s_adapter);
    streetpass_pawr_init(&s_pawr, &s_adapter, streetpass_pawr_minible_ops());
    s_ready = true;
}

static void default_profile(sp_avatar_profile_t *p) {
    memset(p, 0, sizeof(*p));
    p->flags = SP_LIMIT_CONSENT_USERNAME | SP_LIMIT_CONSENT_TOP_GENRES;
    p->username_len = 3U;
    memcpy(p->username, "KIN", 3U);
    p->top_genres[0] = 3U;
    p->top_genres[1] = 5U;
    p->top_genres[2] = 8U;
    for (uint8_t i = 0; i < SP_LIMIT_DIGEST_LEN; ++i) {
        p->avatar_digest[i] = (uint8_t)(0x10U + i);
        p->pubkey_hash[i] = (uint8_t)(0x80U + i);
    }
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F')
        return 10 + (c - 'A');
    return -1;
}

static bool parse_mac(const char *text, uint8_t out[6], const char **rest) {
    int nibbles = 0;
    int high = -1;
    const char *at = text;
    while (*at != '\0' && *at != ' ' && *at != '\t') {
        if (*at == ':' || *at == '-') {
            ++at;
            continue;
        }
        const int d = hex_digit(*at);
        if (d < 0) {
            return false;
        }
        if (high < 0) {
            high = d;
        } else {
            if (nibbles >= 6) {
                return false;
            }
            out[nibbles++] = (uint8_t)((high << 4) | d);
            high = -1;
        }
        ++at;
    }
    if (nibbles != 6 || high >= 0) {
        return false;
    }
    *rest = at;
    return true;
}

void streetpass_pawr_console_event(const mini_ble_evt_t *evt) {
    if (!s_ready || evt == NULL) {
        return;
    }
    const mini_ble_err_t err = streetpass_pawr_on_event(&s_pawr, evt);
    if (err != MINI_BLE_OK) {
        printf("[PAWR] event type=%u err=%d\r\n", (unsigned)evt->type, (int)err);
        return;
    }
    if (s_pawr.data_requests != s_last_data_requests) {
        s_last_data_requests = s_pawr.data_requests;
        if (s_last_data_requests <= 4U || (s_last_data_requests % 100U) == 0U) {
            printf("[PAWR] data_request n=%u range=%u+%u chunks=%u\r\n",
                   (unsigned)s_last_data_requests, (unsigned)evt->pawr_subevent_start,
                   (unsigned)evt->pawr_subevent_count, (unsigned)s_pawr.own_chunk_count);
        }
    }
    if (s_pawr.responses != s_last_responses) {
        s_last_responses = s_pawr.responses;
        if (s_last_responses <= 4U || (s_last_responses % 100U) == 0U) {
            printf("[PAWR] response n=%u slot=%u len=%u refusal=%d encounters=%u\r\n",
                   (unsigned)s_last_responses, (unsigned)evt->pawr_response_slot,
                   (unsigned)evt->value_len, (int)s_pawr.last_refusal,
                   (unsigned)s_adapter.engine.encounter_count);
        }
    }
    if (s_pawr.reports != s_last_reports) {
        s_last_reports = s_pawr.reports;
        if (s_last_reports <= 4U || (s_last_reports % 100U) == 0U) {
            printf("[PAWR] report n=%u sub=%u len=%u claims=%u encounters=%u\r\n",
                   (unsigned)s_last_reports, (unsigned)evt->pawr_subevent, (unsigned)evt->value_len,
                   (unsigned)s_pawr.sent, (unsigned)s_adapter.engine.encounter_count);
        }
    }
    if (s_pawr.sent != s_last_sent) {
        s_last_sent = s_pawr.sent;
    }
    if (evt->type == MINI_BLE_EVT_PAWR_SYNC_ESTABLISHED) {
        printf("[PAWR] sync status=%u handle=0x%04x subevts=%u\r\n", (unsigned)evt->status,
               (unsigned)evt->pawr_sync_handle, (unsigned)evt->pawr_num_subevents);
    } else if (evt->type == MINI_BLE_EVT_PAWR_SYNC_LOST) {
        printf("[PAWR] sync lost handle=0x%04x\r\n", (unsigned)evt->pawr_sync_handle);
    }
}

int rtt_console_cmd_pawr(const char *args) {
    ensure_ready();
    while (*args == ' ' || *args == '\t') {
        ++args;
    }
    if (strcmp(args, "help") == 0 || *args == '\0') {
        printf("[PAWR] commands: pawr adv | pawr scan <mac> [sid] | pawr off | pawr status\r\n");
        return 1;
    }
    if (strcmp(args, "status") == 0) {
        printf("[PAWR] mode=%d synced=%u sync=0x%04x chunks=%u data_req=%u rsp=%u "
               "reports=%u sent=%u encounters=%u refusal=%d\r\n",
               (int)s_pawr.mode, (unsigned)s_pawr.synced, (unsigned)s_pawr.sync_handle,
               (unsigned)s_pawr.own_chunk_count, (unsigned)s_pawr.data_requests,
               (unsigned)s_pawr.responses, (unsigned)s_pawr.reports, (unsigned)s_pawr.sent,
               (unsigned)s_adapter.engine.encounter_count, (int)s_adapter.engine.last_refusal);
        return 1;
    }
    if (strcmp(args, "off") == 0) {
        mini_ble_err_t err = MINI_BLE_OK;
        if (s_pawr.mode == STREETPASS_PAWR_BROADCAST) {
            err = streetpass_pawr_broadcast_stop(&s_pawr);
        } else if (s_pawr.mode == STREETPASS_PAWR_SCAN) {
            err = streetpass_pawr_scan_stop(&s_pawr);
        }
        printf("[PAWR] off err=%d mode=%d\r\n", (int)err, (int)s_pawr.mode);
        return 1;
    }
    if (strncmp(args, "adv", 3) == 0 && (args[3] == '\0' || args[3] == ' ')) {
        streetpass_pawr_config_t cfg;
        streetpass_pawr_default_config(&cfg);
        sp_avatar_profile_t profile;
        default_profile(&profile);
        const mini_ble_err_t err = streetpass_pawr_broadcast_start(&s_pawr, &profile, &cfg);
        printf("[PAWR] adv start err=%d handle=%u sid=%u subevts=%u chunks=%u\r\n", (int)err,
               (unsigned)cfg.adv_handle, (unsigned)cfg.adv_sid, (unsigned)s_pawr.cfg.num_subevents,
               (unsigned)s_pawr.own_chunk_count);
        return 1;
    }
    if (strncmp(args, "scan", 4) == 0 && (args[4] == ' ' || args[4] == '\t')) {
        const char *mac_text = args + 4;
        while (*mac_text == ' ' || *mac_text == '\t') {
            ++mac_text;
        }
        uint8_t addr[6];
        const char *rest = NULL;
        if (!parse_mac(mac_text, addr, &rest)) {
            printf("[PAWR] scan needs <aa:bb:cc:dd:ee:ff> [sid]\r\n");
            return 1;
        }
        while (*rest == ' ' || *rest == '\t') {
            ++rest;
        }
        unsigned sid = 1U;
        if (*rest >= '0' && *rest <= '9') {
            sid = 0U;
            while (*rest >= '0' && *rest <= '9') {
                sid = sid * 10U + (unsigned)(*rest - '0');
                ++rest;
            }
        }
        if (sid > 15U) {
            printf("[PAWR] scan sid must be 0..15\r\n");
            return 1;
        }
        streetpass_pawr_config_t cfg;
        streetpass_pawr_default_config(&cfg);
        cfg.adv_sid = (uint8_t)sid;
        sp_avatar_profile_t profile;
        default_profile(&profile);
        const mini_ble_err_t err = streetpass_pawr_scan_start(&s_pawr, &profile, &cfg, addr, 0U);
        printf("[PAWR] scan start err=%d mac=%02x:%02x:%02x:%02x:%02x:%02x sid=%u chunks=%u\r\n",
               (int)err, addr[0], addr[1], addr[2], addr[3], addr[4], addr[5], sid,
               (unsigned)s_pawr.own_chunk_count);
        return 1;
    }
    printf("[PAWR] unknown; try pawr help\r\n");
    return 1;
}
