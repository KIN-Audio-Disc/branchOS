/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * KDP conformance fixture test.
 *
 * Replays every tests/fixtures/kdp/streams file (one .kdp per scenario)
 * through the KDP §3.3 reassembly rules (one partial frame per frame_seq;
 * a chunk whose seq differs discards the partial; render only on FINAL and
 * a trailing END_FRAME) and compares the decoded ops, byte-for-byte,
 * against the canonical dumps produced by the reference encoder + length
 * table.
 *
 * The fixture format is documented in tests/fixtures/kdp/README.md:
 * chunks are packed back-to-back and every chunk except the FINAL one
 * carries exactly KDP_FIXTURE_PAYLOAD_CAPACITY payload bytes.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kdp_fixture_dump.h"

#ifndef KDP_FIXTURES_DIR
#define KDP_FIXTURES_DIR "tests/fixtures/kdp"
#endif

#define KDP_FIXTURE_PAYLOAD_CAPACITY 240U
#define MAX_CHUNKS 16U
#define MAX_FRAME_BYTES 1536U
#define MAX_DUMP_BYTES 16384U

static const char *kScenarioNames[] = {"shapes", "text_fallback", "multi_chunk",
                                       "progressive", "extension_skip", "drop_stale"};

/* ── dump file parsing ──────────────────────────────────────────────────── */

typedef struct {
    char ops[MAX_DUMP_BYTES];
    size_t ops_length;
    int frame_bytes;
    int completed_count;
} expected_t;

static int load_expected(const char *scenario, expected_t *out) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.dump", KDP_FIXTURES_DIR, scenario);
    FILE *f = fopen(path, "r");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    memset(out, 0, sizeof(*out));
    out->frame_bytes = -1;
    char line[512];
    while (fgets(line, sizeof(line), f) != NULL) {
        if (strncmp(line, "# frame_bytes=", 14) == 0) {
            out->frame_bytes = atoi(line + 14);
        } else if (strncmp(line, "# stream ", 9) == 0) {
            if (strstr(line, "complete=1") != NULL) {
                out->completed_count++;
            }
        } else if (line[0] == ' ') {
            size_t len = strlen(line);
            if (out->ops_length + len < sizeof(out->ops)) {
                memcpy(out->ops + out->ops_length, line, len);
                out->ops_length += len;
            }
        }
    }
    fclose(f);
    return 0;
}

/* ── stream replay ──────────────────────────────────────────────────────── */

typedef struct {
    uint8_t seq;
    bool active;
    int last_completed_seq; /* -1 = none yet; rejects stale FINAL chunks */
    uint8_t partial[MAX_FRAME_BYTES];
    size_t partial_length;
    int discarded;
    int stale;
    int completed;
} reassembler_t;

static int replay_stream(const char *scenario, const expected_t *expected) {
    char path[512];
    snprintf(path, sizeof(path), "%s/streams/%s.kdp", KDP_FIXTURES_DIR, scenario);
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }

    reassembler_t rx;
    memset(&rx, 0, sizeof(rx));
    rx.last_completed_seq = -1;

    size_t file_size = 0;
    fseek(f, 0, SEEK_END);
    file_size = (size_t)ftell(f);
    rewind(f);

    uint8_t *stream = malloc(file_size);
    if (stream == NULL || fread(stream, 1, file_size, f) != file_size) {
        fclose(f);
        free(stream);
        return 1;
    }
    fclose(f);

    size_t offset = 0;
    while (offset + 2U <= file_size) {
        /* Container framing: u16 LE total chunk length (wire header +
         * payload), then the chunk bytes untouched. */
        size_t chunk_bytes = (size_t)stream[offset] | ((size_t)stream[offset + 1] << 8);
        offset += 2U;
        if (chunk_bytes < 4U || offset + chunk_bytes > file_size) {
            fprintf(stderr, "%s: chunk runs past end of stream\n", scenario);
            free(stream);
            return 1;
        }
        uint8_t seq = stream[offset];
        uint8_t index = stream[offset + 1];
        uint8_t count = stream[offset + 2];
        uint8_t flags = stream[offset + 3];
        offset += 4U;
        size_t payload = chunk_bytes - 4U;

        /* The §3.3 rule: a chunk with a different seq discards the partial.
         * Additionally, a chunk whose seq is not newer than the last
         * completed frame is stale (a late chunk of a superseded frame)
         * and must not start a new partial — it is FINAL-flagged on the
         * wire, so naively rendering it would show a torn frame. */
        if (rx.active && seq != rx.seq) {
            rx.discarded++;
            rx.active = false;
        }
        if (rx.last_completed_seq >= 0 && (int)seq <= rx.last_completed_seq) {
            rx.stale++;
            offset += payload;
            continue;
        }
        if (!rx.active) {
            rx.active = true;
            rx.seq = seq;
            rx.partial_length = 0;
        }
        if (rx.partial_length + payload > sizeof(rx.partial)) {
            fprintf(stderr, "%s: frame too large\n", scenario);
            free(stream);
            return 1;
        }
        memcpy(rx.partial + rx.partial_length, stream + offset, payload);
        rx.partial_length += payload;

        (void)index;
        (void)count;
        offset += payload;

        if ((flags & KDP_CHUNK_FLAG_FINAL) != 0U) {
            /* Render only on FINAL: the reassembled bytes must decode to
             * exactly the canonical dump. */
            char walked[MAX_DUMP_BYTES];
            size_t walked_length =
                kdp_dump_ops_only(walked, sizeof(walked), rx.partial, rx.partial_length);
            if (walked_length != expected->ops_length ||
                memcmp(walked, expected->ops, walked_length) != 0) {
                fprintf(stderr, "%s: reassembled frame decodes differently than the dump\n",
                        scenario);
                fprintf(stderr, "--- walked ---\n%.*s--- expected ---\n%.*s",
                        (int)walked_length, walked, (int)expected->ops_length, expected->ops);
                free(stream);
                return 1;
            }
            if (expected->frame_bytes != (int)rx.partial_length) {
                fprintf(stderr, "%s: reassembled %zu bytes, dump says %d\n", scenario,
                        rx.partial_length, expected->frame_bytes);
                free(stream);
                return 1;
            }
            rx.completed++;
            rx.last_completed_seq = (int)seq;
            rx.active = false;
        }
    }

    free(stream);

    if (rx.completed != expected->completed_count) {
        fprintf(stderr, "%s: expected %d completed frame(s), replayed %d\n", scenario,
                expected->completed_count, rx.completed);
        return 1;
    }
    if (strcmp(scenario, "drop_stale") == 0) {
        if (rx.discarded != 1 || rx.stale != 1) {
            fprintf(stderr,
                    "%s: expected 1 partial discard and 1 stale chunk, got %d and %d\n",
                    scenario, rx.discarded, rx.stale);
            return 1;
        }
    } else if (rx.discarded != 0 || rx.stale != 0) {
        fprintf(stderr, "%s: unexpected discarded/stale chunks (%d/%d)\n", scenario,
                rx.discarded, rx.stale);
        return 1;
    }
    return 0;
}

