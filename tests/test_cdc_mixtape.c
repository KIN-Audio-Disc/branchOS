/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host tests for the CDC MIXTAPE-* command layer (HEAVEN.md §8.1).
 *
 * Drives cdc_protocol through the usb_cdc rx-callback seam against the
 * mixtape store (in-memory fake backend). Verifies create/list/get/note/
 * entry-add/play/stop round-trips over the wire.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cdc_protocol.h"
#include "mixtape.h"
#include "mixtape_store.h"

/* Test helpers from the stubs file. */
void test_cdc_reset(void);
void test_cdc_feed_line(const char *line);
const uint8_t *test_cdc_capture(size_t *len_out);
int test_mixtape_play_calls(void);
int test_mixtape_stop_calls(void);
uint32_t test_last_mixtape_id(void);

/* ---- in-memory store backend (same pattern as test_mixtape_store.c) ---- */

#define FAKE_FILES 16
#define FAKE_MAX_BYTES (64U * 1024U)

typedef struct {
    char path[64];
    uint8_t bytes[FAKE_MAX_BYTES];
    uint32_t length;
    bool in_use;
    uint32_t cursor;
} fake_file_t;

static fake_file_t s_files[FAKE_FILES];
static fake_file_t *s_current;

static fake_file_t *fake_find(const char *path) {
    for (uint32_t i = 0U; i < FAKE_FILES; i++) {
        if (s_files[i].in_use && strcmp(s_files[i].path, path) == 0) {
            return &s_files[i];
        }
    }
    return NULL;
}

static fake_file_t *fake_alloc(const char *path) {
    fake_file_t *file = fake_find(path);
    if (file != NULL) {
        return file;
    }
    for (uint32_t i = 0U; i < FAKE_FILES; i++) {
        if (!s_files[i].in_use) {
            s_files[i].in_use = true;
            snprintf(s_files[i].path, sizeof(s_files[i].path), "%s", path);
            s_files[i].length = 0U;
            s_files[i].cursor = 0U;
            return &s_files[i];
        }
    }
    return NULL;
}

static bool fake_open(const char *path, uint8_t mode) {
    if (mode == 1U) {
        s_current = fake_alloc(path);
        if (s_current == NULL) {
            return false;
        }
        s_current->length = 0U;
        s_current->cursor = 0U;
        return true;
    }
    s_current = fake_find(path);
    return s_current != NULL;
}

static bool fake_read(void *dst, uint32_t size) {
    if (s_current == NULL || s_current->cursor + size > s_current->length) {
        return false;
    }
    memcpy(dst, s_current->bytes + s_current->cursor, size);
    s_current->cursor += size;
    return true;
}

static bool fake_write(const void *src, uint32_t size) {
    if (s_current == NULL || s_current->cursor + size > FAKE_MAX_BYTES) {
        return false;
    }
    memcpy(s_current->bytes + s_current->cursor, src, size);
    s_current->cursor += size;
    if (s_current->cursor > s_current->length) {
        s_current->length = s_current->cursor;
    }
    return true;
}

static bool fake_seek(uint32_t offset) {
    if (s_current == NULL || offset > FAKE_MAX_BYTES) {
        return false;
    }
    s_current->cursor = offset;
    return true;
}

static bool fake_rename(const char *from, const char *to) {
    fake_file_t *src = fake_find(from);
    if (src == NULL) {
        return false;
    }
    fake_file_t *dst = fake_alloc(to);
    if (dst == NULL) {
        return false;
    }
    memcpy(dst->bytes, src->bytes, src->length);
    dst->length = src->length;
    src->in_use = false;
    return true;
}

static bool fake_close(void) {
    s_current = NULL;
    return true;
}

static bool fake_remove(const char *path) {
    fake_file_t *file = fake_find(path);
    if (file == NULL) {
        return false;
    }
    file->in_use = false;
    return true;
}

static const mixtape_io_t s_io = {
    .open = fake_open,
    .read = fake_read,
    .write = fake_write,
    .seek = fake_seek,
    .rename = fake_rename,
    .close = fake_close,
    .remove = fake_remove,
};

