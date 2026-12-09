/* SPDX-License-Identifier: BSD-3-Clause */
/* HCI [code][plen][payload] normalization against the generated golden bytes. */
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
} kEvents[] = {
#include "abi/generated/minible_events.inc"
};

static const char *event_name(int32_t value) {
    for (size_t i = 0; i < sizeof(kEvents) / sizeof(kEvents[0]); ++i) {
        if (kEvents[i].value == value && strncmp(kEvents[i].name, "MB_EVT_", 7) == 0) {
            return kEvents[i].name;
        }
    }
    return "UNKNOWN";
}

static char *field(char **cursor) {
    if (cursor == NULL || *cursor == NULL) {
        return NULL;
    }
    char *start = *cursor;
    char *sep = strchr(start, '|');
    if (sep != NULL) {
        *sep = '\0';
        *cursor = sep + 1;
    } else {
        *cursor = NULL;
    }
    return start;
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

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: test_hci_demux <hci.golden.txt>\n");
        return 2;
    }
    FILE *file = fopen(argv[1], "r");
    if (file == NULL) {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 2;
    }
    mb_engine_t engine;
    CHECK(mb_init(&engine) == MB_OK);
    char line[512];
    int32_t rows = 0;

    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '#' || line[0] == '\n' || strncmp(line, "name|", 5) == 0) {
            continue;
        }
        char *cursor = line;
        char *name = field(&cursor);
        char *bytes_hex = field(&cursor);
        char *code_s = field(&cursor);
        char *plen_s = field(&cursor);
        char *subevent_s = field(&cursor);
        char *kind_s = field(&cursor);
        char *handle_s = field(&cursor);
        char *status_s = field(&cursor);
        char *payload_hex = field(&cursor);
        char *truncated_s = field(&cursor);
        char *event_s = field(&cursor);
        CHECK(name != NULL && bytes_hex != NULL && event_s != NULL);
        event_s[strcspn(event_s, "\r\n")] = '\0';

        uint8_t raw[128];
        const int32_t raw_len = hex_bytes(bytes_hex, raw, sizeof(raw));
        CHECK(raw_len >= 2);
        mb_hci_frame_t frame;
        CHECK(mb_hci_normalize(&engine, raw, raw_len, &frame) == MB_OK);
        CHECK(frame.code == atoi(code_s) && frame.plen == atoi(plen_s));
        CHECK(frame.subevent == atoi(subevent_s));
        CHECK(strcmp(mb_hci_kind_name(frame.kind), kind_s) == 0);
        CHECK(frame.handle == atoi(handle_s) && frame.status == atoi(status_s));
        CHECK(frame.truncated == atoi(truncated_s));
        const int32_t expected_payload = hex_bytes(payload_hex, raw, sizeof(raw));
        if (frame.payload_len != expected_payload) {
            fprintf(stderr, "%s: payload_len=%d expected=%d payload=%s\n",
                    name, frame.payload_len, expected_payload, payload_hex);
        }
        CHECK(frame.payload_len == expected_payload);
        for (int32_t i = 0; i < frame.payload_len; ++i) {
            CHECK(frame.payload[i] == raw[i]);
        }
        mb_event_t event;
        CHECK(mb_hci_to_event(&frame, &event) == MB_OK);
        CHECK(strcmp(event_name(event.type), event_s) == 0);
        ++rows;
    }
    fclose(file);
    CHECK(rows == 3);
    printf("hci-demux: %d golden frames OK\n", rows);
    return 0;
}
