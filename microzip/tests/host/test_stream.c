/* End-to-end streaming parity and soak (§2 Phase 2, §8.4).
 *
 * Runs the C executor over the same feature stream the Python reference saw
 * and compares the 12.5 Hz CTC logits and encoder output step by step. Then
 * streams for an extended period to check that no SVDF state drifts into the
 * int8/int16 rails and no hop is dropped.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "executor.h"
#include "golden_stream.h"
#include "model_graph.h"
#include "prefix_beam.h"

static mz_decoder_t dec;

static int parity(void)
{
    mz_encoder_out_t out;
    int step = 0, failures = 0;

    if (!mz_executor_init())
    {
        printf("FATAL: scratch exceeds MZ_MAX_NN_SCRATCH_BYTES\n");
        return 1;
    }

    for (int32_t f = 0; f < MZ_STREAM_FRAMES; ++f)
    {
        if (!mz_executor_step(&mz_stream_features[f * MZ_MEL_BINS], &out))
        {
            continue;
        }
        int bad_logits = 0, bad_enc = 0;
        for (int32_t v = 0; v < MZ_VOCAB_SIZE; ++v)
        {
            bad_logits += out.logits[v] != mz_stream_logits[step * MZ_VOCAB_SIZE + v];
        }
        for (int32_t v = 0; v < MZ_D_OUT; ++v)
        {
            bad_enc += out.encoder[v] != mz_stream_encoder[step * MZ_D_OUT + v];
        }
        printf("  step %d: encoder %s (%d/%d), logits %s (%d/%d)\n", step,
               bad_enc ? "FAIL" : "ok", bad_enc, MZ_D_OUT, bad_logits ? "FAIL" : "ok",
               bad_logits, MZ_VOCAB_SIZE);
        failures += (bad_logits != 0) + (bad_enc != 0);
        ++step;
    }
    if (step != MZ_STREAM_STEPS)
    {
        printf("  FAIL: produced %d steps, reference produced %d\n", step, MZ_STREAM_STEPS);
        ++failures;
    }
    return failures;
}

/* Streaming stability: feed `seconds` of audio-rate frames and watch for state
 * saturation, which is what §9.1's L_state_range loss exists to prevent. */
static int soak(int seconds)
{
    static int8_t frame[MZ_MEL_BINS];
    mz_encoder_out_t out;
    uint32_t s = 99u;
    int steps = 0;

    mz_executor_init();
    mz_decoder_init(&dec);

    for (int f = 0; f < seconds * 100; ++f)
    {
        for (int m = 0; m < MZ_MEL_BINS; ++m)
        {
            s = s * 1664525u + 1013904223u;
            frame[m] = (int8_t)((s >> 24) & 0xFF);
        }
        if (mz_executor_step(frame, &out))
        {
            mz_decoder_step(&dec, out.logits, out.endpoint);
            ++steps;
        }
    }

    /* Rail check: a state pinned at the extreme for a whole block is the
     * failure mode that only shows up on long streams. */
    int railed_blocks = 0;
    for (int32_t i = 0; i < MZ_NUM_BLOCKS; ++i)
    {
        const mz_block_t *b = &mz_blocks[i];
        const int32_t n = b->units * b->rank * b->memory;
        int railed = 0;
        for (int32_t j = 0; j < n; ++j)
        {
            const int32_t v = b->state_is_s16 ? ((const int16_t *)b->state)[j]
                                              : ((const int8_t *)b->state)[j];
            const int32_t lo = b->state_is_s16 ? -32768 : -128;
            const int32_t hi = b->state_is_s16 ? 32767 : 127;
            railed += (v <= lo || v >= hi);
        }
        if (railed * 10 > n)
        {
            printf("  %-7s %d/%d state elements at the rails\n", b->name, railed, n);
            ++railed_blocks;
        }
    }
    printf("  %d s stream -> %d encoder steps (expected %d), %d blocks railed\n", seconds, steps,
           seconds * 25 / 2, railed_blocks);
    return (steps == seconds * 25 / 2) && railed_blocks == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 20;
    printf("end-to-end parity vs python/intref (%s)\n", MZ_MODEL_NAME);
    int rc = parity();
    printf("streaming soak (§8.4)\n");
    rc |= soak(seconds);
    printf("%s\n", rc ? "STREAM TESTS: FAIL" : "STREAM TESTS: PASS");
    return rc ? 1 : 0;
}
