/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN mixtape store — RAM-backed persistence layer.
 *
 * State lives in one file-static region (no malloc). Mutations apply to the
 * in-RAM arrays immediately; mixtape_store_commit() persists everything by
 * writing staging files and atomic-renaming them over the live files
 * (dual-slot commit, generation bumps on every commit — the same crash
 * safety the catalog and bond store use).
 *
 * Entries live in one flat array. Each mixtape header owns a contiguous run:
 * [entry_offset, entry_offset + entry_count). Adding / removing an entry
 * shifts the runs of every mixtape that comes after it in the header table;
 * header.entry_offset is kept consistent on every mutation.
 *
 * Host tests drive this through a fake mixtape_io_t; the device binds a
 * FatFs-backed implementation under AP510_FIRMWARE.
 *
 * Deterministic, integer-only, freestanding C11, host-testable.
 */
#include "mixtape_store.h"

#include <stdio.h>
#include <string.h>

#include "mixtape_format.h"

#define MIXTAPE_PATH_HEADERS "/.kin/mixtape_headers.bin"
#define MIXTAPE_PATH_ENTRIES "/.kin/mixtape_entries.bin"
#define MIXTAPE_PATH_NOTES "/.kin/mixtape_notes.bin"
#define MIXTAPE_PATH_TMP_SUFFIX ".tmp"

typedef struct {
    mixtape_header_t headers[AP510_MIXTAPE_MAX];
    uint32_t header_count;
    mixtape_entry_t entries[AP510_MIXTAPE_MAX_ENTRIES];
    uint32_t entry_count;
    uint8_t notes[AP510_MIXTAPE_MAX * AP510_MIXTAPE_NOTE_MAX];
    uint32_t generation;
    uint32_t next_id;
    bool loaded;
} mixtape_state_t;

static mixtape_state_t s_state;
static const mixtape_io_t *s_io;
static mixtape_duration_fn s_duration;

/* ---- helpers ---- */

static uint32_t note_offset_for(uint32_t header_index) {
    return header_index * AP510_MIXTAPE_NOTE_MAX;
}

/* Index into s_state.headers[] for a mixtape id, or UINT32_MAX. */
static uint32_t find_header_index(uint32_t id) {
    for (uint32_t i = 0U; i < s_state.header_count; i++) {
        if (s_state.headers[i].id == id) {
            return i;
        }
    }
    return UINT32_MAX;
}

/* Shift every mixtape's entry_offset at header indices > hi by `delta`. */
static void shift_offsets_after(uint32_t hi, int32_t delta) {
    for (uint32_t i = hi + 1U; i < s_state.header_count; i++) {
        s_state.headers[i].entry_offset = (uint32_t)(
            (int64_t)s_state.headers[i].entry_offset + delta);
    }
}

static uint32_t entry_duration(const mixtape_entry_t *entry) {
    if (entry->end_ms != 0U) {
        return entry->end_ms >= entry->start_ms ? entry->end_ms - entry->start_ms : 0U;
    }
    if (s_duration != NULL) {
        const uint32_t full = s_duration(entry->track_id);
        return full >= entry->start_ms ? full - entry->start_ms : 0U;
    }
    return 0U;
}

/*
 * HEAVEN.md §3 rounding: the last entry on a side is never split; when adding
 * the next entry would exceed the side limit it starts a new side. A side
 * duration of 0 means "no limit" (one side).
 */
static void recompute_one(uint32_t hi) {
    mixtape_header_t *header = &s_state.headers[hi];
    uint64_t total = 0U;
    uint32_t sides = 1U;
    uint64_t side_used = 0U;

    if (header->entry_count == 0U) {
        header->total_duration_ms = 0U;
        header->side_count = 0U;
        return;
    }

    if (header->side_duration_ms == 0U) {
        for (uint32_t i = 0U; i < header->entry_count; i++) {
            total += entry_duration(&s_state.entries[header->entry_offset + i]);
        }
        header->total_duration_ms = (uint32_t)total;
        header->side_count = 1U;
        return;
    }

    for (uint32_t i = 0U; i < header->entry_count; i++) {
        const uint32_t dur = entry_duration(&s_state.entries[header->entry_offset + i]);
        total += dur;
        if (side_used + dur > header->side_duration_ms && side_used != 0U) {
            sides++;
            side_used = dur;
        } else {
            side_used += dur;
        }
    }
    header->total_duration_ms = (uint32_t)total;
    header->side_count = sides;
}

