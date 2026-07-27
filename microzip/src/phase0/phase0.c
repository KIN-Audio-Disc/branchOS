#include "phase0.h"
#include <stdalign.h>
#include <stdio.h>
#include <string.h>

#include "arm_nnfunctions.h"
#include "arm_nn_types.h"
#include "core_cm55.h"

#include "nsx_system.h"

#if !defined(ARM_MATH_MVEI)
#error "Phase 0 requires Helium/MVE (ARM_MATH_MVEI)"
#endif

#define BENCH_ITERATIONS 1000
#define ENDURANCE_MINUTES 10
#define ENDURANCE_LOG_INTERVAL_SEC 5

#define SRAM_BSS __attribute__((section(".sram_bss")))

static void cycle_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    DWT->CYCCNT = 0;
}

static uint32_t cycle_now(void)
{
    return DWT->CYCCNT;
}

static uint64_t cycle_since(uint32_t start)
{
    uint32_t now = DWT->CYCCNT;
    if (now < start)
    {
        return (uint64_t)(UINT32_MAX - start + now + 1);
    }
    return (uint64_t)(now - start);
}

static float cycles_to_us(uint64_t cycles, uint32_t freq_hz)
{
    return (float)cycles * 1000000.0f / (float)freq_hz;
}

static float cycles_to_ms(uint64_t cycles, uint32_t freq_hz)
{
    return (float)cycles * 1000.0f / (float)freq_hz;
}

static uint32_t get_clock(void)
{
    SystemCoreClockUpdate();
    return SystemCoreClock;
}

static void report_clock(void)
{
    uint32_t clk = get_clock();
    printf("[PHASE0] SystemCoreClock = %lu Hz (%.1f MHz)\r\n", clk, (float)clk / 1e6f);
}

static void set_perf(const char *label, nsx_perf_mode_e mode)
{
    printf("[PHASE0] perf_mode = %s", label);
    uint32_t ret = nsx_set_perf_mode(mode);
    if (ret != 0)
    {
        printf(" -> FAILED (%lu)\r\n", ret);
    }
    else
    {
        printf(" -> OK\r\n");
    }
    report_clock();
}

static cmsis_nn_dims d4(int32_t n, int32_t h, int32_t w, int32_t c)
{
    cmsis_nn_dims d = {n, h, w, c};
    return d;
}

static void fill_s8(int8_t *buf, int32_t n, int32_t seed)
{
    for (int32_t i = 0; i < n; i++)
    {
        buf[i] = (int8_t)((i * 7 + seed * 13) & 0xFF);
    }
}

static void fill_s16(int16_t *buf, int32_t n, int32_t seed)
{
    for (int32_t i = 0; i < n; i++)
    {
        buf[i] = (int16_t)((i * 11 + seed * 17) & 0x7FFF);
    }
}

static void fill_s32(int32_t *buf, int32_t n, int32_t seed)
{
    for (int32_t i = 0; i < n; i++)
    {
        buf[i] = (int32_t)(i * 3 + seed * 5);
    }
}

static void bench_header(const char *name)
{
    printf("[PHASE0] BENCH %s\r\n", name);
}

