/* CTC prefix beam search (§7.3).
 *
 * Integer log domain throughout, Q8 (256 = 1.0 nat). No softmax: the top-k
 * logits are turned into log-probabilities with a calibrated LUT and a
 * normalizer computed over the retained set plus blank (§7.2).
 */

#include "prefix_beam.h"

#include <string.h>

/* Fallback for builds against a tokenizer.h that predates MZ_TOKEN_HES. */
#ifndef MZ_TOKEN_HES
#define MZ_TOKEN_HES (-1)
#endif

#define Q 256 /* log-domain fixed point: 1.0 nat == 256 */

/* log(1 + exp(-x)) for x >= 0, Q8, 32 entries covering [0, 8) nats. */
static const int16_t log1p_exp_lut[33] = {177, 154, 133, 114, 98,  83, 70, 59, 50, 42, 35,
                                          29,  24,  20,  17,  14,  11, 9,  8,  6,  5,  4,
                                          3,   3,   2,   2,   1,   1,  1,  1,  0,  0,  0};

static int32_t log_add(int32_t a, int32_t b)
{
    if (a <= MZ_LOG_ZERO)
    {
        return b;
    }
    if (b <= MZ_LOG_ZERO)
    {
        return a;
    }
    const int32_t hi = a > b ? a : b;
    const int32_t lo = a > b ? b : a;
    const int32_t d = hi - lo; /* Q8 nats */
    const int32_t idx = d >> 6;
    if (idx >= 32)
    {
        return hi;
    }
    return hi + log1p_exp_lut[idx];
}

/* Bigram score for `next` given `prev`, Q8. Backoff when unseen (§7.3). */
static int32_t bigram(int32_t prev, int32_t next)
{
    if (prev < 0)
    {
        return 0;
    }
    const int32_t base = prev * MZ_BIGRAM_SUCCESSORS;
    for (int32_t i = 0; i < MZ_BIGRAM_SUCCESSORS; ++i)
    {
        if (mz_bigram_index[base + i] == next)
        {
            return mz_bigram_score[base + i];
        }
    }
    return MZ_BIGRAM_BACKOFF;
}

/* Top-k selection over the logits, plus the blank, without sorting the whole
 * vocabulary. */
static int32_t top_k(const int8_t *logits, int32_t k, int16_t *idx_out)
{
    int32_t n = 0;
    for (int32_t v = 0; v < MZ_VOCAB_SIZE; ++v)
    {
        if (v == MZ_TOKEN_BLANK)
        {
            continue;
        }
        if (n < k)
        {
            idx_out[n++] = (int16_t)v;
        }
        else
        {
            int32_t worst = 0;
            for (int32_t i = 1; i < n; ++i)
            {
                if (logits[idx_out[i]] < logits[idx_out[worst]])
                {
                    worst = i;
                }
            }
            if (logits[v] > logits[idx_out[worst]])
            {
                idx_out[worst] = (int16_t)v;
            }
        }
    }
    return n;
}

/* Calibrated integer log-probability: log p(v) ~ (logit_v - max) * scale
 * minus a normalizer over the retained set. */
static void log_probs(const int8_t *logits, const int16_t *idx, int32_t n, int32_t *lp,
                      int32_t *lp_blank)
{
    int32_t max = logits[MZ_TOKEN_BLANK];
    for (int32_t i = 0; i < n; ++i)
    {
        if (logits[idx[i]] > max)
        {
            max = logits[idx[i]];
        }
    }
    /* The int8 logit scale is folded in here: 1 LSB ~ 1/16 nat. */
    int32_t norm = ((int32_t)logits[MZ_TOKEN_BLANK] - max) * (Q / 16);
    for (int32_t i = 0; i < n; ++i)
    {
        lp[i] = ((int32_t)logits[idx[i]] - max) * (Q / 16);
        norm = log_add(norm, lp[i]);
    }
    *lp_blank = ((int32_t)logits[MZ_TOKEN_BLANK] - max) * (Q / 16) - norm;
    for (int32_t i = 0; i < n; ++i)
    {
        lp[i] -= norm;
    }
}

/* ------------------------------------------------------------- beam set -- */

/* Candidates: each surviving beam can extend by blank (same prefix) or by any
 * of the top-k tokens. Sized statically, no allocation (§0 rule 2). */
