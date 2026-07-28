/* MicroZip-SVDF v1.1 -- static executor.
 *
 * Every arm_* call below was checked against
 * modules/ns-cmsis-nn/Include/arm_nnfunctions.h (§0 rule 1). In particular the
 * Ambiq wrappers take two contexts (§4.1) and arm_svdf_s8 takes three (§4.2).
 *
 * Layer order matches python/intref/model.py call for call, so a bit-exactness
 * failure localizes to a single kernel.
 */

#include "executor.h"

#include <stdalign.h>
#include <string.h>

#include "arm_nnfunctions.h"
#include "arm_nn_types.h"
#include "model_dims.h"
#include "model_weights.h"

#if !defined(NS_CMSIS_NN)
#error "MicroZip-SVDF requires Ambiq ns-cmsis-nn / heliaCORE"
#endif
#if NS_CMSIS_NN_VERSION < 7026000
#error "ns-cmsis-nn revision older than the validated pin (7.26.0)"
#endif

/* ------------------------------------------------------------- buffers -- */

alignas(16) static int8_t activation_a[MZ_ACT_BYTES];
alignas(16) static int8_t activation_b[MZ_ACT_BYTES];
alignas(16) static int8_t activation_c[MZ_ACT_BYTES];
alignas(16) static uint8_t nn_scratch[MZ_MAX_NN_SCRATCH_BYTES];
alignas(16) static int32_t svdf_buf_a[MZ_D_MODEL_MAX * 2];
alignas(16) static int32_t svdf_buf_b[MZ_D_MODEL_MAX];
alignas(16) static int8_t ctc_logits[MZ_VOCAB_SIZE];
alignas(16) static int8_t endpoint_logits[MZ_ENDPOINT_CLASSES];

static int32_t g_max_scratch;
static uint32_t g_frame_idx;
static uint8_t g_ds_phase[MZ_NUM_DOWNSAMPLERS];

/* Depthwise/pointwise scratch reused across layers -- mutually exclusive, so
 * sized by the maximum rather than the sum (§8.2). */

int32_t mz_executor_max_scratch(void) { return g_max_scratch; }

/* --------------------------------------------------------------- utils -- */

static void ring_push(int8_t *ring, int32_t depth, int32_t width, const int8_t *v)
{
    memmove(ring, ring + width, (size_t)((depth - 1) * width));
    memcpy(ring + (depth - 1) * width, v, (size_t)width);
}

static cmsis_nn_dims dims(int32_t n, int32_t h, int32_t w, int32_t c)
{
    cmsis_nn_dims d = {n, h, w, c};
    return d;
}

static void track(int32_t bytes)
{
    if (bytes > g_max_scratch)
    {
        g_max_scratch = bytes;
    }
}

/* ------------------------------------------------------------- kernels -- */

/* Causal depthwise 1-D: input is a [k, C] history, output one [C] step.
 * Expressed as a 2-D depthwise with H=1, W=k, VALID padding -- the history
 * buffer supplies the causal left context. */
static void dw1d(const int8_t *hist,
                 const int8_t *w,
                 const int32_t *bias,
                 const int32_t *mult,
                 const int32_t *shift,
                 const int32_t *weight_sums,
                 int32_t k,
                 int32_t ch,
                 int8_t *out)
{
    cmsis_nn_dw_conv_params p = {0};
    p.input_offset = 0;
    p.output_offset = 0;
    p.ch_mult = 1;
    p.stride.w = 1;
    p.stride.h = 1;
    p.dilation.w = 1;
    p.dilation.h = 1;
    p.activation.min = -128;
    p.activation.max = 127;

    cmsis_nn_per_channel_quant_params q;
    q.multiplier = (int32_t *)mult; /* NVM, read-only to the kernel */
    q.shift = (int32_t *)shift;

    const cmsis_nn_dims in_dims = dims(1, 1, k, ch);
    const cmsis_nn_dims filt_dims = dims(1, 1, k, ch);
    const cmsis_nn_dims bias_dims = dims(1, 1, 1, ch);
    const cmsis_nn_dims out_dims = dims(1, 1, 1, ch);

    const int32_t need =
        arm_depthwise_conv_wrapper_s8_get_buffer_size(&p, &in_dims, &filt_dims, &out_dims);
    track(need);

    cmsis_nn_context ctx = {nn_scratch, need};
    /* §4.1: precomputed offline, holding bias + input_offset * sum(w). On
     * Helium arm_depthwise_conv_s8_opt adds this buffer and ignores `bias`
     * entirely; the C path does the reverse. Substituting scratch here loses
     * the bias on target and nowhere else -- mz_executor_init() rejects a
     * NULL rather than letting it happen quietly. */
    const cmsis_nn_context ws_ctx = {(void *)weight_sums,
                                     (int32_t)(ch * (int32_t)sizeof(int32_t))};

    (void)arm_depthwise_conv_wrapper_s8(&ctx, &ws_ctx, &p, &q, &in_dims, hist, &filt_dims, w,
                                        &bias_dims, bias, &out_dims, out);
}

