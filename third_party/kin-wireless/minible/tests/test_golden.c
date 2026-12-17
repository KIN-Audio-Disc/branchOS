/* SPDX-License-Identifier: BSD-3-Clause */
/* Replay the generated lifecycle trace and re-derive the generated HCI/ATT
 * bytes through the engine. A fixture that drifted from abi.json fails here. */
#include "minible/minible_abi.h"
#include "minible/minible_modules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            return 1;                                                                  \
        }                                                                              \
    } while (0)

static const struct {
    int32_t value;
    const char *name;
} kNames[] = {
#include "abi/generated/minible_events.inc"
};

static int32_t value_of(const char *name) {
    for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
        if (strcmp(kNames[i].name, name) == 0) {
            return kNames[i].value;
        }
    }
    return -9999;
}

static const char *name_of(int32_t value, const char *prefix) {
    const size_t prefix_len = strlen(prefix);
    for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
        if (kNames[i].value == value && strncmp(kNames[i].name, prefix, prefix_len) == 0) {
            return kNames[i].name;
        }
    }
    return "UNKNOWN";
}

static int32_t hex_bytes(const char *hex, uint8_t *out, int32_t cap) {
    const size_t len = strlen(hex);
    if ((len & 1U) != 0U || len / 2U > (size_t)cap) {
        return -1;
    }
    for (size_t i = 0; i < len / 2U; ++i) {
        char pair[3] = {hex[2 * i], hex[2 * i + 1], '\0'};
        out[i] = (uint8_t)strtoul(pair, NULL, 16);
    }
    return (int32_t)(len / 2U);
}

static char *field(char **cursor) {
    char *start = *cursor;
    if (start == NULL) {
        return NULL;
    }
    char *sep = strchr(start, '|');
    if (sep != NULL) {
        *sep = '\0';
        *cursor = sep + 1;
    } else {
        *cursor = NULL;
    }
    return start;
}

static int replay_lifecycle(const char *path) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return 2;
    }
    mb_engine_t engine;
    CHECK(mb_init(&engine) == MB_OK);
    char line[256];
    int32_t rows = 0;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '#') {
            continue;
        }
        char n_s[16], event_s[64], addr_s[32], state_s[64], actions_s[128];
        int32_t handle = 0;
        int32_t slot = 0;
        if (sscanf(line, "%15s %63s %d %31s %63s %127s %d", n_s, event_s, &handle,
                   addr_s, state_s, actions_s, &slot) != 7) {
            fclose(file);
            return 1;
        }
        mb_event_t evt;
        memset(&evt, 0, sizeof(evt));
        evt.type = value_of(event_s);
        evt.handle = handle;
        CHECK(evt.type >= 0);
        CHECK(hex_bytes(addr_s, evt.addr, MB_LIMIT_ADDR_LEN) == MB_LIMIT_ADDR_LEN);

        mb_action_t actions[MB_LIMIT_ACTION_QUEUE_MAX];
        const int32_t emitted = mb_lifecycle_step(&engine, &evt, actions, 4);
        CHECK(strcmp(mb_state_name(engine.lifecycle.state), state_s) == 0);
        const int32_t expect_actions = strcmp(actions_s, "-") == 0 ? 0 : 1;
        CHECK(emitted == expect_actions);
        if (expect_actions == 1) {
            char expected[64];
            (void)sscanf(actions_s, "%63s", expected);
            CHECK(strcmp(name_of(actions[0].type, "MB_ACT_"), expected) == 0);
        }
        CHECK(mb_lifecycle_slot(&engine.lifecycle, handle) == slot);
        ++rows;
    }
    fclose(file);
    CHECK(rows == 5);
    mb_health_t health;
    CHECK(mb_health_get(&engine, &health) == MB_OK);
    CHECK(health.connect_inds == 2 && health.connect_accepts == 2);
    return 0;
}