#define MZ_MAX_CANDIDATES (MZ_MAX_BEAMS * (MZ_TOP_TOKENS + 1))

static mz_beam_t cand[MZ_MAX_CANDIDATES];
static int32_t n_cand;

static int32_t score(const mz_beam_t *b) { return log_add(b->p_blank, b->p_nonblank); }

static bool same_prefix(const mz_beam_t *a, const mz_beam_t *b)
{
    return a->len == b->len && memcmp(a->tokens, b->tokens, (size_t)a->len * sizeof(int16_t)) == 0;
}

static mz_beam_t *find_or_add(const mz_beam_t *proto)
{
    for (int32_t i = 0; i < n_cand; ++i)
    {
        if (same_prefix(&cand[i], proto))
        {
            return &cand[i];
        }
    }
    if (n_cand >= MZ_MAX_CANDIDATES)
    {
        return NULL;
    }
    mz_beam_t *b = &cand[n_cand++];
    memcpy(b->tokens, proto->tokens, (size_t)proto->len * sizeof(int16_t));
    b->len = proto->len;
    b->p_blank = MZ_LOG_ZERO;
    b->p_nonblank = MZ_LOG_ZERO;
    return b;
}

void mz_decoder_init(mz_decoder_t *d)
{
    memset(d, 0, sizeof(*d));
    d->n_beams = 1;
    d->beams[0].len = 0;
    d->beams[0].p_blank = 0;
    d->beams[0].p_nonblank = MZ_LOG_ZERO;
}

void mz_decoder_step(mz_decoder_t *d, const int8_t *logits, const int8_t *endpoint_logits)
{
    int16_t idx[MZ_TOP_TOKENS];
    int32_t lp[MZ_TOP_TOKENS];
    int32_t lp_blank;

    const int32_t n = top_k(logits, MZ_TOP_TOKENS, idx);
    log_probs(logits, idx, n, lp, &lp_blank);

    n_cand = 0;
    for (int32_t bi = 0; bi < d->n_beams; ++bi)
    {
        const mz_beam_t *src = &d->beams[bi];
        const int32_t last = src->len > 0 ? src->tokens[src->len - 1] : -1;

        /* Blank extension keeps the prefix. */
        mz_beam_t *same = find_or_add(src);
        if (same != NULL)
        {
            same->p_blank = log_add(same->p_blank, log_add(src->p_blank, src->p_nonblank) + lp_blank);
        }

        for (int32_t t = 0; t < n; ++t)
        {
            const int32_t tok = idx[t];
            const int32_t p = lp[t];

            if (tok == last)
            {
                /* Repeat without an intervening blank collapses onto itself. */
                if (same != NULL)
                {
                    same->p_nonblank = log_add(same->p_nonblank, src->p_nonblank + p);
                }
                /* ... and extends only from the blank-terminated path. */
                mz_beam_t proto = *src;
                if (proto.len < MZ_MAX_PREFIX)
                {
                    proto.tokens[proto.len++] = (int16_t)tok;
                    mz_beam_t *ext = find_or_add(&proto);
                    if (ext != NULL)
                    {
                        ext->p_nonblank =
                            log_add(ext->p_nonblank, src->p_blank + p + bigram(last, tok));
                    }
                }
            }
            else
            {
                mz_beam_t proto = *src;
                if (proto.len < MZ_MAX_PREFIX)
                {
                    proto.tokens[proto.len++] = (int16_t)tok;
                    mz_beam_t *ext = find_or_add(&proto);
                    if (ext != NULL)
                    {
                        ext->p_nonblank = log_add(
                            ext->p_nonblank,
                            log_add(src->p_blank, src->p_nonblank) + p + bigram(last, tok));
                    }
                }
            }
        }
    }

    /* Keep the best MZ_BEAM_WIDTH by total probability. */
    int32_t keep = n_cand < MZ_BEAM_WIDTH ? n_cand : MZ_BEAM_WIDTH;
    for (int32_t i = 0; i < keep; ++i)
    {
        int32_t best = i;
        for (int32_t j = i + 1; j < n_cand; ++j)
        {
            if (score(&cand[j]) > score(&cand[best]))
            {
                best = j;
            }
        }
        const mz_beam_t tmp = cand[i];
        cand[i] = cand[best];
        cand[best] = tmp;
        d->beams[i] = cand[i];
    }
    d->n_beams = keep > 0 ? keep : 1;

    /* Endpointing: prosody head + CTC blank history (§7.4). Energy VAD is
     * combined by the caller, which owns the audio. */
    int32_t argmax = 0;
    for (int32_t v = 1; v < MZ_VOCAB_SIZE; ++v)
    {
        if (logits[v] > logits[argmax])
        {
            argmax = v;
        }
    }
    if (argmax == MZ_TOKEN_BLANK)
    {
        d->blank_run++;
    }
    else
    {
        d->blank_run = 0;
        d->speech_run++;
    }
    /* 12.5 Hz: 1.2 s final endpoint == 15 frames. */
    const bool prosody_end =
        endpoint_logits != NULL && endpoint_logits[2] > endpoint_logits[0] &&
        endpoint_logits[2] > endpoint_logits[1];
    if ((d->blank_run >= 15 && d->speech_run > 0) || (prosody_end && d->blank_run >= 9))
    {
        d->endpointed = true;
    }
}