static int64_t bench_run_svdf_s8(int32_t in_ch, int32_t units, int32_t rank,
                                  int32_t memory, int32_t iterations)
{
    alignas(16) static SRAM_BSS int8_t input[256];
    alignas(16) static SRAM_BSS int8_t state[65536];
    alignas(16) static SRAM_BSS int8_t wf[65536];
    alignas(16) static SRAM_BSS int8_t wt[65536];
    alignas(16) static SRAM_BSS int32_t bias[256];
    alignas(16) static SRAM_BSS int8_t output[256];
    alignas(16) static SRAM_BSS int32_t buf_a[256 * 2];
    alignas(16) static SRAM_BSS int32_t buf_b[256];

    int32_t feature_batches = units * rank;
    int32_t state_elems = feature_batches * memory;

    if (in_ch > 256 || feature_batches > 256 || state_elems > 65536 ||
        units > 256 || memory > 64)
    {
        printf("[PHASE0] SKIP svdf_s8 %dx%dx%dx%d: buffer too large\r\n",
               (int)in_ch, (int)units, (int)rank, (int)memory);
        return -1;
    }

    fill_s8(input, in_ch, 1);
    fill_s8(state, state_elems, 2);
    fill_s8(wf, feature_batches * in_ch, 3);
    fill_s8(wt, feature_batches * memory, 4);
    fill_s32(bias, units, 5);

    cmsis_nn_svdf_params p = {0};
    p.rank = rank;
    p.input_offset = 0;
    p.output_offset = 0;
    p.input_activation.min = -128;
    p.input_activation.max = 127;
    p.output_activation.min = -128;
    p.output_activation.max = 127;

    cmsis_nn_per_tensor_quant_params qin = {1 << 30, -1};
    cmsis_nn_per_tensor_quant_params qout = {1 << 30, -1};

    cmsis_nn_dims in_dims = d4(1, in_ch, 1, 1);
    cmsis_nn_dims state_dims = d4(1, 1, 1, state_elems);
    cmsis_nn_dims wf_dims = d4(feature_batches, 1, 1, in_ch);
    cmsis_nn_dims wt_dims = d4(feature_batches, memory, 1, 1);
    cmsis_nn_dims bias_dims = d4(1, 1, 1, units);
    cmsis_nn_dims out_dims = d4(1, 1, 1, units);

    cmsis_nn_context in_ctx = {buf_a, (int32_t)sizeof(buf_a)};
    cmsis_nn_context out_ctx = {buf_b, (int32_t)sizeof(buf_b)};

    int32_t scratch_needed = arm_svdf_s8_get_buffer_size(&wf_dims);
    alignas(16) static SRAM_BSS uint8_t scratch[16384];
    cmsis_nn_context ctx = {scratch, scratch_needed};

    if (scratch_needed > (int32_t)sizeof(scratch))
    {
        printf("[PHASE0] SKIP svdf_s8 %dx%dx%dx%d: scratch %d > 16384\r\n",
               (int)in_ch, (int)units, (int)rank, (int)memory, (int)scratch_needed);
        return -1;
    }

    arm_svdf_s8(&ctx, &in_ctx, &out_ctx, &p, &qin, &qout,
                &in_dims, input, &state_dims, state,
                &wf_dims, wf, &wt_dims, wt,
                &bias_dims, bias, &out_dims, output);

    uint32_t t0 = cycle_now();
    for (int32_t i = 0; i < iterations; i++)
    {
        arm_svdf_s8(&ctx, &in_ctx, &out_ctx, &p, &qin, &qout,
                    &in_dims, input, &state_dims, state,
                    &wf_dims, wf, &wt_dims, wt,
                    &bias_dims, bias, &out_dims, output);
    }
    return (int64_t)cycle_since(t0);
}