static int check_att(const char *path) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return 2;
    }
    mb_engine_t engine;
    CHECK(mb_init(&engine) == MB_OK);
    const uint8_t value[1] = {0x42};
    CHECK(mb_att_register(&engine, 1, value, 1) == MB_OK);
    CHECK(mb_att_register(&engine, 2, value, 1) == MB_OK);
    CHECK(mb_att_register(&engine, 3, NULL, 0) == MB_OK);
    char line[256];
    int32_t rows = 0;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '#' || strncmp(line, "name|", 5) == 0) {
            continue;
        }
        char *cursor = line;
        char *name = field(&cursor);
        char *handle_s = field(&cursor);
        char *pdu_s = field(&cursor);
        char *rsp_s = field(&cursor);
        char *events_s = field(&cursor);
        CHECK(name != NULL && pdu_s != NULL && events_s != NULL);
        events_s[strcspn(events_s, "\r\n")] = '\0';
        const int32_t handle = atoi(handle_s);
        uint8_t pdu[64], expected[64], rsp[64];
        const int32_t pdu_len = hex_bytes(pdu_s, pdu, sizeof(pdu));
        const int32_t expected_len = hex_bytes(rsp_s, expected, sizeof(expected));
        if (pdu_len <= 0 || expected_len <= 0) {
            fprintf(stderr, "%s: pdu=%s (%d) rsp=%s (%d)\n", name, pdu_s, pdu_len,
                    rsp_s, expected_len);
        }
        CHECK(pdu_len > 0 && expected_len > 0);
        mb_event_t events[2];
        int32_t rsp_len = 0;
        int32_t event_count = 0;
        CHECK(mb_att_process(&engine, handle, pdu, pdu_len, rsp, sizeof(rsp), &rsp_len,
                             events, 2, &event_count) == MB_OK);
        if (rsp_len != expected_len || memcmp(rsp, expected, (size_t)rsp_len) != 0) {
            fprintf(stderr, "%s: rsp_len=%d expected=%d rsp=%s\n", name, rsp_len,
                    expected_len, rsp_s);
        }
        CHECK(rsp_len == expected_len && memcmp(rsp, expected, (size_t)rsp_len) == 0);
        if (strcmp(events_s, "-") == 0) {
            CHECK(event_count == 0);
        } else {
            CHECK(event_count == 1 &&
                  strcmp(name_of(events[0].type, "MB_EVT_"), events_s) == 0);
        }
        ++rows;
    }
    fclose(file);
    CHECK(rows == 3);
    return 0;
}

static int check_hci(const char *path) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        return 2;
    }
    mb_engine_t engine;
    CHECK(mb_init(&engine) == MB_OK);
    char line[256];
    int32_t rows = 0;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '#' || strncmp(line, "name|", 5) == 0) {
            continue;
        }
        char *cursor = line;
        char *name = field(&cursor);
        char *bytes_s = field(&cursor);
        char *code_s = field(&cursor);
        char *plen_s = field(&cursor);
        char *subevent_s = field(&cursor);
        char *kind_s = field(&cursor);
        char *handle_s = field(&cursor);
        char *status_s = field(&cursor);
        char *payload_s = field(&cursor);
        char *truncated_s = field(&cursor);
        char *event_s = field(&cursor);
        CHECK(name != NULL && bytes_s != NULL && code_s != NULL && plen_s != NULL &&
              subevent_s != NULL && kind_s != NULL && handle_s != NULL &&
              status_s != NULL && payload_s != NULL && truncated_s != NULL &&
              event_s != NULL);
        truncated_s[strcspn(truncated_s, "\r\n")] = '\0';
        event_s[strcspn(event_s, "\r\n")] = '\0';
        uint8_t raw[64], expected[64];
        const int32_t raw_len = hex_bytes(bytes_s, raw, sizeof(raw));
        CHECK(raw_len >= 2);
        mb_hci_frame_t frame;
        CHECK(mb_hci_normalize(&engine, raw, raw_len, &frame) == MB_OK);
        CHECK(frame.code == atoi(code_s));
        CHECK(frame.plen == atoi(plen_s));
        CHECK(frame.subevent == atoi(subevent_s));
        CHECK(strcmp(mb_hci_kind_name(frame.kind), kind_s) == 0);
        CHECK(frame.handle == atoi(handle_s));
        CHECK(frame.status == atoi(status_s));
        CHECK(frame.truncated == atoi(truncated_s));
        CHECK(frame.payload_len == hex_bytes(payload_s, expected, sizeof(expected)));
        CHECK(frame.payload_len == 0 ||
              memcmp(frame.payload, expected, (size_t)frame.payload_len) == 0);
        mb_event_t evt;
        CHECK(mb_hci_to_event(&frame, &evt) == MB_OK);
        CHECK(evt.type == value_of(event_s));
        CHECK(strcmp(name_of(evt.type, "MB_EVT_"), event_s) == 0);
        ++rows;
    }
    fclose(file);
    CHECK(rows == 3);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: test_golden <fixtures-dir>\n");
        return 2;
    }
    char path[512];
    (void)snprintf(path, sizeof(path), "%s/connection-lifecycle.golden.txt", argv[1]);
    if (replay_lifecycle(path) != 0) {
        return 1;
    }
    (void)snprintf(path, sizeof(path), "%s/att.golden.txt", argv[1]);
    if (check_att(path) != 0) {
        return 1;
    }
    (void)snprintf(path, sizeof(path), "%s/hci.golden.txt", argv[1]);
    if (check_hci(path) != 0) {
        return 1;
    }
    printf("golden: lifecycle + ATT + HCI fixtures replayed from abi.json\n");
    return 0;
}