bool mz_decoder_endpointed(const mz_decoder_t *d) { return d->endpointed; }

/* ------------------------------------------------------------ formatting -- */

static bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

static int32_t render(const int16_t *tokens, int32_t len, char *out, int32_t cap, bool finalize)
{
    int32_t w = 0;
    bool capitalize = true;
    for (int32_t i = 0; i < len && w < cap - 2; ++i)
    {
        const int32_t t = tokens[i];
        if (t == MZ_TOKEN_BLANK || t == MZ_TOKEN_BON || t == MZ_TOKEN_EON || t == MZ_TOKEN_HES)
        {
            continue;
        }
        const char *s = mz_token_text(t);
        bool continuation = (s[0] == '#' && s[1] == '#');
        if (continuation)
        {
            s += 2;
        }
        /* Apostrophe pieces join without a space (§7.5). */
        if (!continuation && s[0] != '\'' && w > 0 && out[w - 1] != ' ')
        {
            out[w++] = ' ';
        }
        for (const char *p = s; *p != '\0' && w < cap - 2; ++p)
        {
            char c = *p;
            if (capitalize && is_alpha(c))
            {
                c = (char)(c - 'a' + 'A');
                capitalize = false;
            }
            /* Normalize repeated spaces. */
            if (c == ' ' && (w == 0 || out[w - 1] == ' '))
            {
                continue;
            }
            out[w++] = c;
        }
    }
    if (finalize && w > 0 && w < cap - 1 && out[w - 1] != '.')
    {
        out[w++] = '.';
    }
    out[w] = '\0';
    return w;
}

int32_t mz_decoder_text(const mz_decoder_t *d, char *out, int32_t cap)
{
    return render(d->beams[0].tokens, d->beams[0].len, out, cap, d->endpointed);
}

int32_t mz_decoder_commit(mz_decoder_t *d, char *out, int32_t cap)
{
    /* A token is stable once every surviving beam agrees on it. */
    int32_t stable = d->beams[0].len;
    for (int32_t b = 1; b < d->n_beams; ++b)
    {
        int32_t i = 0;
        while (i < stable && i < d->beams[b].len && d->beams[b].tokens[i] == d->beams[0].tokens[i])
        {
            ++i;
        }
        stable = i;
    }
    if (stable <= d->committed)
    {
        out[0] = '\0';
        return 0;
    }
    const int32_t w = render(&d->beams[0].tokens[d->committed], stable - d->committed, out, cap,
                             false);
    d->committed = stable;
    return w;
}

int32_t mz_decoder_greedy(const int8_t *logits_seq, int32_t frames, char *out, int32_t cap)
{
    static int16_t tokens[MZ_MAX_PREFIX];
    int32_t len = 0, prev = -1;
    for (int32_t f = 0; f < frames && len < MZ_MAX_PREFIX; ++f)
    {
        const int8_t *l = &logits_seq[f * MZ_VOCAB_SIZE];
        int32_t argmax = 0;
        for (int32_t v = 1; v < MZ_VOCAB_SIZE; ++v)
        {
            if (l[v] > l[argmax])
            {
                argmax = v;
            }
        }
        if (argmax != MZ_TOKEN_BLANK && argmax != MZ_TOKEN_HES && argmax != prev)
        {
            tokens[len++] = (int16_t)argmax;
        }
        prev = argmax;
    }
    return render(tokens, len, out, cap, true);
}