static int64_t bench_run_svdf_s16(int32_t in_ch, int32_t units, int32_t rank,
                                   int32_t memory, int32_t iterations)
{
    alignas(16) static SRAM_BSS int8_t input[256];
    alignas(16) static SRAM_BSS int16_t state[65536];
    alignas(16) static SRAM_BSS int8_t wf[65536];
    alignas(16) static SRAM_BSS int16_t wt[65536];
    alignas(16) static SRAM_BSS int32_t bias[256];
    alignas(16) static SRAM_BSS int8_t output[256];
    alignas(16) static SRAM_BSS int32_t buf_a[256 * 2];
    alignas(16) static SRAM_BSS int32_t buf_b[256];

    int32_t feature_batches = units * rank;
    int32_t state_elems = feature_batches * memory;

    fill_s8(input, in_ch, 1);
    fill_s16(state, state_elems, 2);
    fill_s8(wf, feature_batches * in_ch, 3);
    fill_s16(wt, feature_batches * memory, 4);
    fill_s32(bias, units, 5);

    cmsis_nn_svdf_params p = {0};
    p.rank = rank;
    p.input_offset = 0;
    p.output_offset = 0;
    p.input_activation.min = -32768;
    p.input_activation.max = 32767;
    p.output_activation.min = -128;
    p.output_activation.max = 127;

    cmsis_nn_per_tensor_quant_params qin = {1 << 30, -1};
    cmsis_nn_per_tensor_quant_params qout = {1 << 30, -1};

    cmsis_nn_dims in_dims = d4(1, in_ch, 1, 1);
    cmsis_nn_dims state_dims = d4(1, 1, 1, state_elems);
    cmsis_nn_dims wf_dims = d4(feature_batches, 1, 1, in_ch);
    cmsis_nn_dims wt_dims = d4(feature_batches, memory, 1, 1);
    cmsis_nn_dims bias_dims = d4(1, 1, 1, units);
    cmsis_nn_dims out_dims = d4(1, 1, 1, units);

    cmsis_nn_context in_ctx = {buf_a, (int32_t)sizeof(buf_a)};
    cmsis_nn_context out_ctx = {buf_b, (int32_t)sizeof(buf_b)};

    arm_svdf_state_s16_s8(&in_ctx, &out_ctx, &p, &qin, &qout,
                          &in_dims, input, &state_dims, state,
                          &wf_dims, wf, &wt_dims, wt,
                          &bias_dims, bias, &out_dims, output);

    uint32_t t0 = cycle_now();
    for (int32_t i = 0; i < iterations; i++)
    {
        arm_svdf_state_s16_s8(&in_ctx, &out_ctx, &p, &qin, &qout,
                              &in_dims, input, &state_dims, state,
                              &wf_dims, wf, &wt_dims, wt,
                              &bias_dims, bias, &out_dims, output);
    }
    return (int64_t)cycle_since(t0);
}

static int64_t bench_run_fc_s4(int32_t in_len, int32_t out_len,
                                int32_t iterations)
{
    alignas(16) static SRAM_BSS int8_t input[256];
    alignas(16) static SRAM_BSS int8_t weights[256 * 517 / 2];
    alignas(16) static SRAM_BSS int32_t bias[517];
    alignas(16) static SRAM_BSS int8_t output[517];
    alignas(16) static SRAM_BSS uint8_t scratch[4096];

    fill_s8(input, in_len, 1);
    fill_s8(weights, (in_len * out_len + 1) / 2, 2);
    fill_s32(bias, out_len, 3);

    cmsis_nn_fc_params p = {0};
    p.input_offset = 0;
    p.filter_offset = 0;
    p.output_offset = 0;
    p.activation.min = -128;
    p.activation.max = 127;

    cmsis_nn_per_tensor_quant_params qp = {1 << 30, -1};

    cmsis_nn_dims in_dims = d4(1, 1, 1, in_len);
    cmsis_nn_dims filt_dims = d4(in_len, 1, 1, out_len);
    cmsis_nn_dims bias_dims = d4(1, 1, 1, out_len);
    cmsis_nn_dims out_dims = d4(1, 1, 1, out_len);

    cmsis_nn_context ctx = {scratch, (int32_t)sizeof(scratch)};

    arm_fully_connected_s4(&ctx, &p, &qp, &in_dims, input, &filt_dims, weights,
                           &bias_dims, bias, &out_dims, output);

    uint32_t t0 = cycle_now();
    for (int32_t i = 0; i < iterations; i++)
    {
        arm_fully_connected_s4(&ctx, &p, &qp, &in_dims, input, &filt_dims,
                               weights, &bias_dims, bias, &out_dims, output);
    }
    return (int64_t)cycle_since(t0);
}