static uint32_t fake_duration(uint32_t track_id) {
    (void)track_id;
    return 30000U;
}

static void reset_all(void) {
    memset(s_files, 0, sizeof(s_files));
    s_current = NULL;
    test_cdc_reset();
    mixtape_store_init(&s_io, fake_duration);
    cdc_protocol_init();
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

static void test_create_and_list(void) {
    reset_all();

    /* MIXTAPE-CREATE returns the new id (not "OK"). */
    test_cdc_feed_line("MIXTAPE-CREATE 1800000 Summer Mix");
    assert(capture_contains("1")); /* id returned */

    /* The store now has one mixtape. */
    assert(mixtape_count() == 1U);
    assert(mixtape_id_at(0U) == 1U);

    test_cdc_reset();
    test_cdc_feed_line("MIXTAPE-LIST");
    assert(capture_contains("1"));
    assert(capture_contains("Summer Mix"));
    assert(capture_contains("1800000"));
    assert(capture_contains("0")); /* entry_count */
}

static void test_entry_add_and_get(void) {
    reset_all();

    test_cdc_feed_line("MIXTAPE-CREATE 60000 Test");
    assert(mixtape_count() == 1U);

    test_cdc_reset();
    test_cdc_feed_line("MIXTAPE-ENTRY-ADD 1 42 0 0");
    assert(capture_contains("0")); /* entry index returned */

    test_cdc_reset();
    test_cdc_feed_line("MIXTAPE-GET 1");
    assert(capture_contains("Test"));
    assert(capture_contains("1"));  /* entry_count */
    assert(capture_contains("42")); /* track_id */

    /* The entry is in the store. */
    const mixtape_entry_t *e = mixtape_entry_get(1U, 0U);
    assert(e != NULL);
    assert(e->track_id == 42U);
    assert(e->start_ms == 0U && e->end_ms == 0U);
}

static void test_entry_trim_and_commit_persists(void) {
    reset_all();

    test_cdc_feed_line("MIXTAPE-CREATE 60000 Trim");
    test_cdc_feed_line("MIXTAPE-ENTRY-ADD 1 7 0 0");

    test_cdc_reset();
    test_cdc_feed_line("MIXTAPE-ENTRY-TRIM 1 0 15000 90000");
    assert(capture_contains("OK"));

    const mixtape_entry_t *e = mixtape_entry_get(1U, 0U);
    assert(e != NULL);
    assert(e->start_ms == 15000U);
    assert(e->end_ms == 90000U);
}

static void test_play_and_stop(void) {
    reset_all();

    test_cdc_feed_line("MIXTAPE-CREATE 60000 Play");
    test_cdc_feed_line("MIXTAPE-ENTRY-ADD 1 1 0 0");

    test_cdc_reset();
    test_cdc_feed_line("MIXTAPE-PLAY 1");
    assert(capture_contains("OK"));
    assert(test_mixtape_play_calls() == 1);
    assert(test_last_mixtape_id() == 1U);

    test_cdc_reset();
    test_cdc_feed_line("MIXTAPE-STOP");
    assert(capture_contains("OK"));
    assert(test_mixtape_stop_calls() == 1);
}

static void test_errors(void) {
    reset_all();

    test_cdc_reset();
    test_cdc_feed_line("MIXTAPE-DELETE 999");
    assert(capture_contains("ERR"));
    assert(capture_contains("not found"));

    test_cdc_reset();
    test_cdc_feed_line("MIXTAPE-PLAY 999");
    assert(capture_contains("ERR"));

    test_cdc_reset();
    test_cdc_feed_line("MIXTAPE-NOTE 999 hi");
    assert(capture_contains("ERR"));
}

int main(void) {
    test_create_and_list();
    test_entry_add_and_get();
    test_entry_trim_and_commit_persists();
    test_play_and_stop();
    test_errors();
    printf("=== cdc_mixtape PASS ===\n");
    return 0;
}