/* ── per-scenario check ─────────────────────────────────────────────────── */

static int check_scenario(const char *scenario) {
    expected_t expected;
    if (load_expected(scenario, &expected) != 0) {
        return 1;
    }
    if (expected.frame_bytes < 0) {
        fprintf(stderr, "%s: dump missing # frame_bytes\n", scenario);
        return 1;
    }
    if (replay_stream(scenario, &expected) != 0) {
        return 1;
    }
    return 0;
}

static int check_frame(const char *scenario, const uint8_t *frame, size_t length) {
    expected_t expected;
    if (load_expected(scenario, &expected) != 0) {
        return 1;
    }
    if (expected.frame_bytes != (int)length) {
        fprintf(stderr, "%s: decoded %zu bytes, dump says %d\n", scenario, length,
                expected.frame_bytes);
        return 1;
    }
    char walked[MAX_DUMP_BYTES];
    size_t walked_length = kdp_dump_ops_only(walked, sizeof(walked), frame, length);
    if (walked_length != expected.ops_length ||
        memcmp(walked, expected.ops, walked_length) != 0) {
        fprintf(stderr, "%s: decoded ops differ from the canonical dump\n", scenario);
        fprintf(stderr, "--- walked ---\n%.*s--- expected ---\n%.*s", (int)walked_length, walked,
                (int)expected.ops_length, expected.ops);
        return 1;
    }
    return 0;
}

int main(void) {
    /* 1. Replay every stream: reassembly must produce exactly the number
     * of completed frames the dump records (drop_stale: 1 of 2). */
    for (size_t i = 0; i < sizeof(kScenarioNames) / sizeof(kScenarioNames[0]); i++) {
        if (check_scenario(kScenarioNames[i]) != 0) {
            return 1;
        }
    }

    /* 2. Walk every raw frame with the reference length table and compare
     * against the canonical dump. The completed frame of drop_stale is the
     * extension_skip frame, so it is covered by that scenario. */
    for (size_t i = 0; i < sizeof(kScenarioNames) / sizeof(kScenarioNames[0]); i++) {
        const char *scenario = kScenarioNames[i];
        if (strcmp(scenario, "drop_stale") == 0) {
            continue;
        }
        char path[512];
        snprintf(path, sizeof(path), "%s/frames/%s.kdp", KDP_FIXTURES_DIR, scenario);
        FILE *f = fopen(path, "rb");
        if (f == NULL) {
            fprintf(stderr, "cannot open %s\n", path);
            return 1;
        }
        static uint8_t frame[MAX_FRAME_BYTES];
        size_t length = fread(frame, 1, sizeof(frame), f);
        fclose(f);
        if (length == 0 || check_frame(scenario, frame, length) != 0) {
            return 1;
        }
    }

    printf("kdp fixtures: 6 scenarios, streams + frames match canonical dumps\n");
    return 0;
}
