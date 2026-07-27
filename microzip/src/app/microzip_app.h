/* MicroZip-SVDF public application API.
 *
 * Fully offline: no connectivity, no external storage access on the inference
 * path (§1, §8.4).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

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
