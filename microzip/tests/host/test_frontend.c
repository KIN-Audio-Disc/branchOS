/* Frontend parity: PCM in, int8 features out, against python/intref.
 *
 * This is the stage the rest of the host suite skips -- test_golden and
 * test_stream both start from features that the exporter already computed in
 * Python, so a C frontend computing something else entirely passes both. That
 * is not hypothetical: the C side ran PCEN against a model trained on
 * log-mel + CMN, every downstream kernel matched bit for bit, and the device
 * still fired keywords at background noise.
 */

#include <stdint.h>
#include <stdio.h>

#include "frontend.h"
#include "golden_frontend.h"

int main(void)
{
    printf("frontend parity vs python/intref (%d frames)\n", MZ_FE_FRAMES);

    static int16_t pcm[MZ_FE_SAMPLES];
    for (int32_t i = 0; i < MZ_FE_SAMPLES; ++i)
    {
        pcm[i] = (int16_t)mz_fe_pcm[i];
    }

    mz_frontend_t fe;
    mz_frontend_init(&fe);

    int32_t bad_frames = 0;
    int32_t bad_bins = 0;
    int32_t worst = 0;
    for (int32_t f = 0; f < MZ_FE_FRAMES; ++f)
    {
        int8_t got[MZ_MEL_BINS];
        mz_frontend_frame(&fe, &pcm[f * MZ_FRAME_HOP], got);

        int32_t bad = 0;
        for (int32_t m = 0; m < MZ_MEL_BINS; ++m)
        {
            const int32_t want = mz_fe_features[(f * MZ_MEL_BINS) + m];
            const int32_t d = got[m] > want ? got[m] - want : want - got[m];
            if (d != 0)
            {
                ++bad;
                if (d > worst)
                {
                    worst = d;
                }
            }
        }
        bad_bins += bad;
        if (bad != 0)
        {
            ++bad_frames;
            if (bad_frames <= 3)
            {
                printf("  frame %3d: %d/%d bins differ\n", f, bad, MZ_MEL_BINS);
            }
        }
    }

    /* A silent frontend is a passing frontend by accident, so check the
     * features actually carry signal before believing the comparison. */
    int32_t nonzero = 0;
    for (int32_t i = 0; i < MZ_FE_FRAMES * MZ_MEL_BINS; ++i)
    {
        if (mz_fe_features[i] != 0)
        {
            ++nonzero;
        }
    }
    const int32_t total = MZ_FE_FRAMES * MZ_MEL_BINS;
    printf("  reference features: %d/%d nonzero (%.0f%%)\n", nonzero, total,
           100.0 * (double)nonzero / (double)total);

    if (nonzero * 4 < total)
    {
        printf("FRONTEND PARITY: FAIL (reference is mostly zero -- vectors are useless)\n");
        return 1;
    }
    if (bad_bins != 0)
    {
        printf("FRONTEND PARITY: FAIL (%d frames, %d bins, worst delta %d)\n",
               bad_frames, bad_bins, worst);
        return 1;
    }
    printf("FRONTEND PARITY: PASS (0/%d bins mismatched)\n", total);
    return 0;
}