static void fc_s4(const int8_t *w,
                  const int32_t *bias,
                  mz_qparam_t q,
                  int32_t in_len,
                  int32_t out_len,
                  const int8_t *in,
                  int8_t *out)
{
    cmsis_nn_fc_params p = {0};
    p.input_offset = 0;
    p.filter_offset = 0;
    p.output_offset = 0;
    p.activation.min = -128;
    p.activation.max = 127;

    cmsis_nn_per_tensor_quant_params qp = {q.multiplier, q.shift};
    const cmsis_nn_dims in_dims = dims(1, 1, 1, in_len);
    const cmsis_nn_dims filt_dims = dims(in_len, 1, 1, out_len);
    const cmsis_nn_dims bias_dims = dims(1, 1, 1, out_len);
    const cmsis_nn_dims out_dims = dims(1, 1, 1, out_len);

    cmsis_nn_context ctx = {nn_scratch, MZ_MAX_NN_SCRATCH_BYTES};
    (void)arm_fully_connected_s4(&ctx, &p, &qp, &in_dims, in, &filt_dims, w, &bias_dims, bias,
                                 &out_dims, out);
}

static void hswish(mz_hswish_t h, int32_t n, const int8_t *in, int8_t *out)
{
    (void)arm_hard_swish_precise_s8(in, 0, 0, h.multiplier, h.shift, h.relu_q3, h.relu_q6,
                                    h.prescale, out, n);
}

static void svdf(const mz_block_t *b, const int8_t *in, int8_t *out)
{
    cmsis_nn_svdf_params p = {0};
    p.rank = b->rank;
    p.input_offset = 0;
    p.output_offset = 0;
    p.input_activation.min = b->state_is_s16 ? -32768 : -128;
    p.input_activation.max = b->state_is_s16 ? 32767 : 127;
    p.output_activation.min = -128;
    p.output_activation.max = 127;

    const cmsis_nn_per_tensor_quant_params qin = {b->svdf_in.multiplier, b->svdf_in.shift};
    const cmsis_nn_per_tensor_quant_params qout = {b->svdf_out.multiplier, b->svdf_out.shift};

    const int32_t feature_batches = b->units * b->rank;
    const cmsis_nn_dims in_dims = dims(1, b->d_model, 1, 1);
    const cmsis_nn_dims state_dims = dims(1, 1, 1, feature_batches * b->memory);
    const cmsis_nn_dims wf_dims = dims(feature_batches, 1, 1, b->d_model);
    const cmsis_nn_dims wt_dims = dims(feature_batches, b->memory, 1, 1);
    const cmsis_nn_dims bias_dims = dims(1, 1, 1, b->units);
    const cmsis_nn_dims out_dims = dims(1, 1, 1, b->units);

    cmsis_nn_context in_ctx = {svdf_buf_a, (int32_t)sizeof(svdf_buf_a)};
    cmsis_nn_context out_ctx = {svdf_buf_b, (int32_t)sizeof(svdf_buf_b)};

    if (b->state_is_s16)
    {
        /* §4.2: two contexts, int16 state, int16 weights_time. */
        (void)arm_svdf_state_s16_s8(&in_ctx, &out_ctx, &p, &qin, &qout, &in_dims, in, &state_dims,
                                    (int16_t *)b->state, &wf_dims, b->svdf_feature, &wt_dims,
                                    (const int16_t *)b->svdf_time, &bias_dims, b->svdf_bias,
                                    &out_dims, out);
    }
    else
    {
        /* §4.2: `ctx` is not scratch -- arm_svdf_s8 reads it as the feature
         * matmul's kernel sums (input_offset * sum(w) per output row, so all
         * zero while activations are symmetric) and adds it to every
         * accumulator on Helium. The C path ignores it, which is why handing
         * it the shared arena passed every host test and put the previous
         * layer's im2col into the SVDF state on target. */
        const cmsis_nn_context ctx = {(void *)b->svdf_kernel_sums,
                                      (int32_t)(feature_batches * (int32_t)sizeof(int32_t))};
        (void)arm_svdf_s8(&ctx, &in_ctx, &out_ctx, &p, &qin, &qout, &in_dims, in, &state_dims,
                          (int8_t *)b->state, &wf_dims, b->svdf_feature, &wt_dims,
                          (const int8_t *)b->svdf_time, &bias_dims, b->svdf_bias, &out_dims, out);
    }
}

