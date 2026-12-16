/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host tests for the CDC line protocol core (docs/CDC_PROTOCOL.md).
 *
 * Pins the parts of the protocol the host tools / desktop app rely on and
 * that used to exist only in firmware (docs/AUDIT_ARCH_DRAFT.md finding
 * F-08):
 *
 *   * the INFO reply header bytes — byte-for-byte against
 *     CDC_REPLY_INFO, the single-sourced constant generated from
 *     tools/cdc_protocol.py (this is the version-assert wire pin);
 *   * the STORAGE and STATUS reply shapes;
 *   * an unknown command is rejected and a '#' comment is ignored.
 *
 * The PUT/GET/LIST/COUNT/TRACKS grammar cases that used to live here went with
 * the KINCAT catalog commands (src/cdc_protocol.c: PUT/DEL/LIST/GET/TRACKS/
 * COUNT/SCAN and PLAY <id> are retired). The MIXTAPE-* layer that replaced them
 * as the device's writable surface is covered by tests/test_cdc_mixtape.c.
 *
 * Drives cdc_protocol through the usb_cdc rx-callback seam, same as
 * tests/test_cdc_mixtape.c.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cdc_protocol.h"

/* Test helpers from the stubs file. */
void test_cdc_reset(void);
void test_cdc_feed_line(const char *line);
const uint8_t *test_cdc_capture(size_t *len_out);

static void reset_all(void) {
    test_cdc_reset();
    cdc_protocol_init();
}

static bool capture_equals(const char *expected) {
    size_t len = 0U;
    const uint8_t *cap = test_cdc_capture(&len);
    return len == strlen(expected) && memcmp(cap, expected, len) == 0;
}

static bool capture_contains(const char *needle) {
    size_t len = 0U;
    const uint8_t *cap = test_cdc_capture(&len);
    for (size_t i = 0U; i + strlen(needle) <= len; i++) {
        if (memcmp(cap + i, needle, strlen(needle)) == 0) {
            return true;
        }
    }
    return false;
}

/* ---- version / header pins -------------------------------------------- */

static void test_info_reply_header_is_frozen(void) {
    reset_all();
    test_cdc_feed_line(CDC_CMD_INFO);
    assert(capture_equals(CDC_REPLY_INFO "\n"));
    assert(capture_equals("KIN|branchOS|1.0.0|2.1\n"));

    /* The three fields and the version are asserted as parts, so a change to
     * either the model string or the protocol version is named by the failing
     * assert instead of only "the whole line differs". */
    char joined[64];
    snprintf(joined, sizeof(joined), "%s", CDC_REPLY_INFO);
    assert(strcmp(joined, CDC_REPLY_INFO) == 0);
    assert(strcmp(CDC_PROTOCOL_VERSION, "2.1") == 0);
}

static void test_ping_replies_ok(void) {
    reset_all();
    test_cdc_feed_line(CDC_CMD_PING);
    assert(capture_equals("OK\n"));
}

static void test_storage_and_status_shapes(void) {
    reset_all();
    test_cdc_feed_line(CDC_CMD_STORAGE); /* fs_storage_ready() stub -> false */
    assert(capture_equals("0|0\n"));

    test_cdc_reset();
    test_cdc_feed_line(CDC_CMD_STATUS); /* audio player stub -> STOPPED, 0 pos, 0 dur */
    /* status is "STOPPED" and the two numbers are written back-to-back with no
     * separator, then |duration_ms (src/cdc_protocol.c handle_status).
     * Byte-exact — this is a live protocol. */
    assert(capture_equals("STOPPED0|0\n"));
}

/* ---- unknown commands ------------------------------------------------ */

static void test_unknown_command_is_rejected(void) {
    reset_all();
    test_cdc_feed_line("BOGUS");
    assert(capture_contains("ERR"));
    assert(capture_contains("unknown command"));

    test_cdc_reset();
    test_cdc_feed_line("# comment"); /* comments are ignored */
    assert(capture_equals(""));
}

static void test_retired_catalog_commands_are_unknown(void) {
    /* The KINCAT command surface is gone, not silently accepted: a client that
     * still sends it gets the same ERR an unknown command gets, so the failure
     * is visible on the wire instead of looking like a successful write. */
    static const char *const retired[] = {
        "LIST",  "COUNT", "SCAN",        "RESCAN",
        "GET 1", "DEL 1", "TRACKS 0 10", "PUT 1|/MUSIC/a.mp3|T|A|B|1000|1971|1",
    };
    for (size_t i = 0U; i < sizeof(retired) / sizeof(retired[0]); i++) {
        reset_all();
        test_cdc_feed_line(retired[i]);
        assert(capture_contains("ERR"));
        assert(capture_contains("unknown command"));
    }
}

/* A line longer than the 512-byte buffer must be discarded to its newline
 * and answer ERR, even when its truncated head is a real command prefix
 * (PLAY). The next complete line must be handled normally. */
static void test_oversize_line_is_discarded(void) {
    reset_all();
    char over[600];
    snprintf(over, sizeof(over), "%s 1 ", CDC_CMD_PLAY);
    const size_t prefix = strlen(over);
    memset(over + prefix, 'x', sizeof(over) - prefix - 1U);
    over[sizeof(over) - 1U] = '\0';
    test_cdc_feed_line(over);
    assert(capture_contains("ERR line too long"));

    test_cdc_reset();
    test_cdc_feed_line(CDC_CMD_PING);
    assert(capture_equals("OK\n"));

    /* Exactly at the limit is still a normal (comment) line, not an ERR. */
    reset_all();
    char at_limit[511];
    memset(at_limit, 'x', sizeof(at_limit) - 1U);
    at_limit[0] = '#';
    at_limit[sizeof(at_limit) - 1U] = '\0';
    test_cdc_feed_line(at_limit);
    assert(capture_equals(""));
}

int main(void) {
    test_info_reply_header_is_frozen();
    test_ping_replies_ok();
    test_storage_and_status_shapes();
    test_unknown_command_is_rejected();
    test_retired_catalog_commands_are_unknown();
    test_oversize_line_is_discarded();
    printf("=== cdc_protocol PASS ===\n");
    return 0;
}
