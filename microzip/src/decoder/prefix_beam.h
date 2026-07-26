/* CTC prefix beam search, token bigram, endpointer (§7.3, §7.4).
 *
 * Host-buildable: this file pulls in no kernels, so tests/host runs it without
 * a target or a toolchain for one (§3 tests/host).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "model_graph.h"
#include "tokenizer.h"

#define MZ_MAX_PREFIX 192   /* tokens in one note before a forced endpoint */
#define MZ_MAX_BEAMS (MZ_BEAM_WIDTH)
#define MZ_LOG_ZERO (-(1 << 24))

typedef struct
{
    int16_t tokens[MZ_MAX_PREFIX];
    int16_t len;
    int32_t p_blank;    /* log-prob of the prefix ending in blank */
    int32_t p_nonblank; /* log-prob of the prefix ending in its last token */
} mz_beam_t;

typedef struct
{
    mz_beam_t beams[MZ_MAX_BEAMS];
    int32_t n_beams;
    int32_t committed;    /* tokens of beams[0] already emitted; never retracted */
    int32_t blank_run;    /* consecutive frames whose argmax was blank */
    int32_t speech_run;
    bool endpointed;
} mz_decoder_t;

void mz_decoder_init(mz_decoder_t *d);

/* One 12.5 Hz encoder step. `endpoint_logits` is the 3-class prosody head. */
void mz_decoder_step(mz_decoder_t *d, const int8_t *logits, const int8_t *endpoint_logits);

/* True once the endpointer has decided the note is finished (§7.4). */
bool mz_decoder_endpointed(const mz_decoder_t *d);

/* Best hypothesis as text, formatted per §7.5. Returns bytes written. */
int32_t mz_decoder_text(const mz_decoder_t *d, char *out, int32_t cap);

/* Newly stable tokens since the last call -- committed prefixes are never
 * retracted (§8.4). Returns bytes written. */
int32_t mz_decoder_commit(mz_decoder_t *d, char *out, int32_t cap);

/* Greedy baseline, for the §8.4 "beam beats greedy by >= 10% relative" check. */
int32_t mz_decoder_greedy(const int8_t *logits_seq, int32_t frames, char *out, int32_t cap);
