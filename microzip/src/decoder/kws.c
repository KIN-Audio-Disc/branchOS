/* Keyword-spotting decision layer. See kws.h for why each piece exists. */

#include "kws.h"

#include <string.h>

#include "tokenizer.h"

/* The last class is silence (see tokenizer KWS_WORDS); it must never fire. */
#define SILENCE_INDEX (MZ_VOCAB_SIZE - 1)

/* Minimum smoothed score, and margin over the runner-up, before a keyword is
 * accepted. In int8 logit units, averaged over the window. Swept against the
 * trained integer model over 393 held-out keyword clips -- see
 * reports/kws_training.md; these are not picked by feel.
 *
 * (12, 4) sits at 84.0% correct / 3.1% wrong-word / 13.0% missed. Raising the
 * score floor past 16 collapses the hit rate; the margin is what trades
 * wrong-word firings against misses. The score floor, not the margin, is what
 * keeps room tone quiet, so it carries the conservative end of the trade. */
#define MZ_KWS_MIN_MARGIN 4
#define MZ_KWS_MIN_SCORE 12

void mz_kws_init(mz_kws_t *k)
{
    memset(k, 0, sizeof(*k));
    k->last_class = -1;
}

static void best_two(const int32_t *sum, int32_t n, int32_t *best, int32_t *second)
{
    int32_t b = 0;
    int32_t s = -1;
    for (int32_t i = 1; i < n; ++i)
    {
        if (sum[i] > sum[b])
        {
            s = b;
            b = i;
        }
        else if (s < 0 || sum[i] > sum[s])
        {
            s = i;
        }
    }
    *best = b;
    *second = s < 0 ? b : s;
}

void mz_kws_peek(const mz_kws_t *k, mz_kws_result_t *out)
{
    int32_t best, second;
    best_two(k->sum, MZ_VOCAB_SIZE, &best, &second);
    const int32_t n = k->filled > 0 ? k->filled : 1;
    out->index = best;
    out->score = k->sum[best] / n;
    out->margin = (k->sum[best] - k->sum[second]) / n;
    out->label = mz_token_text(best);
}

bool mz_kws_step(mz_kws_t *k, const int8_t *logits, mz_kws_result_t *out)
{
    /* Sliding window: subtract the slot being overwritten, add the new frame.
     * O(classes) per step regardless of window length. */
    for (int32_t v = 0; v < MZ_VOCAB_SIZE; ++v)
    {
        k->sum[v] -= k->ring[k->head][v];
        k->ring[k->head][v] = logits[v];
        k->sum[v] += logits[v];
    }
    k->head = (k->head + 1) % MZ_KWS_WINDOW;
    if (k->filled < MZ_KWS_WINDOW)
    {
        ++k->filled;
    }

    out->index = -1;
    out->label = "";
    out->score = 0;
    out->margin = 0;

    if (k->refractory > 0)
    {
        --k->refractory;
        return false;
    }
    if (k->filled < MZ_KWS_WINDOW)
    {
        return false; /* not enough context yet */
    }

    mz_kws_result_t peek;
    mz_kws_peek(k, &peek);

    if (peek.index == SILENCE_INDEX)
    {
        k->last_class = SILENCE_INDEX;
        return false;
    }
    if (peek.score < MZ_KWS_MIN_SCORE || peek.margin < MZ_KWS_MIN_MARGIN)
    {
        return false;
    }

    *out = peek;
    k->last_class = peek.index;
    k->refractory = MZ_KWS_REFRACTORY;
    return true;
}