static const char *tmp_path(const char *path) {
    /* Paths are static; append the suffix via a static scratch buffer. */
    static char scratch[64];
    (void)snprintf(scratch, sizeof(scratch), "%s%s", path, MIXTAPE_PATH_TMP_SUFFIX);
    return scratch;
}

/* ---- lifecycle ---- */

void mixtape_store_init(const mixtape_io_t *io, mixtape_duration_fn duration) {
    memset(&s_state, 0, sizeof(s_state));
    s_io = io;
    s_duration = duration;
    s_state.next_id = 1U;
}

/* Max record_count accepted per file type (bounds check before decode). */
static uint32_t cap_limit_for(uint16_t record_bytes) {
    if (record_bytes == MIXTAPE_HEADER_BYTES) {
        return AP510_MIXTAPE_MAX;
    }
    if (record_bytes == MIXTAPE_ENTRY_BYTES) {
        return AP510_MIXTAPE_MAX_ENTRIES;
    }
    if (record_bytes == MIXTAPE_NOTE_SLOT_BYTES) {
        return AP510_MIXTAPE_MAX;
    }
    return 0U;
}

/*
 * Load one store file through the io vtable. `on_header` / `on_record` are
 * called once for the 32-byte file header and then once per record, all
 * within a single open. Returns false on any read / parse failure.
 */
static bool load_file(const char *path, uint16_t expected_record_bytes,
                      bool (*on_header)(const mixtape_file_header_t *fh, void *ctx),
                      bool (*on_record)(const uint8_t *record, uint16_t record_bytes,
                                        void *ctx),
                      void *ctx) {
    uint8_t hdr[MIXTAPE_FILE_HEADER_BYTES];
    uint8_t record[MIXTAPE_NOTE_SLOT_BYTES]; /* largest record: a note slot */
    mixtape_file_header_t fh;

    if (s_io == NULL || s_io->open == NULL || s_io->read == NULL ||
        s_io->close == NULL) {
        return false;
    }
    if (!s_io->open(path, 0U)) {
        return false;
    }
    const uint32_t cap = cap_limit_for(expected_record_bytes);
    const bool ok_header = s_io->read(hdr, sizeof(hdr)) &&
                           mixtape_decode_file_header(hdr, &fh) &&
                           fh.record_bytes == expected_record_bytes &&
                           fh.record_count <= cap &&
                           (on_header == NULL || on_header(&fh, ctx));
    if (!ok_header) {
        s_io->close();
        return false;
    }
    for (uint32_t i = 0U; i < fh.record_count; i++) {
        if (!s_io->read(record, expected_record_bytes) ||
            !on_record(record, expected_record_bytes, ctx)) {
            s_io->close();
            return false;
        }
    }
    s_io->close();
    return true;
}

/* ---- load contexts ---- */

typedef struct {
    uint32_t next_id;
} headers_ctx_t;

static bool headers_on_header(const mixtape_file_header_t *fh, void *ctx) {
    headers_ctx_t *c = (headers_ctx_t *)ctx;
    s_state.generation = fh->generation;
    s_state.next_id = fh->next_id > MIXTAPE_ID_NONE ? fh->next_id : 1U;
    c->next_id = fh->next_id;
    return true;
}

static bool headers_on_record(const uint8_t *record, uint16_t record_bytes, void *ctx) {
    (void)record_bytes;
    (void)ctx;
    mixtape_header_t *header = &s_state.headers[s_state.header_count];
    if (!mixtape_decode_header(record, header)) {
        return false;
    }
    s_state.header_count++;
    return s_state.header_count <= AP510_MIXTAPE_MAX;
}

typedef struct {
    uint32_t count;
} entries_ctx_t;

static bool entries_on_record(const uint8_t *record, uint16_t record_bytes, void *ctx) {
    (void)record_bytes;
    entries_ctx_t *c = (entries_ctx_t *)ctx;
    mixtape_entry_t *entry = &s_state.entries[s_state.entry_count];
    if (!mixtape_decode_entry(record, entry)) {
        return false;
    }
    s_state.entry_count++;
    c->count = s_state.entry_count;
    return s_state.entry_count <= AP510_MIXTAPE_MAX_ENTRIES;
}

typedef struct {
    uint32_t loaded;
} notes_ctx_t;