static int64_t bench_run_fc_s8(int32_t in_len, int32_t out_len,
                                int32_t iterations)
{
    alignas(16) static SRAM_BSS int8_t input[256];
    alignas(16) static SRAM_BSS int8_t weights[256 * 256];
    alignas(16) static SRAM_BSS int32_t bias[256];
    alignas(16) static SRAM_BSS int8_t output[256];
    alignas(16) static SRAM_BSS uint8_t scratch[4096];

    fill_s8(input, in_len, 1);
    fill_s8(weights, in_len * out_len, 2);
    fill_s32(bias, out_len, 3);

    cmsis_nn_fc_params p = {0};
    p.input_offset = 0;
    p.filter_offset = 0;
    p.output_offset = 0;
    p.activation.min = -128;
    p.activation.max = 127;

    cmsis_nn_per_tensor_quant_params qp = {1 << 30, -1};

    cmsis_nn_dims in_dims = d4(1, 1, 1, in_len);
    cmsis_nn_dims filt_dims = d4(in_len, 1, 1, out_len);
    cmsis_nn_dims bias_dims = d4(1, 1, 1, out_len);
    cmsis_nn_dims out_dims = d4(1, 1, 1, out_len);

    cmsis_nn_context ctx = {scratch, (int32_t)sizeof(scratch)};

    arm_fully_connected_s8(&ctx, &p, &qp, &in_dims, input, &filt_dims, weights,
                           &bias_dims, bias, &out_dims, output);

    uint32_t t0 = cycle_now();
    for (int32_t i = 0; i < iterations; i++)
    {
        arm_fully_connected_s8(&ctx, &p, &qp, &in_dims, input, &filt_dims,
                               weights, &bias_dims, bias, &out_dims, output);
    }
    return (int64_t)cycle_since(t0);
}

static int64_t bench_run_dw_conv(int32_t ch, int32_t kernel,
                                  int32_t iterations)
{
    alignas(16) static SRAM_BSS int8_t input[160 * 5];
    alignas(16) static SRAM_BSS int8_t weights[160 * 5];
    alignas(16) static SRAM_BSS int32_t bias[160];
    alignas(16) static SRAM_BSS int32_t mult[160];
    alignas(16) static SRAM_BSS int32_t shift[160];
    alignas(16) static SRAM_BSS int8_t output[160];
    alignas(16) static SRAM_BSS uint8_t scratch[8192];
    alignas(16) static SRAM_BSS int32_t weight_sum[160];

    fill_s8(input, ch * kernel, 1);
    fill_s8(weights, ch * kernel, 2);
    fill_s32(bias, ch, 3);
    fill_s32(mult, ch, 4);
    fill_s32(shift, ch, 5);
    fill_s32(weight_sum, ch, 6);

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

    cmsis_nn_per_channel_quant_params q = {mult, shift};

    cmsis_nn_dims in_dims = d4(1, 1, kernel, ch);
    cmsis_nn_dims filt_dims = d4(1, 1, kernel, ch);
    cmsis_nn_dims bias_dims = d4(1, 1, 1, ch);
    cmsis_nn_dims out_dims = d4(1, 1, 1, ch);

    int32_t need = arm_depthwise_conv_wrapper_s8_get_buffer_size(&p, &in_dims, &filt_dims,
                                                                  &out_dims);
    if (need > (int32_t)sizeof(scratch))
    {
        printf("[PHASE0] SKIP dw_conv %dch k%d: scratch %d > %zu\r\n",
               (int)ch, (int)kernel, (int)need, sizeof(scratch));
        return -1;
    }

    cmsis_nn_context ctx = {scratch, need};
    cmsis_nn_context ws_ctx = {weight_sum, (int32_t)(ch * (int32_t)sizeof(int32_t))};

    arm_depthwise_conv_wrapper_s8(&ctx, &ws_ctx, &p, &q,
                                  &in_dims, input, &filt_dims, weights,
                                  &bias_dims, bias, &out_dims, output);

    uint32_t t0 = cycle_now();
    for (int32_t i = 0; i < iterations; i++)
    {
        arm_depthwise_conv_wrapper_s8(&ctx, &ws_ctx, &p, &q,
                                      &in_dims, input, &filt_dims, weights,
                                      &bias_dims, bias, &out_dims, output);
    }
    return (int64_t)cycle_since(t0);
}

