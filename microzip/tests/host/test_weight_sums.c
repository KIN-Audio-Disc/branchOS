/* Helium sum-buffer contract: the one thing the host kernels cannot check.
 *
 * Several ns-cmsis-nn kernels take a second, caller-owned int32 buffer and,
 * under ARM_MATH_MVEI, add it to the accumulator *in place of* the bias:
 *
 *   arm_convolve_s8            weight_sum_ctx->buf   bias + in_offset*sum(w)
 *   arm_depthwise_conv_s8_opt  weight_sum_ctx->buf   bias + in_offset*sum(w)
 *   arm_svdf_s8                ctx->buf              in_offset*sum(w) per row
 *
 * The generic-C and DSP paths do the exact opposite: they add `bias` and do
 * `(void)weight_sum_ctx`. The host suite builds the C path, so it computes the
 * right answer no matter what those buffers hold -- test_golden and
 * test_stream both stayed bit-exact while the target ran the encoder on
 * whatever the shared scratch arena happened to contain.
 *
 * This test is therefore not a numeric comparison but a contract check: it
 * recomputes every sum buffer from the same weights and biases the graph
 * points at, using the convention the vendored arm_convolve_weight_sum() and
 * arm_depthwise_convolve_weight_sum() implement, and requires an exact match.
 * It is the only host-side evidence that the Helium build computes the same
 * function as the C build.
 */

#include <stdint.h>
#include <stdio.h>

#include "model_graph.h"

/* Every conv/SVDF input in this graph is symmetric with zero point 0 (§9.3),
 * matching the `input_offset = 0` the executor passes. If that ever changes,
 * change it here too -- the buffers depend on it. */
#define MZ_INPUT_OFFSET 0

static int32_t g_failures;

static void check(const char *what,
                  const int32_t *got,
                  const int8_t *w,
                  int32_t taps,
                  int32_t tap_stride,
                  int32_t ch_stride,
                  const int32_t *bias,
                  int32_t channels)
{
    if (got == NULL)
    {
        printf("  %-22s FAIL (buffer is NULL -- the kernel would add garbage)\n", what);
        ++g_failures;
        return;
    }

    int32_t bad = 0, first = -1;
    for (int32_t c = 0; c < channels; ++c)
    {
        int32_t sum = 0;
        for (int32_t t = 0; t < taps; ++t)
        {
            sum += w[(c * ch_stride) + (t * tap_stride)];
        }
        const int32_t want = (bias != NULL ? bias[c] : 0) + (MZ_INPUT_OFFSET * sum);
        if (got[c] != want)
        {
            ++bad;
            if (first < 0)
            {
                first = c;
                printf("  %-22s ch %d: buffer %d, want %d (bias %d, sum(w) %d)\n", what, c, got[c],
                       want, bias != NULL ? bias[c] : 0, sum);
            }
        }
    }
    if (bad != 0)
    {
        printf("  %-22s FAIL (%d/%d channels)\n", what, bad, channels);
        ++g_failures;
    }
    else
    {
        printf("  %-22s ok (%d channels)\n", what, channels);
    }
}

int main(void)
{
    printf("Helium sum-buffer contract (%s)\n", MZ_MODEL_NAME);

    const mz_stem_t *s = &mz_stem;

    /* S0 filter is [out_ch][kh][kw][in_ch=1]: taps contiguous, channels
     * kh*kw apart. */
    check("stem/s0 conv", s->s0_weight_sums, s->s0_w, s->s0_kh * s->s0_kw, 1,
          s->s0_kh * s->s0_kw, s->s0_bias, s->s0_out_ch);

    /* S1 depthwise filter is [kh][kw][ch]: channels contiguous, taps a full
     * channel row apart. Reading it the other way round matches for a square
     * kernel and silently does not for 5x3, which is what ships here. */
    check("stem/s1 depthwise", s->s1_weight_sums, s->s1_w, s->s1_kh * s->s1_kw, s->s0_out_ch, 1,
          s->s1_bias, s->s0_out_ch);

    for (int32_t i = 0; i < MZ_NUM_BLOCKS; ++i)
    {
        const mz_block_t *b = &mz_blocks[i];
        char label[32];

        if (b->dw_kernel > 0)
        {
            snprintf(label, sizeof(label), "%s/dw", b->name);
            check(label, b->dw_weight_sums, b->dw_w, b->dw_kernel, b->d_model, 1, b->dw_bias,
                  b->d_model);
        }

        /* arm_svdf_s8's kernel sums: the feature matmul is called with
         * bias = NULL, so the buffer is the offset term alone. The int16
         * state variant takes no such context and must stay NULL. */
        snprintf(label, sizeof(label), "%s/svdf", b->name);
        if (b->state_is_s16)
        {
            if (b->svdf_kernel_sums != NULL)
            {
                printf("  %-22s FAIL (int16 state has no kernel-sum context)\n", label);
                ++g_failures;
            }
            else
            {
                printf("  %-22s ok (int16 state, no context)\n", label);
            }
        }
        else
        {
            check(label, b->svdf_kernel_sums, b->svdf_feature, b->d_model, 1, b->d_model, NULL,
                  b->units * b->rank);
        }
    }

    for (int32_t i = 0; i < MZ_NUM_DOWNSAMPLERS; ++i)
    {
        const mz_downsampler_t *d = &mz_downsamplers[i];
        char label[32];
        snprintf(label, sizeof(label), "%s/dw", d->name);
        check(label, d->dw_weight_sums, d->dw_w, d->kernel, d->in_ch, 1, d->dw_bias, d->in_ch);
    }

    printf("%s\n", g_failures ? "SUM BUFFER CONTRACT: FAIL" : "SUM BUFFER CONTRACT: PASS");
    return g_failures ? 1 : 0;
}