static bool notes_on_record(const uint8_t *record, uint16_t record_bytes, void *ctx) {
    (void)record_bytes;
    notes_ctx_t *c = (notes_ctx_t *)ctx;
    if (c->loaded >= AP510_MIXTAPE_MAX) {
        return false;
    }
    memcpy(&s_state.notes[(size_t)c->loaded * AP510_MIXTAPE_NOTE_MAX], record,
           AP510_MIXTAPE_NOTE_MAX);
    c->loaded++;
    return true;
}

bool mixtape_store_load(void) {
    if (s_io == NULL) {
        return false;
    }
    memset(&s_state.headers, 0, sizeof(s_state.headers));
    memset(&s_state.entries, 0, sizeof(s_state.entries));
    memset(&s_state.notes, 0, sizeof(s_state.notes));
    s_state.header_count = 0U;
    s_state.entry_count = 0U;

    headers_ctx_t hctx = {0U};
    entries_ctx_t ectx = {0U};
    notes_ctx_t nctx = {0U};
    if (!load_file(MIXTAPE_PATH_HEADERS, MIXTAPE_HEADER_BYTES, headers_on_header,
                   headers_on_record, &hctx)) {
        return false;
    }
    if (!load_file(MIXTAPE_PATH_ENTRIES, MIXTAPE_ENTRY_BYTES, NULL, entries_on_record,
                   &ectx)) {
        return false;
    }
    if (!load_file(MIXTAPE_PATH_NOTES, MIXTAPE_NOTE_SLOT_BYTES, NULL, notes_on_record,
                   &nctx)) {
        return false;
    }
    s_state.loaded = true;
    return true;
}

/* Encode all records for one file through the scratch writer. */
static bool write_records(void (*encode_record)(const void *record, uint8_t *out),
                          const void *records, uint32_t stride, uint32_t count,
                          uint16_t record_bytes) {
    uint8_t buf[MIXTAPE_NOTE_SLOT_BYTES]; /* largest record: a note slot */
    const uint8_t *src = (const uint8_t *)records;
    for (uint32_t i = 0U; i < count; i++) {
        encode_record(src + (size_t)i * stride, buf);
        if (!s_io->write(buf, record_bytes)) {
            return false;
        }
    }
    return true;
}

/*
 * Write one store file: encode header + records into a stack scratch buffer,
 * write to the staging path, then rename over the live path. Generation lives
 * in the file header. Bounded by the compile-time maxima.
 */
static bool write_file(const char *path, uint16_t record_bytes, uint32_t count,
                       void (*encode_record)(const void *record, uint8_t *out),
                       const void *records, uint32_t records_stride) {
    uint8_t hdr[MIXTAPE_FILE_HEADER_BYTES];
    mixtape_file_header_t fh;

    if (s_io == NULL || s_io->open == NULL || s_io->write == NULL ||
        s_io->rename == NULL || s_io->close == NULL) {
        return false;
    }

    fh.version = MIXTAPE_FORMAT_VERSION;
    fh.record_bytes = record_bytes;
    fh.record_count = count;
    fh.generation = s_state.generation;
    fh.next_id = s_state.next_id;
    mixtape_encode_file_header(&fh, hdr);

    const char *staging = tmp_path(path);
    if (!s_io->open(staging, 1U)) {
        return false;
    }
    const bool ok =
        s_io->write(hdr, sizeof(hdr)) &&
        write_records(encode_record, records, records_stride, count, record_bytes) &&
        s_io->close() &&
        s_io->rename(staging, path);
    if (!ok) {
        /* Best-effort cleanup; ignore failure. */
        if (s_io->remove != NULL) {
            (void)s_io->remove(staging);
        }
    }
    return ok;
}

static void encode_header_record(const void *record, uint8_t *out) {
    mixtape_encode_header((const mixtape_header_t *)record, out);
}

static void encode_entry_record(const void *record, uint8_t *out) {
    mixtape_encode_entry((const mixtape_entry_t *)record, out);
}

static void encode_note_record(const void *record, uint8_t *out) {
    memcpy(out, record, AP510_MIXTAPE_NOTE_MAX);
}

ap510_mixtape_status_t mixtape_store_commit(void) {
    s_state.generation++;

    if (!write_file(MIXTAPE_PATH_HEADERS, MIXTAPE_HEADER_BYTES, s_state.header_count,
                    encode_header_record, s_state.headers, sizeof(mixtape_header_t))) {
        return AP510_MIXTAPE_ERR_IO;
    }
    if (!write_file(MIXTAPE_PATH_ENTRIES, MIXTAPE_ENTRY_BYTES, s_state.entry_count,
                    encode_entry_record, s_state.entries, sizeof(mixtape_entry_t))) {
        return AP510_MIXTAPE_ERR_IO;
    }
    if (!write_file(MIXTAPE_PATH_NOTES, MIXTAPE_NOTE_SLOT_BYTES, AP510_MIXTAPE_MAX,
                    encode_note_record, s_state.notes, AP510_MIXTAPE_NOTE_MAX)) {
        return AP510_MIXTAPE_ERR_IO;
    }
    return AP510_MIXTAPE_OK;
}