static int64_t bench_run_conv2d(int32_t in_h, int32_t in_w, int32_t in_ch,
                                 int32_t out_ch, int32_t kh, int32_t kw,
                                 int32_t stride_h, int32_t stride_w,
                                 int32_t iterations)
{
    alignas(16) static SRAM_BSS int8_t input[64 * 5];
    alignas(16) static SRAM_BSS int8_t weights[32 * 5 * 5];
    alignas(16) static SRAM_BSS int32_t bias[32];
    alignas(16) static SRAM_BSS int32_t mult[32];
    alignas(16) static SRAM_BSS int32_t shift[32];
    alignas(16) static SRAM_BSS int8_t output[32 * 3 * 32];
    alignas(16) static SRAM_BSS uint8_t scratch[16384];
    alignas(16) static SRAM_BSS int32_t weight_sum_scratch[256];

    fill_s8(input, in_h * in_w * in_ch, 1);
    fill_s8(weights, out_ch * kh * kw * in_ch, 2);
    fill_s32(bias, out_ch, 3);
    fill_s32(mult, out_ch, 4);
    fill_s32(shift, out_ch, 5);

    cmsis_nn_conv_params p = {0};
    p.input_offset = 0;
    p.output_offset = 0;
    p.stride.h = stride_h;
    p.stride.w = stride_w;
    p.padding.h = kh / 2;
    p.padding.w = kw / 2;
    p.dilation.h = 1;
    p.dilation.w = 1;
    p.activation.min = -128;
    p.activation.max = 127;

    cmsis_nn_per_channel_quant_params q = {mult, shift};

    int32_t out_h = (in_h + 2 * p.padding.h - kh) / stride_h + 1;
    int32_t out_w = (in_w + 2 * p.padding.w - kw) / stride_w + 1;

    cmsis_nn_dims in_dims = d4(1, in_h, in_w, in_ch);
    cmsis_nn_dims filt_dims = d4(out_ch, kh, kw, in_ch);
    cmsis_nn_dims bias_dims = d4(1, 1, 1, out_ch);
    cmsis_nn_dims out_dims = d4(1, out_h, out_w, out_ch);

    int32_t need = arm_convolve_wrapper_s8_get_buffer_size(&p, &in_dims, &filt_dims,
                                                           &out_dims);
    if (need > (int32_t)sizeof(scratch))
    {
        printf("[PHASE0] SKIP conv2d %dx%dx%d->%d: scratch %d > %zu\r\n",
               (int)in_h, (int)in_w, (int)in_ch, (int)out_ch, (int)need, sizeof(scratch));
        return -1;
    }

    cmsis_nn_context ctx = {scratch, need};
    cmsis_nn_context ws_ctx = {weight_sum_scratch, (int32_t)sizeof(weight_sum_scratch)};

    arm_convolve_wrapper_s8(&ctx, &ws_ctx, &p, &q,
                            &in_dims, input, &filt_dims, weights,
                            &bias_dims, bias, &out_dims, output);

    uint32_t t0 = cycle_now();
    for (int32_t i = 0; i < iterations; i++)
    {
        arm_convolve_wrapper_s8(&ctx, &ws_ctx, &p, &q,
                                &in_dims, input, &filt_dims, weights,
                                &bias_dims, bias, &out_dims, output);
    }
    return (int64_t)cycle_since(t0);
}

static void bench_report(const char *name, int64_t total_cycles,
                          int32_t iterations, uint32_t freq_hz, int64_t macs_per_call)
{
    if (total_cycles < 0)
    {
        printf("[PHASE0]   %s: SKIPPED\r\n", name);
        return;
    }
    float cycles_per = (float)total_cycles / (float)iterations;
    float us_per = cycles_to_us((uint64_t)total_cycles / (uint64_t)iterations, freq_hz);
    float mmacs = (float)macs_per_call * (float)iterations /
                  (cycles_to_ms((uint64_t)total_cycles, freq_hz) * 1e3f);
    printf("[PHASE0]   %s: %lld cyc/%ld iter = %.0f cyc/call, "
           "%.1f us/call, %.1f MMAC/s  (%lld MACs/call)\r\n",
           name, (long long)total_cycles, (long)iterations,
           (double)cycles_per, (double)us_per, (double)mmacs,
           (long long)macs_per_call);
}

