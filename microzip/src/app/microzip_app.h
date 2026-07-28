/* MicroZip-SVDF public application API.
 *
 * Fully offline: no connectivity, no external storage access on the inference
 * path (§1, §8.4).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "model_graph.h"

#define MZ_APP_MAX_CLASSES MZ_VOCAB_SIZE

typedef struct
{
    uint32_t frames;        /* 10 ms hops consumed */
    uint32_t encoder_steps; /* 12.5 Hz encoder outputs */
    uint32_t endpoints;
    uint32_t dropped_samples; /* must stay 0 -- §8.4 "no dropped 10 ms hops" */
} mz_app_stats_t;

bool mz_app_init(void);

/* Call from the audio DMA completion handler. */
void mz_app_push_pcm(const int16_t *samples, int32_t count);

/* Run the pipeline over whatever audio has arrived. Writes newly stable text
 * into `emitted` (may be NULL). Returns bytes written. */
int32_t mz_app_service(char *emitted, int32_t cap);

bool mz_app_note_complete(void);
int32_t mz_app_note_text(char *out, int32_t cap);
void mz_app_begin_note(void);
const mz_app_stats_t *mz_app_stats(void);

/* Zero the counters. Must be paired with whatever resets the caller's own
 * cycle accounting: a cycle total divided by a step count that survived the
 * reset is silently meaningless. */
void mz_app_reset_stats(void);

/* Drain one buffered 12.5 Hz encoder output. Returns false when empty.
 *
 * The logits are copied, not aliased: the executor overwrites its activation
 * buffers on the next step, and several steps can complete inside one
 * mz_app_service() call. */
typedef struct
{
    int8_t logits[MZ_APP_MAX_CLASSES];
    int8_t endpoint[8];
    int32_t classes;
} mz_app_encoder_out_t;

bool mz_app_take_encoder(mz_app_encoder_out_t *out);