/* ---------------------------------------------------------------- block -- */

static void run_block(const mz_block_t *b, const int8_t *x, int8_t *out)
{
    const int8_t *h = x;

    if (b->dw_kernel > 0)
    {
        ring_push(b->dw_hist, b->dw_kernel, b->d_model, x);
        dw1d(b->dw_hist, b->dw_w, b->dw_bias, b->dw_mult, b->dw_shift, b->dw_weight_sums,
             b->dw_kernel, b->d_model, activation_b);
        hswish(b->hswish, b->d_model, activation_b, activation_c);
        h = activation_c;
    }

    /* SVDF is the projection d_model -> units (§6.1). */
    svdf(b, h, activation_a);

    /* Gate: FC(d_model -> units) s4 -> hard sigmoid as fused affine + clamp. */
    fc_s4(b->gate_w, b->gate_bias, b->gate, b->d_model, b->units, h, activation_b);
    (void)arm_relu_generic_s8(activation_b, 0, b->hsigmoid.output_offset, b->hsigmoid.multiplier,
                              b->hsigmoid.shift, b->hsigmoid.act_min, b->hsigmoid.act_max,
                              activation_b, b->units);

    (void)arm_elementwise_mul_s8(activation_a, activation_b, 0, 0, activation_a, 0,
                                 b->gate_mul.multiplier, b->gate_mul.shift, -128, 127, b->units);

    fc_s4(b->proj_w, b->proj_bias, b->proj, b->units, b->d_model, activation_a, activation_b);

    /* Residual: identical scale and zero point on both branches (§6.2). */
    (void)arm_elementwise_add_s8(activation_b, x, 0, b->residual.in1_multiplier,
                                 b->residual.in1_shift, 0, b->residual.in2_multiplier,
                                 b->residual.in2_shift, b->residual.left_shift, out, 0,
                                 b->residual.out_multiplier, b->residual.out_shift, -128, 127,
                                 b->d_model);
}

/* Returns false on the odd phase -- stride 2 means one output per two inputs. */
static bool run_downsampler(int32_t i, const int8_t *x, int8_t *out)
{
    const mz_downsampler_t *d = &mz_downsamplers[i];
    ring_push(d->dw_hist, d->kernel, d->in_ch, x);
    g_ds_phase[i] ^= 1u;
    if (g_ds_phase[i] == 0u)
    {
        return false;
    }
    dw1d(d->dw_hist, d->dw_w, d->dw_bias, d->dw_mult, d->dw_shift, d->dw_weight_sums, d->kernel,
         d->in_ch, activation_b);
    fc_s4(d->pw_w, d->pw_bias, d->pw, d->in_ch, d->out_ch, activation_b, activation_c);
    hswish(d->hswish, d->out_ch, activation_c, out);
    return true;
}

/* ----------------------------------------------------------------- stem -- */