static void bench_svdf_row(const char *label, int32_t in, int32_t units,
                            int32_t rank, int32_t mem, const char *dtype)
{
    int32_t iters = BENCH_ITERATIONS;
    int64_t macs = (int64_t)in * (int64_t)units * (int64_t)rank;

    bench_header(label);
    report_clock();

    int64_t cyc;
    if (dtype[0] == 's' && dtype[1] == '8')
    {
        cyc = bench_run_svdf_s8(in, units, rank, mem, iters);
    }
    else
    {
        cyc = bench_run_svdf_s16(in, units, rank, mem, iters);
    }
    bench_report(label, cyc, iters, SystemCoreClock, macs);
}

static void bench_fc_row(const char *label, int32_t in, int32_t out,
                          const char *dtype)
{
    int32_t iters = BENCH_ITERATIONS;
    int64_t macs = (int64_t)in * (int64_t)out;

    bench_header(label);
    report_clock();

    int64_t cyc;
    if (dtype[0] == 's' && dtype[1] == '4')
    {
        cyc = bench_run_fc_s4(in, out, iters);
    }
    else
    {
        cyc = bench_run_fc_s8(in, out, iters);
    }
    bench_report(label, cyc, iters, SystemCoreClock, macs);
}

static bool phase0_kernels_at_perf(const char *perf_label, nsx_perf_mode_e mode)
{
    set_perf(perf_label, mode);
    uint32_t freq = get_clock();
    printf("[PHASE0] Kernel microbenchmarks at %s (%lu Hz)\r\n\r\n",
           perf_label, freq);

    bench_svdf_row("SVDF_s8 stage-B 128x128x1x12", 128, 128, 1, 12, "s8");
    bench_svdf_row("SVDF_s8 stage-B full 144x144x1x24", 144, 144, 1, 24, "s8");
    bench_svdf_row("SVDF_s16 stage-C 160x160x1x24", 160, 160, 1, 24, "s16");
    bench_svdf_row("SVDF_s16 stage-C2 160x160x2x32", 160, 160, 2, 32, "s16");
    bench_svdf_row("SVDF_s16 bridge 160x160x2x40", 160, 160, 2, 40, "s16");
    bench_svdf_row("SVDF_s16 stage-C full 192x192x1x32", 192, 192, 1, 32, "s16");

    bench_fc_row("FC_s4 CTC 160x384", 160, 384, "s4");
    bench_fc_row("FC_s4 CTC full 192x517", 192, 517, "s4");
    bench_fc_row("FC_s8 matmul 144x144 (endurance ref)", 144, 144, "s8");

    {
        bench_header("DW_conv stage-B 128ch k5");
        report_clock();
        int64_t cyc = bench_run_dw_conv(128, 5, BENCH_ITERATIONS);
        bench_report("DW_conv stage-B", cyc, BENCH_ITERATIONS, SystemCoreClock,
                     (int64_t)128 * 5);
    }
    {
        bench_header("DW_conv stage-C 160ch k3");
        report_clock();
        int64_t cyc = bench_run_dw_conv(160, 3, BENCH_ITERATIONS);
        bench_report("DW_conv stage-C", cyc, BENCH_ITERATIONS, SystemCoreClock,
                     (int64_t)160 * 3);
    }
    {
        bench_header("Conv2D stem 64x5x1 -> 32x3x32 k5x5 s2");
        report_clock();
        int64_t cyc = bench_run_conv2d(64, 5, 1, 32, 5, 5, 2, 2,
                                        BENCH_ITERATIONS);
        bench_report("Conv2D stem", cyc, BENCH_ITERATIONS, SystemCoreClock,
                     (int64_t)64 * 5 * 1 * 32 * 5 * 5);
    }

    return true;
}

