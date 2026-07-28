/* The application seam: PCM ring -> frontend -> executor, in RTT-sized bursts.
 *
 * test_frontend covers PCM -> features and test_stream covers features ->
 * logits, but nothing covered the glue that joins them: src/app's ring buffer,
 * its frame/hop bookkeeping and the encoder-output ring. That is the layer the
 * bridge actually drives, and it is fed in arbitrary chunk sizes rather than
 * one tidy frame at a time.
 *
 * The reference here is the same C frontend and executor run over a flat PCM
 * array with no ring at all. Both are already pinned to python/intref by the
 * other two tests, so an app-path result that matches this reference is
 * transitively bit-exact against the reference model, and any difference is
 * the ring's doing.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "executor.h"
#include "frontend.h"
#include "golden_frontend.h"
#include "microzip_app.h"
#include "model_graph.h"

/* Long enough to wrap the ring many times over and to run the encoder well
 * past its deepest SVDF memory. */
#define REPEATS 8
#define PCM_LEN (MZ_FE_SAMPLES * REPEATS)
#define MAX_STEPS 128

static int16_t pcm[PCM_LEN];
static int8_t ref_logits[MAX_STEPS][MZ_VOCAB_SIZE];
static int8_t app_logits[MAX_STEPS][MZ_VOCAB_SIZE];

static int32_t reference_pass(void)
{
    static mz_frontend_t fe;
    static int8_t features[MZ_MEL_BINS];
    mz_encoder_out_t enc;
    int32_t steps = 0;

    mz_frontend_init(&fe);
    if (!mz_executor_init())
    {
        printf("FATAL: mz_executor_init() failed\n");
        return -1;
    }

    for (int32_t start = 0; start + MZ_FRAME_LEN <= PCM_LEN; start += MZ_FRAME_HOP)
    {
        mz_frontend_frame(&fe, &pcm[start], features);
        if (mz_executor_step(features, &enc) && steps < MAX_STEPS)
        {
            memcpy(ref_logits[steps++], enc.logits, MZ_VOCAB_SIZE);
        }
    }
    return steps;
}

/* Push the whole stream through the app in `burst` sample chunks, servicing
 * after each push exactly as mz_bridge_run() does. */
static int32_t app_pass(int32_t burst)
{
    mz_app_encoder_out_t out;
    int32_t steps = 0;

    if (!mz_app_init())
    {
        printf("FATAL: mz_app_init() failed\n");
        return -1;
    }
    mz_app_reset_stats();

    for (int32_t i = 0; i < PCM_LEN; i += burst)
    {
        const int32_t n = (PCM_LEN - i) < burst ? (PCM_LEN - i) : burst;
        mz_app_push_pcm(&pcm[i], n);
        (void)mz_app_service(NULL, 0);
        while (mz_app_take_encoder(&out))
        {
            if (steps < MAX_STEPS)
            {
                memcpy(app_logits[steps], out.logits, MZ_VOCAB_SIZE);
            }
            ++steps;
        }
    }
    return steps;
}

static int compare(const char *what, int32_t burst, int32_t ref_steps)
{
    const int32_t steps = app_pass(burst);
    const mz_app_stats_t *s = mz_app_stats();
    int32_t bad_steps = 0, bad_values = 0;

    if (steps < 0)
    {
        return 1;
    }
    const int32_t n = steps < ref_steps ? steps : ref_steps;
    for (int32_t i = 0; i < n && i < MAX_STEPS; ++i)
    {
        int32_t bad = 0;
        for (int32_t v = 0; v < MZ_VOCAB_SIZE; ++v)
        {
            bad += app_logits[i][v] != ref_logits[i][v];
        }
        bad_values += bad;
        bad_steps += (bad != 0);
    }

    const int fail = steps != ref_steps || bad_values != 0 || s->dropped_samples != 0;
    printf("  %-18s %5d-sample bursts: %d steps (want %d), %d/%d steps differ, "
           "%lu samples dropped -- %s\n",
           what, burst, steps, ref_steps, bad_steps, n, (unsigned long)s->dropped_samples,
           fail ? "FAIL" : "ok");
    return fail;
}

/* A push larger than the ring cannot be served without losing audio. What
 * matters is that the loss is counted rather than silently wrapping, because
 * `drops` is the only signal the bridge reports (§8.4: it must stay 0). */
static int overflow_is_counted(void)
{
    const int32_t burst = MZ_FRAME_LEN + 8 * MZ_FRAME_HOP; /* wider than PCM_RING */

    if (!mz_app_init())
    {
        return 1;
    }
    mz_app_reset_stats();
    for (int32_t i = 0; i + burst <= PCM_LEN; i += burst)
    {
        mz_app_push_pcm(&pcm[i], burst);
        /* deliberately no service: this is the "ASR task fell behind" case */
    }
    const uint32_t dropped = mz_app_stats()->dropped_samples;
    printf("  %-18s %5d-sample bursts with no service: %lu samples dropped -- %s\n", "overflow",
           burst, (unsigned long)dropped, dropped > 0 ? "ok (counted)" : "FAIL (silent loss)");
    return dropped > 0 ? 0 : 1;
}

int main(void)
{
    for (int32_t r = 0; r < REPEATS; ++r)
    {
        for (int32_t i = 0; i < MZ_FE_SAMPLES; ++i)
        {
            pcm[(r * MZ_FE_SAMPLES) + i] = (int16_t)mz_fe_pcm[i];
        }
    }

    printf("app path vs flat frontend+executor (%s, %d samples)\n", MZ_MODEL_NAME, PCM_LEN);
    const int32_t ref_steps = reference_pass();
    if (ref_steps <= 0)
    {
        printf("APP TESTS: FAIL (reference produced %d steps)\n", ref_steps);
        return 1;
    }

    int rc = 0;
    rc |= compare("bridge chunk", MZ_FRAME_HOP, ref_steps); /* what mz_bridge feeds */
    rc |= compare("sub-hop", 64, ref_steps);
    rc |= compare("ragged", 233, ref_steps);
    rc |= compare("multi-frame", 512, ref_steps);
    rc |= overflow_is_counted();

    printf("%s\n", rc ? "APP TESTS: FAIL" : "APP TESTS: PASS");
    return rc ? 1 : 0;
}
