/* Keyword-spotting decision layer.
 *
 * A classifier, not a sequence model, so CTC prefix beam search does not
 * apply: the encoder emits per-keyword logits at 12.5 Hz and this turns that
 * stream into discrete detections.
 *
 * Three things stop a keyword spotter from being unusable in a live demo, and
 * all three live here:
 *   - smoothing, so one noisy frame is not a detection
 *   - a confidence threshold, so room tone is not a detection
 *   - a refractory period, so one spoken word is not five detections
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "model_graph.h"

#define MZ_KWS_WINDOW 8      /* 12.5 Hz steps to average -- ~640 ms */
#define MZ_KWS_REFRACTORY 10 /* steps to suppress after firing -- ~800 ms */

typedef struct
{
    int16_t ring[MZ_KWS_WINDOW][MZ_VOCAB_SIZE];
    int32_t sum[MZ_VOCAB_SIZE];
    int32_t head;
    int32_t filled;
    int32_t refractory;
    int32_t last_class;
} mz_kws_t;

typedef struct
{
    int32_t index;      /* class index, or -1 when nothing fired */
    int32_t score;      /* smoothed logit of the winner */
    int32_t margin;     /* winner minus runner-up: the useful confidence */
    const char *label;  /* keyword text from the generated tokenizer */
} mz_kws_result_t;

void mz_kws_init(mz_kws_t *k);

/* Feed one 12.5 Hz logit vector. Returns true when a keyword fires. */
bool mz_kws_step(mz_kws_t *k, const int8_t *logits, mz_kws_result_t *out);

/* Current best class without the firing logic -- for a live meter. */
void mz_kws_peek(const mz_kws_t *k, mz_kws_result_t *out);