static bool phase0_turbospot(void)
{
    printf("\r\n[PHASE0] === 0.1 turboSPOT endurance (%d min) ===\r\n\r\n",
           ENDURANCE_MINUTES);

    set_perf("HIGH (turbo)", NSX_PERF_HIGH);
    uint32_t freq = get_clock();
    printf("[PHASE0] Running MVE int8 matmul (FC_s8 144x144) for %d min at %lu Hz\r\n",
           ENDURANCE_MINUTES, freq);

    alignas(16) static SRAM_BSS int8_t input[144];
    alignas(16) static SRAM_BSS int8_t weights[144 * 144];
    alignas(16) static SRAM_BSS int32_t bias[144];
    alignas(16) static SRAM_BSS int8_t output[144];
    alignas(16) static SRAM_BSS uint8_t scratch[4096];

    fill_s8(input, 144, 1);
    fill_s8(weights, 144 * 144, 2);
    fill_s32(bias, 144, 3);

    cmsis_nn_fc_params p = {0};
    p.input_offset = 0;
    p.filter_offset = 0;
    p.output_offset = 0;
    p.activation.min = -128;
    p.activation.max = 127;
    cmsis_nn_per_tensor_quant_params qp = {1 << 30, -1};

    cmsis_nn_dims in_dims = d4(1, 1, 1, 144);
    cmsis_nn_dims filt_dims = d4(144, 1, 1, 144);
    cmsis_nn_dims bias_dims = d4(1, 1, 1, 144);
    cmsis_nn_dims out_dims = d4(1, 1, 1, 144);

    cmsis_nn_context ctx = {scratch, (int32_t)sizeof(scratch)};

    for (int32_t w = 0; w < 100; w++)
    {
        arm_fully_connected_s8(&ctx, &p, &qp, &in_dims, input,
                               &filt_dims, weights, &bias_dims, bias,
                               &out_dims, output);
    }

    uint64_t total_macs = 0;
    uint32_t start_cycle = cycle_now();
    uint32_t last_log_cycle = start_cycle;
    uint64_t last_log_cycles_total = 0;
    uint64_t last_log_macs = 0;
    uint64_t iter_count = 0;
    uint32_t max_clock = freq;
    uint32_t min_clock = freq;
    bool throttled = false;
    uint32_t throttle_cycles = 0;
    bool done = false;

    while (!done)
    {
        arm_fully_connected_s8(&ctx, &p, &qp, &in_dims, input,
                               &filt_dims, weights, &bias_dims, bias,
                               &out_dims, output);
        iter_count++;
        total_macs += 144 * 144;

        uint32_t elapsed_cycles = (uint32_t)cycle_since(last_log_cycle);

        if (elapsed_cycles > freq * ENDURANCE_LOG_INTERVAL_SEC)
        {
            uint64_t delta = cycle_since(last_log_cycle);
            last_log_cycle = cycle_now();
            last_log_cycles_total += delta;

            uint32_t clk = get_clock();
            if (clk > max_clock) max_clock = clk;
            if (clk < min_clock) min_clock = clk;

            uint64_t macs_this_interval = total_macs - last_log_macs;
            float interval_s = (float)delta / (float)freq;
            float mmacs = (float)macs_this_interval / (interval_s * 1e6f);
            uint32_t it_per_s = (uint32_t)((float)iter_count / interval_s);

            uint64_t total_s = last_log_cycles_total / freq;

            printf("[PHASE0] t=%llu s  clock=%lu Hz  iter=%llu  "
                   "it/s=%lu  MMAC/s=%.1f\r\n",
                   (unsigned long long)total_s,
                   (unsigned long)clk,
                   (unsigned long long)iter_count,
                   (unsigned long)it_per_s,
                   (double)mmacs);

            last_log_macs = total_macs;
            iter_count = 0;

            if (clk < freq && !throttled)
            {
                throttled = true;
                throttle_cycles = (uint32_t)(last_log_cycles_total - delta);
                printf("[PHASE0] *** THROTTLED at t=%llu s (clock dropped to %lu Hz)\r\n",
                       (unsigned long long)(throttle_cycles / freq), (unsigned long)clk);
            }

            if (total_s >= (uint32_t)ENDURANCE_MINUTES * 60)
            {
                done = true;
            }
        }
    }

    uint64_t final_cycles = cycle_since(start_cycle);
    float final_seconds = (float)final_cycles / (float)freq;

    printf("\r\n[PHASE0] === 0.1 turboSPOT endurance -- RESULTS ===\r\n");
    printf("[PHASE0] Duration: %.1f s\r\n", (double)final_seconds);
    printf("[PHASE0] Start clock: %lu Hz\r\n", (unsigned long)freq);
    printf("[PHASE0] Max clock: %lu Hz\r\n", (unsigned long)max_clock);
    printf("[PHASE0] Min clock: %lu Hz\r\n", (unsigned long)min_clock);
    printf("[PHASE0] End clock: %lu Hz\r\n", (unsigned long)get_clock());
    printf("[PHASE0] Throttled: %s", throttled ? "YES" : "NO");
    if (throttled)
    {
        printf(" at t=%llu s", (unsigned long long)((uint64_t)throttle_cycles / freq));
    }
    printf("\r\n");
    printf("[PHASE0] Total MACs: %llu\r\n", (unsigned long long)total_macs);
    printf("[PHASE0] Sustained MMAC/s: %.1f\r\n",
           (double)((double)total_macs / (final_seconds * 1e6)));

    uint32_t mmac_class = (uint32_t)((double)total_macs / (final_seconds * 1e6));
    if (mmac_class > 150)
    {
        printf("[PHASE0] GATE: > 150 MMAC/s -- full model IN SCOPE\r\n");
    }
    else if (mmac_class >= 80)
    {
        printf("[PHASE0] GATE: 80-150 MMAC/s -- 600K model only\r\n");
    }
    else
    {
        printf("[PHASE0] GATE: < 80 MMAC/s -- STOP, architecture must shrink\r\n");
    }

    if (throttled)
    {
        printf("\r\n[PHASE0] *** turboSPOT throttled at %llu s. "
               "Sustained 96 MHz is the design baseline. ***\r\n",
               (unsigned long long)((uint64_t)throttle_cycles / freq));
    }

    set_perf("LOW (96 MHz baseline)", NSX_PERF_LOW);
    return true;
}