static void run_stem(int8_t *out)
{
    const mz_stem_t *s = &mz_stem;
    const int32_t freq_s0 = MZ_MEL_BINS / 2; /* SAME padding, stride 2 (§6.3) */

    /* S0: Conv2D 5x5, stride (freq 2, time 2), SAME in freq, VALID in time.
     * The history is exactly kernel_w frames deep, so VALID time padding
     * yields one output column with all five taps on real frames. Padding
     * time would land two taps on zeros and silently halve the stem's
     * receptive field relative to the trained graph. */
    cmsis_nn_conv_params cp = {0};
    cp.input_offset = 0;
    cp.output_offset = 0;
    cp.stride.h = 2;
    cp.stride.w = 2;
    cp.padding.h = 2;
    cp.padding.w = 0;
    cp.dilation.h = 1;
    cp.dilation.w = 1;
    cp.activation.min = -128;
    cp.activation.max = 127;

    cmsis_nn_per_channel_quant_params q0;
    q0.multiplier = (int32_t *)s->s0_mult;
    q0.shift = (int32_t *)s->s0_shift;

    /* Input is [freq, time, 1]: the feature history transposed at push time. */
    const cmsis_nn_dims in_dims = dims(1, MZ_MEL_BINS, s->s0_kw, 1);
    const cmsis_nn_dims filt_dims = dims(s->s0_out_ch, s->s0_kh, s->s0_kw, 1);
    const cmsis_nn_dims bias_dims = dims(1, 1, 1, s->s0_out_ch);
    /* out_w = (in_w + 2*pad_w - kernel_w)/stride + 1, which is 1 here --
     * getting it wrong silently reshapes the whole stem. */
    const int32_t s0_out_w = ((s->s0_kw + 2 * cp.padding.w - s->s0_kw) / cp.stride.w) + 1;
    const cmsis_nn_dims out_dims = dims(1, freq_s0, s0_out_w, s->s0_out_ch);

    const int32_t need = arm_convolve_wrapper_s8_get_buffer_size(&cp, &in_dims, &filt_dims,
                                                                 &out_dims);
    track(need);
    cmsis_nn_context ctx = {nn_scratch, need};
    /* Same contract as the depthwise (§4.1): on Helium arm_convolve_s8 adds
     * this buffer in place of `bias`, so it holds bias + input_offset*sum(w),
     * generated by the exporter. */
    const cmsis_nn_context ws_ctx = {(void *)s->s0_weight_sums,
                                     (int32_t)(s->s0_out_ch * (int32_t)sizeof(int32_t))};

    (void)arm_convolve_wrapper_s8(&ctx, &ws_ctx, &cp, &q0, &in_dims, s->feat_hist, &filt_dims,
                                  s->s0_w, &bias_dims, s->s0_bias, &out_dims, activation_a);

    /* Keep the newest time column only, then shift it into the S1 history. */
    const int32_t last = (out_dims.w - 1) * s->s0_out_ch;
    const int32_t stride_f = s->s1_kw * s->s0_out_ch;
    for (int32_t f = 0; f < freq_s0; ++f)
    {
        /* The S1 history is [freq][time][ch] -- NHWC with H=freq, W=time --
         * so the time shift happens per frequency row. Storing it
         * [time][freq][ch] would need a runtime transpose and would silently
         * feed the depthwise the wrong tensor. */
        int8_t *row = &s->s0_hist[f * stride_f];
        memmove(row, row + s->s0_out_ch, (size_t)((s->s1_kw - 1) * s->s0_out_ch));
        memcpy(row + (s->s1_kw - 1) * s->s0_out_ch,
               &activation_a[(f * out_dims.w * s->s0_out_ch) + last], (size_t)s->s0_out_ch);
    }

    /* S1: DepthwiseConv2D 5x3, stride (freq 2, time 1), SAME freq / VALID time. */
    cmsis_nn_dw_conv_params dp = {0};
    dp.input_offset = 0;
    dp.output_offset = 0;
    dp.ch_mult = 1;
    dp.stride.h = 2;
    dp.stride.w = 1;
    dp.padding.h = 2;
    dp.padding.w = 0;
    dp.dilation.h = 1;
    dp.dilation.w = 1;
    dp.activation.min = -128;
    dp.activation.max = 127;

    cmsis_nn_per_channel_quant_params q1;
    q1.multiplier = (int32_t *)s->s1_mult;
    q1.shift = (int32_t *)s->s1_shift;

    const cmsis_nn_dims s1_in = dims(1, freq_s0, s->s1_kw, s->s0_out_ch);
    const cmsis_nn_dims s1_filt = dims(1, s->s1_kh, s->s1_kw, s->s0_out_ch);
    const cmsis_nn_dims s1_bias = dims(1, 1, 1, s->s0_out_ch);
    const cmsis_nn_dims s1_out = dims(1, freq_s0 / 2, 1, s->s0_out_ch);

    const int32_t need1 =
        arm_depthwise_conv_wrapper_s8_get_buffer_size(&dp, &s1_in, &s1_filt, &s1_out);
    track(need1);
    cmsis_nn_context ctx1 = {nn_scratch, need1};
    cmsis_nn_context ws1 = {(void *)s->s1_weight_sums,
                            (int32_t)(s->s0_out_ch * (int32_t)sizeof(int32_t))};

    (void)arm_depthwise_conv_wrapper_s8(&ctx1, &ws1, &dp, &q1, &s1_in, s->s0_hist, &s1_filt,
                                        s->s1_w, &s1_bias, s->s1_bias, &s1_out, activation_a);

    /* S2: FC over flattened freq x ch -> d_model, packed int4. */
    fc_s4(s->s2_w, s->s2_bias, s->s2, s->s2_in, s->d_out, activation_a, out);
}