/* ---- mutation API ---- */

ap510_mixtape_status_t mixtape_create(const char *name, uint32_t side_duration_ms,
                                      uint32_t *id_out) {
    if (name == NULL || id_out == NULL) {
        return AP510_MIXTAPE_ERR_ARG;
    }
    if (s_state.header_count >= AP510_MIXTAPE_MAX) {
        return AP510_MIXTAPE_ERR_FULL;
    }
    mixtape_header_t *header = &s_state.headers[s_state.header_count];
    memset(header, 0, sizeof(*header));
    header->id = s_state.next_id++;
    header->side_duration_ms = side_duration_ms;
    header->entry_offset = s_state.entry_count;
    snprintf(header->name, sizeof(header->name), "%s", name);
    s_state.header_count++;
    recompute_one(s_state.header_count - 1U);
    *id_out = header->id;
    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_delete(uint32_t id) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    mixtape_header_t *header = &s_state.headers[hi];
    const uint32_t run = header->entry_count;

    /* Remove this mixtape's entries from the flat array. */
    memmove(&s_state.entries[header->entry_offset],
            &s_state.entries[header->entry_offset + run],
            (s_state.entry_count - header->entry_offset - run) * sizeof(mixtape_entry_t));
    s_state.entry_count -= run;

    /* Drop the header and shift all following headers down. */
    memmove(&s_state.headers[hi], &s_state.headers[hi + 1U],
            (s_state.header_count - hi - 1U) * sizeof(mixtape_header_t));
    s_state.header_count--;

    /* Entry offsets of every remaining mixtape after hi shrank by `run`. */
    for (uint32_t i = hi; i < s_state.header_count; i++) {
        s_state.headers[i].entry_offset =
            (uint32_t)((int64_t)s_state.headers[i].entry_offset - run);
    }

    /* Notes slots are keyed by header index; shift them down too. */
    memmove(&s_state.notes[note_offset_for(hi)],
            &s_state.notes[note_offset_for(hi + 1U)],
            (s_state.header_count - hi) * AP510_MIXTAPE_NOTE_MAX);

    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_rename(uint32_t id, const char *name) {
    if (name == NULL) {
        return AP510_MIXTAPE_ERR_ARG;
    }
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    snprintf(s_state.headers[hi].name, sizeof(s_state.headers[hi].name), "%s", name);
    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_set_side_duration(uint32_t id, uint32_t side_duration_ms) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    s_state.headers[hi].side_duration_ms = side_duration_ms;
    recompute_one(hi);
    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_set_transition(uint32_t id, uint8_t mode) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    s_state.headers[hi].flags &= (uint16_t)~(0x000CU);
    s_state.headers[hi].flags |= (uint16_t)(((uint16_t)mode & 0x3U) << 2U);
    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_set_note(uint32_t id, const char *text, uint16_t len) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    if (text == NULL || len > AP510_MIXTAPE_NOTE_MAX) {
        return AP510_MIXTAPE_ERR_ARG;
    }
    uint8_t *slot = &s_state.notes[note_offset_for(hi)];
    memset(slot, 0, AP510_MIXTAPE_NOTE_MAX);
    memcpy(slot, text, len);
    s_state.headers[hi].note_offset = note_offset_for(hi);
    s_state.headers[hi].note_length = len;
    if (len > 0U) {
        s_state.headers[hi].flags |= AP510_MIXTAPE_FLAG_HAS_NOTE;
    } else {
        s_state.headers[hi].flags &= (uint16_t)~AP510_MIXTAPE_FLAG_HAS_NOTE;
    }
    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_get_note(uint32_t id, char *buf, uint16_t cap,
                                        uint16_t *len_out) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    const uint16_t len = s_state.headers[hi].note_length;
    if (buf == NULL || cap < len) {
        return AP510_MIXTAPE_ERR_ARG;
    }
    memcpy(buf, &s_state.notes[note_offset_for(hi)], len);
    if (len_out != NULL) {
        *len_out = len;
    }
    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_entry_add(uint32_t id, uint32_t track_id,
                                         uint32_t start_ms, uint32_t end_ms,
                                         uint32_t flags, uint32_t *index_out) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    if (s_state.entry_count >= AP510_MIXTAPE_MAX_ENTRIES) {
        return AP510_MIXTAPE_ERR_FULL;
    }
    mixtape_header_t *header = &s_state.headers[hi];
    const uint32_t insert_at = header->entry_offset + header->entry_count;

    memmove(&s_state.entries[insert_at + 1U], &s_state.entries[insert_at],
            (s_state.entry_count - insert_at) * sizeof(mixtape_entry_t));
    mixtape_entry_t *entry = &s_state.entries[insert_at];
    entry->track_id = track_id;
    entry->start_ms = start_ms;
    entry->end_ms = end_ms;
    entry->flags = flags;
    s_state.entry_count++;
    header->entry_count++;
    shift_offsets_after(hi, 1);
    recompute_one(hi);
    if (index_out != NULL) {
        *index_out = header->entry_count - 1U;
    }
    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_entry_remove(uint32_t id, uint32_t index) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    mixtape_header_t *header = &s_state.headers[hi];
    if (index >= header->entry_count) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    const uint32_t pos = header->entry_offset + index;
    memmove(&s_state.entries[pos], &s_state.entries[pos + 1U],
            (s_state.entry_count - pos - 1U) * sizeof(mixtape_entry_t));
    s_state.entry_count--;
    header->entry_count--;
    shift_offsets_after(hi, -1);
    recompute_one(hi);
    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_entry_move(uint32_t id, uint32_t from, uint32_t to) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    mixtape_header_t *header = &s_state.headers[hi];
    if (from >= header->entry_count || to >= header->entry_count) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    if (from == to) {
        return AP510_MIXTAPE_OK;
    }
    mixtape_entry_t tmp = s_state.entries[header->entry_offset + from];
    if (from < to) {
        memmove(&s_state.entries[header->entry_offset + from],
                &s_state.entries[header->entry_offset + from + 1U],
                (to - from) * sizeof(mixtape_entry_t));
    } else {
        memmove(&s_state.entries[header->entry_offset + to + 1U],
                &s_state.entries[header->entry_offset + to],
                (from - to) * sizeof(mixtape_entry_t));
    }
    s_state.entries[header->entry_offset + to] = tmp;
    recompute_one(hi);
    return AP510_MIXTAPE_OK;
}

ap510_mixtape_status_t mixtape_entry_trim(uint32_t id, uint32_t index,
                                          uint32_t start_ms, uint32_t end_ms) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    mixtape_header_t *header = &s_state.headers[hi];
    if (index >= header->entry_count) {
        return AP510_MIXTAPE_ERR_NOT_FOUND;
    }
    mixtape_entry_t *entry = &s_state.entries[header->entry_offset + index];
    entry->start_ms = start_ms;
    entry->end_ms = end_ms;
    recompute_one(hi);
    return AP510_MIXTAPE_OK;
}

