/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host tests for the mixtape store against an in-memory fake backend.
 *
 * The fake keeps a set of "files" (path -> byte blob). The store writes to a
 * staging path then renames, so the fake implements rename by moving bytes
 * between entries and can simulate a power loss by refusing the final rename.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mixtape_store.h"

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
static bool s_fail_rename;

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

static fake_file_t *s_current;

static bool fake_read_current(void *dst, uint32_t size) {
    if (s_current == NULL || s_current->cursor + size > s_current->length) {
        return false;
    }
    memcpy(dst, s_current->bytes + s_current->cursor, size);
    s_current->cursor += size;
    return true;
}

static bool fake_write_current(const void *src, uint32_t size) {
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
    if (s_fail_rename) {
        return false;
    }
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

/* The vtable's read/write operate on the "currently open" file. We emulate a
 * single-open-per-vtable by tracking s_current on open. */
static bool fake_open_tracking(const char *path, uint8_t mode) {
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

static const mixtape_io_t s_io = {
    .open = fake_open_tracking,
    .read = fake_read_current,
    .write = fake_write_current,
    .seek = fake_seek,
    .rename = fake_rename,
    .close = fake_close,
    .remove = fake_remove,
};

static void fake_reset(void) {
    memset(s_files, 0, sizeof(s_files));
    s_current = NULL;
    s_fail_rename = false;
}

static uint32_t fake_duration(uint32_t track_id) {
    return track_id * 1000U; /* 1 second per track-id unit */
}

static void test_create_and_commit(void) {
    fake_reset();
    mixtape_store_init(&s_io, fake_duration);

    uint32_t id;
    assert(mixtape_create("Summer Mix", 30U * 60U * 1000U, &id) == AP510_MIXTAPE_OK);
    assert(id == 1U);
    assert(mixtape_create("Night Drive", 45U * 60U * 1000U, &id) == AP510_MIXTAPE_OK);
    assert(id == 2U);
    assert(mixtape_count() == 2U);

    assert(mixtape_entry_add(1U, 100U, 0U, 0U, 0U, NULL) == AP510_MIXTAPE_OK);
    assert(mixtape_entry_add(1U, 200U, 15000U, 120000U, 0U, NULL) == AP510_MIXTAPE_OK);
    assert(mixtape_set_note(1U, "For Sarah", 9U) == AP510_MIXTAPE_OK);

    /* Commit then reload into a fresh store instance. */
    assert(mixtape_store_commit() == AP510_MIXTAPE_OK);
    mixtape_store_init(&s_io, fake_duration);
    assert(mixtape_store_load());

    assert(mixtape_count() == 2U);
    const mixtape_header_t *h = mixtape_get(1U);
    assert(h != NULL);
    assert(strcmp(h->name, "Summer Mix") == 0);
    assert(h->entry_count == 2U);
    assert(h->side_duration_ms == 30U * 60U * 1000U);
    /* Track 100 = 100 s, track 200 trimmed to 105 s → 205 s total. */
    assert(h->total_duration_ms == 205000U);

    char note[AP510_MIXTAPE_NOTE_MAX];
    uint16_t len = 0U;
    assert(mixtape_get_note(1U, note, sizeof(note), &len) == AP510_MIXTAPE_OK);
    assert(len == 9U);
    assert(strncmp(note, "For Sarah", 9U) == 0);
}

static void test_side_boundary_rounding(void) {
    fake_reset();
    mixtape_store_init(&s_io, fake_duration);

    uint32_t id;
    /* Side limit 60 s. Add entries of 30 s each: 30,60,90,120,150... */
    assert(mixtape_create("Sides", 60000U, &id) == AP510_MIXTAPE_OK);
    /* fake_duration(1)=1000ms=1s per track unit; use explicit trims instead. */
    for (uint32_t i = 0U; i < 5U; i++) {
        assert(mixtape_entry_add(id, i + 1U, 0U, 30000U, 0U, NULL) == AP510_MIXTAPE_OK);
    }
    const mixtape_header_t *h = mixtape_get(id);
    assert(h != NULL);
    /* 5 × 30 s = 150 s at 60 s/side → sides at 60, 120, then 30 on side 3.
     * Rounding rule: never split an entry, so 60/60/30 → 3 sides. */
    assert(h->side_count == 3U);
    assert(h->total_duration_ms == 150000U);
}

static void test_entry_crud(void) {
    fake_reset();
    mixtape_store_init(&s_io, fake_duration);

    uint32_t id;
    assert(mixtape_create("CRUD", 0U, &id) == AP510_MIXTAPE_OK);
    uint32_t idx0, idx1, idx2;
    assert(mixtape_entry_add(id, 1U, 0U, 0U, 0U, &idx0) == AP510_MIXTAPE_OK);
    assert(mixtape_entry_add(id, 2U, 0U, 0U, 0U, &idx1) == AP510_MIXTAPE_OK);
    assert(mixtape_entry_add(id, 3U, 0U, 0U, 0U, &idx2) == AP510_MIXTAPE_OK);
    assert(idx0 == 0U && idx1 == 1U && idx2 == 2U);

    /* Move 0 -> 2. */
    assert(mixtape_entry_move(id, 0U, 2U) == AP510_MIXTAPE_OK);
    assert(mixtape_entry_get(id, 0U)->track_id == 2U);
    assert(mixtape_entry_get(id, 1U)->track_id == 3U);
    assert(mixtape_entry_get(id, 2U)->track_id == 1U);

    /* Remove index 1 (track 3). */
    assert(mixtape_entry_remove(id, 1U) == AP510_MIXTAPE_OK);
    assert(mixtape_get(id)->entry_count == 2U);
    assert(mixtape_entry_get(id, 0U)->track_id == 2U);
    assert(mixtape_entry_get(id, 1U)->track_id == 1U);

    /* Trim entry 1 (track 1) to a 10 s window. */
    assert(mixtape_entry_trim(id, 1U, 5000U, 15000U) == AP510_MIXTAPE_OK);
    const mixtape_entry_t *e = mixtape_entry_get(id, 1U);
    assert(e != NULL && e->start_ms == 5000U && e->end_ms == 15000U);

    /* Out-of-range errors. */
    assert(mixtape_entry_get(id, 5U) == NULL);
    assert(mixtape_entry_remove(id, 5U) == AP510_MIXTAPE_ERR_NOT_FOUND);
    assert(mixtape_delete(999U) == AP510_MIXTAPE_ERR_NOT_FOUND);
}

static void test_delete_shifts_offsets(void) {
    fake_reset();
    mixtape_store_init(&s_io, fake_duration);

    uint32_t id_a, id_b;
    assert(mixtape_create("A", 0U, &id_a) == AP510_MIXTAPE_OK);
    assert(mixtape_create("B", 0U, &id_b) == AP510_MIXTAPE_OK);
    for (uint32_t i = 0U; i < 3U; i++) {
        assert(mixtape_entry_add(id_a, i + 1U, 0U, 0U, 0U, NULL) == AP510_MIXTAPE_OK);
    }
    assert(mixtape_entry_add(id_b, 9U, 0U, 0U, 0U, NULL) == AP510_MIXTAPE_OK);

    /* Delete A: B's entry should move from offset 3 to offset 0. */
    assert(mixtape_delete(id_a) == AP510_MIXTAPE_OK);
    assert(mixtape_count() == 1U);
    const mixtape_header_t *hb = mixtape_get(id_b);
    assert(hb != NULL);
    assert(hb->entry_offset == 0U);
    assert(mixtape_entry_get(id_b, 0U)->track_id == 9U);
}

static void test_power_loss_keeps_previous_generation(void) {
    fake_reset();
    mixtape_store_init(&s_io, fake_duration);

    uint32_t id;
    assert(mixtape_create("Persist", 0U, &id) == AP510_MIXTAPE_OK);
    assert(mixtape_entry_add(id, 1U, 0U, 0U, 0U, NULL) == AP510_MIXTAPE_OK);
    assert(mixtape_store_commit() == AP510_MIXTAPE_OK);

    /* Mutate and commit with a forced rename failure mid-commit. */
    assert(mixtape_entry_add(id, 2U, 0U, 0U, 0U, NULL) == AP510_MIXTAPE_OK);
    s_fail_rename = true;
    assert(mixtape_store_commit() == AP510_MIXTAPE_ERR_IO);

    /* Reload: the committed generation (1 entry) must be intact. */
    mixtape_store_init(&s_io, fake_duration);
    assert(mixtape_store_load());
    const mixtape_header_t *h = mixtape_get(id);
    assert(h != NULL);
    assert(h->entry_count == 1U);
}

int main(void) {
    test_create_and_commit();
    test_side_boundary_rounding();
    test_entry_crud();
    test_delete_shifts_offsets();
    test_power_loss_keeps_previous_generation();
    printf("=== mixtape_store PASS ===\n");
    return 0;
}
