#include "cdc_protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kin_catalog.h"
#include "kin_catalog_format.h"
#include "usb_cdc.h"

#define MAX_LINE 512

static char s_line[MAX_LINE];
static size_t s_line_pos;

static void send_ok(void) {
    usb_cdc_write("OK\n", 3);
}

static void send_error(const char *msg) {
    usb_cdc_write("ERR ", 4);
    usb_cdc_write(msg, strlen(msg));
    usb_cdc_write("\n", 1);
}

static void send_text(const char *data, size_t length) {
    usb_cdc_write(data, length);
}

static int parse_put(const char *line) {
    kin_catalog_record_t record;
    memset(&record, 0, sizeof(record));

    unsigned long id, duration_ms;
    unsigned int yr, trk;
    if (sscanf(line, "PUT %lu|%99[^|]|%99[^|]|%99[^|]|%99[^|]|%lu|%u|%u",
               &id, record.path, record.title, record.artist, record.album,
               &duration_ms, &yr, &trk) != 8) {
        send_error("PUT requires: id|path|title|artist|album|duration|year|track");
        return -1;
    }
    record.id = (uint32_t)id;
    record.duration_ms = (uint32_t)duration_ms;
    record.year = (uint16_t)yr;
    record.track_number = (uint16_t)trk;

    kin_catalog_status_t st = kin_catalog_put(&record);
    if (st != KIN_CATALOG_OK) {
        send_error("catalog write failed");
        return -1;
    }
    send_ok();
    return 0;
}

static int parse_del(const char *line) {
    unsigned long id;
    if (sscanf(line, "DEL %lu", &id) != 1) {
        send_error("DEL requires: id");
        return -1;
    }

    kin_catalog_status_t st = kin_catalog_remove((uint32_t)id);
    if (st != KIN_CATALOG_OK) {
        send_error("catalog remove failed");
        return -1;
    }
    send_ok();
    return 0;
}

static int parse_list(void) {
    uint32_t count = kin_catalog_count();
    char buf[64];
    snprintf(buf, sizeof(buf), "%lu\n", (unsigned long)count);
    send_text(buf, strlen(buf));

    for (uint32_t i = 0; i < count; i++) {
        kin_catalog_record_t record;
        if (!kin_catalog_get(i, &record)) {
            continue;
        }
        snprintf(buf, sizeof(buf), "%lu\n", (unsigned long)record.id);
        send_text(buf, strlen(buf));
    }
    return 0;
}

static int parse_get(const char *line) {
    unsigned long id;
    if (sscanf(line, "GET %lu", &id) != 1) {
        send_error("GET requires: id");
        return -1;
    }

    uint32_t count = kin_catalog_count();
    for (uint32_t i = 0; i < count; i++) {
        kin_catalog_record_t record;
        if (!kin_catalog_get(i, &record)) {
            continue;
        }
        if (record.id == (uint32_t)id) {
            char buf[MAX_LINE];
            snprintf(buf, sizeof(buf),
                     "%lu|%s|%s|%s|%s|%lu|%u|%u\n",
                     (unsigned long)record.id, record.path, record.title,
                     record.artist, record.album,
                     (unsigned long)record.duration_ms,
                     (unsigned int)record.year,
                     (unsigned int)record.track_number);
            send_text(buf, strlen(buf));
            return 0;
        }
    }

    send_error("not found");
    return -1;
}

static int parse_count(void) {
    uint32_t count = kin_catalog_count();
    char buf[32];
    snprintf(buf, sizeof(buf), "%lu\n", (unsigned long)count);
    send_text(buf, strlen(buf));
    return 0;
}

static void process_line(const char *line) {
    if (strncmp(line, "PUT ", 4) == 0) {
        parse_put(line);
    } else if (strncmp(line, "DEL ", 4) == 0) {
        parse_del(line);
    } else if (strcmp(line, "LIST") == 0) {
        parse_list();
    } else if (strncmp(line, "GET ", 4) == 0) {
        parse_get(line);
    } else if (strcmp(line, "COUNT") == 0) {
        parse_count();
    } else if (strcmp(line, "PING") == 0) {
        send_ok();
    } else if (line[0] != '\0' && line[0] != '#') {
        send_error("unknown command");
    }
}

static void rx_callback(const uint8_t *data, size_t length) {
    for (size_t i = 0; i < length; i++) {
        char c = (char)data[i];

        if (c == '\n' || c == '\r') {
            if (s_line_pos > 0) {
                s_line[s_line_pos] = '\0';
                process_line(s_line);
                s_line_pos = 0;
            }
        } else if (s_line_pos < MAX_LINE - 1) {
            s_line[s_line_pos++] = c;
        }
    }
}

void cdc_protocol_init(void) {
    s_line_pos = 0;
    usb_cdc_set_rx_callback(rx_callback);
}