/* ---- read API ---- */

const mixtape_header_t *mixtape_get(uint32_t id) {
    const uint32_t hi = find_header_index(id);
    return hi == UINT32_MAX ? NULL : &s_state.headers[hi];
}

const mixtape_entry_t *mixtape_entry_get(uint32_t id, uint32_t index) {
    const mixtape_header_t *header = mixtape_get(id);
    if (header == NULL || index >= header->entry_count) {
        return NULL;
    }
    return &s_state.entries[header->entry_offset + index];
}

uint32_t mixtape_count(void) {
    return s_state.header_count;
}

uint32_t mixtape_id_at(uint32_t index) {
    if (index >= s_state.header_count) {
        return 0U;
    }
    return s_state.headers[index].id;
}

uint32_t mixtape_next_id(void) {
    return s_state.next_id;
}

void mixtape_recompute_durations(uint32_t id) {
    const uint32_t hi = find_header_index(id);
    if (hi != UINT32_MAX) {
        recompute_one(hi);
    }
}

uint32_t mixtape_entry_duration_ms(uint32_t id, uint32_t index) {
    const uint32_t hi = find_header_index(id);
    if (hi == UINT32_MAX) {
        return 0U;
    }
    const mixtape_header_t *header = &s_state.headers[hi];
    if (index >= header->entry_count) {
        return 0U;
    }
    return entry_duration(&s_state.entries[header->entry_offset + index]);
}