/* ----------------------------------------------------------------- API --- */

bool mz_executor_init(void)
{
    bool wired = mz_stem.s0_weight_sums != NULL && mz_stem.s1_weight_sums != NULL;

    g_max_scratch = 0;
    g_frame_idx = 0;
    memset(g_ds_phase, 0, sizeof(g_ds_phase));
    memset(activation_a, 0, sizeof(activation_a));
    memset(activation_b, 0, sizeof(activation_b));
    memset(activation_c, 0, sizeof(activation_c));

    for (int32_t i = 0; i < MZ_NUM_BLOCKS; ++i)
    {
        const mz_block_t *b = &mz_blocks[i];
        const size_t n = (size_t)(b->units * b->rank * b->memory);
        memset(b->state, 0, n * (b->state_is_s16 ? 2u : 1u));
        if (b->dw_hist != NULL)
        {
            memset(b->dw_hist, 0, (size_t)(b->dw_kernel * b->d_model));
        }
        /* Every Helium kernel that takes a sum buffer *replaces* its bias
         * with it, so a missing one is a silent numeric fault on target and
         * invisible on the host (§4.1, §4.2). Fail the build's own init
         * instead. */
        wired = wired && (b->dw_kernel == 0 || b->dw_weight_sums != NULL);
        wired = wired && (b->state_is_s16 || b->svdf_kernel_sums != NULL);
    }
    for (int32_t i = 0; i < MZ_NUM_DOWNSAMPLERS; ++i)
    {
        memset(mz_downsamplers[i].dw_hist, 0,
               (size_t)(mz_downsamplers[i].kernel * mz_downsamplers[i].in_ch));
        wired = wired && mz_downsamplers[i].dw_weight_sums != NULL;
    }
    memset(mz_stem.feat_hist, 0, (size_t)(mz_stem.s0_kw * MZ_MEL_BINS));
    memset(mz_stem.s0_hist, 0, (size_t)(mz_stem.s1_kw * (MZ_MEL_BINS / 2) * mz_stem.s0_out_ch));

    return wired && g_max_scratch <= MZ_MAX_NN_SCRATCH_BYTES;
}