bool phase0_run_all(void)
{
    printf("\r\n\r\n");
    printf("================================================================\r\n");
    printf(" MicroZip-SVDF Phase 0 -- Feasibility Measurements\r\n");
    printf(" Target: Apollo510D Lite @ Cortex-M55 + Helium/MVE\r\n");
    printf("================================================================\r\n\r\n");

    cycle_init();
    nsx_itm_printf_enable();

    printf("[PHASE0] DWT cycle counter enabled\r\n");
    printf("[PHASE0] NS_CMSIS_NN_VERSION = %u.%u.%u\r\n",
           (unsigned int)NS_CMSIS_NN_VERSION_MAJOR,
           (unsigned int)NS_CMSIS_NN_VERSION_MINOR,
           (unsigned int)NS_CMSIS_NN_VERSION_PATCH);

    report_clock();

    phase0_turbospot();

    printf("\r\n");
    phase0_kernels_at_perf("HIGH (turbo)", NSX_PERF_HIGH);
    printf("\r\n");
    phase0_kernels_at_perf("LOW (96 MHz)", NSX_PERF_LOW);

    printf("\r\n");
    printf("================================================================\r\n");
    printf(" Phase 0 complete -- see reports/phase0_kernels.md and\r\n");
    printf(" reports/phase0_clock.md for the formatted results.\r\n");
    printf("================================================================\r\n");

    return true;
}