bool mz_executor_step(const int8_t *features, mz_encoder_out_t *out)
{
    static alignas(16) int8_t x[MZ_ACT_BYTES];
    static alignas(16) int8_t y[MZ_ACT_BYTES];

    /* The stem consumes [freq, time]; store the history transposed so the
     * conv wrapper sees a contiguous NHWC tensor with no runtime transpose. */
    for (int32_t f = 0; f < MZ_MEL_BINS; ++f)
    {
        int8_t *row = &mz_stem.feat_hist[f * mz_stem.s0_kw];
        memmove(row, row + 1, (size_t)(mz_stem.s0_kw - 1));
        row[mz_stem.s0_kw - 1] = features[f];
    }

    /* Emit when the newest frame sits on an even index, so the 50 Hz grid is
     * 0, 2, 4, ... -- the phase the strided training graph produces. */
    if ((++g_frame_idx & 1u) == 0u)
    {
        return false; /* stem stride 2 in time -> 50 Hz */
    }

    run_stem(x);

    for (int32_t i = MZ_STAGE_A_BEGIN; i < MZ_STAGE_A_END; ++i)
    {
        run_block(&mz_blocks[i], x, y);
        memcpy(x, y, (size_t)mz_blocks[i].d_model);
    }
    if (!run_downsampler(0, x, y))
    {
        return false; /* 25 Hz gate */
    }
    memcpy(x, y, (size_t)mz_downsamplers[0].out_ch);

    for (int32_t i = MZ_STAGE_B_BEGIN; i < MZ_STAGE_B_END; ++i)
    {
        run_block(&mz_blocks[i], x, y);
        memcpy(x, y, (size_t)mz_blocks[i].d_model);
    }
    if (!run_downsampler(1, x, y))
    {
        return false; /* 12.5 Hz gate */
    }
    memcpy(x, y, (size_t)mz_downsamplers[1].out_ch);

    for (int32_t i = MZ_STAGE_C_BEGIN; i < MZ_STAGE_C_END; ++i)
    {
        run_block(&mz_blocks[i], x, y);
        memcpy(x, y, (size_t)mz_blocks[i].d_model);
    }
    for (int32_t i = MZ_STAGE_BRIDGE_BEGIN; i < MZ_STAGE_BRIDGE_END; ++i)
    {
        run_block(&mz_blocks[i], x, y);
        memcpy(x, y, (size_t)mz_blocks[i].d_model);
    }

    /* Heads run directly on the bridge output at 12.5 Hz -- no upsampling. */
    fc_s4(mz_ctc_head.w, mz_ctc_head.bias, mz_ctc_head.q, MZ_D_OUT, mz_ctc_head.classes, x,
          ctc_logits);
    fc_s4(mz_endpoint_head.w, mz_endpoint_head.bias, mz_endpoint_head.q, MZ_D_OUT,
          mz_endpoint_head.classes, x, endpoint_logits);

    out->logits = ctc_logits;
    out->endpoint = endpoint_logits;
    out->encoder = x;
    return true;
}

/* ------------------------------------------------------------ test hooks -- */
/* Enabled only for tests/host, which drives one kernel at a time against the
 * golden vectors in test_vectors/golden.h (§2 Phase 2 acceptance). */
#if defined(MZ_TEST_HOOKS)
void mz_test_svdf(const mz_block_t *b, const int8_t *in, int8_t *out) { svdf(b, in, out); }

void mz_test_dw1d(const mz_block_t *b, const int8_t *hist, int8_t *out)
{
    dw1d(hist, b->dw_w, b->dw_bias, b->dw_mult, b->dw_shift, b->dw_weight_sums, b->dw_kernel,
         b->d_model, out);
}

void mz_test_hswish(const mz_block_t *b, const int8_t *in, int8_t *out)
{
    hswish(b->hswish, b->d_model, in, out);
}

void mz_test_mul(const mz_block_t *b, const int8_t *a, const int8_t *c, int8_t *out)
{
    (void)arm_elementwise_mul_s8(a, c, 0, 0, out, 0, b->gate_mul.multiplier, b->gate_mul.shift,
                                 -128, 127, b->units);
}

void mz_test_add(const mz_block_t *b, const int8_t *a, const int8_t *c, int8_t *out)
{
    (void)arm_elementwise_add_s8(a, c, 0, b->residual.in1_multiplier, b->residual.in1_shift, 0,
                                 b->residual.in2_multiplier, b->residual.in2_shift,
                                 b->residual.left_shift, out, 0, b->residual.out_multiplier,
                                 b->residual.out_shift, -128, 127, b->d_model);
}

void mz_test_relu(const mz_block_t *b, const int8_t *in, int8_t *out)
{
    (void)arm_relu_generic_s8(in, 0, b->hsigmoid.output_offset, b->hsigmoid.multiplier,
                              b->hsigmoid.shift, b->hsigmoid.act_min, b->hsigmoid.act_max, out,
                              b->units);
}

void mz_test_fc_s4(const mz_head_t *h, const int8_t *in, int8_t *out)
{
    fc_s4(h->w, h->bias, h->q, MZ_D_OUT, h->classes, in, out);
}
#endif
