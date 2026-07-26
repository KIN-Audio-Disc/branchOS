/* Bit-exactness harness (§2 Phase 2, §8.4 correctness).
 *
 * Drives one ns-cmsis-nn kernel per case against the golden vectors the Python
 * integer reference produced, using the real generated weights. Builds on the
 * host against the generic-C kernel paths, so a divergence is caught before
 * any target time is spent; the same test runs on target to catch MVE-path
 * divergence.
 */

#include <stdio.h>
#include <string.h>

#include "executor.h"
#include "golden.h"
#include "model_graph.h"
#include "model_weights.h"

void mz_test_svdf(const mz_block_t *b, const int8_t *in, int8_t *out);
void mz_test_dw1d(const mz_block_t *b, const int8_t *hist, int8_t *out);
void mz_test_hswish(const mz_block_t *b, const int8_t *in, int8_t *out);
void mz_test_fc_s4(const mz_head_t *h, const int8_t *in, int8_t *out);
void mz_test_mul(const mz_block_t *b, const int8_t *a, const int8_t *c, int8_t *out);
void mz_test_add(const mz_block_t *b, const int8_t *a, const int8_t *c, int8_t *out);
void mz_test_relu(const mz_block_t *b, const int8_t *in, int8_t *out);

static int8_t actual[MZ_VOCAB_SIZE];

static int compare(const mz_golden_case_t *c, const char *label)
{
    int bad = 0;
    for (int32_t i = 0; i < c->expected_len; ++i)
    {
        if (actual[i] != c->expected[i])
        {
            if (bad < 4)
            {
                printf("    [%3d] expected %4d, got %4d\n", i, c->expected[i], actual[i]);
            }
            ++bad;
        }
    }
    printf("  %-24s %-8s %s (%d/%d mismatched)\n", label, c->name, bad ? "FAIL" : "ok", bad,
           c->expected_len);
    return bad;
}

int main(void)
{
    printf("MicroZip bit-exactness: %s, %d cases\n", MZ_MODEL_NAME, MZ_GOLDEN_CASE_COUNT);
    if (!mz_executor_init())
    {
        printf("FATAL: scratch requirement exceeds MZ_MAX_NN_SCRATCH_BYTES (%d)\n",
               mz_executor_max_scratch());
        return 2;
    }

    int failures = 0;
    for (int32_t i = 0; i < MZ_GOLDEN_CASE_COUNT; ++i)
    {
        const mz_golden_case_t *c = &mz_golden_cases[i];
        const mz_block_t *b = c->block_index >= 0 ? &mz_blocks[c->block_index] : NULL;
        memset(actual, 0, sizeof(actual));

        switch (c->kind)
        {
        case MZ_CASE_SVDF_S8:
            memcpy(b->state, c->state, (size_t)(b->units * b->rank * b->memory));
            mz_test_svdf(b, c->input, actual);
            failures += compare(c, "arm_svdf_s8");
            break;
        case MZ_CASE_SVDF_S16:
            memcpy(b->state, c->state, (size_t)(b->units * b->rank * b->memory) * 2u);
            mz_test_svdf(b, c->input, actual);
            failures += compare(c, "arm_svdf_state_s16_s8");
            break;
        case MZ_CASE_DW1D:
            mz_test_dw1d(b, c->input, actual);
            failures += compare(c, "arm_depthwise_wrapper_s8");
            break;
        case MZ_CASE_HSWISH:
            mz_test_hswish(b, c->input, actual);
            failures += compare(c, "arm_hard_swish_precise_s8");
            break;
        case MZ_CASE_MUL:
            mz_test_mul(b, c->input, &c->input[b->units], actual);
            failures += compare(c, "arm_elementwise_mul_s8");
            break;
        case MZ_CASE_ADD:
            mz_test_add(b, c->input, &c->input[b->d_model], actual);
            failures += compare(c, "arm_elementwise_add_s8");
            break;
        case MZ_CASE_RELU:
            mz_test_relu(b, c->input, actual);
            failures += compare(c, "arm_relu_generic_s8");
            break;
        case MZ_CASE_FC_S4:
            mz_test_fc_s4(&mz_ctc_head, c->input, actual);
            failures += compare(c, "arm_fully_connected_s4");
            break;
        }
    }

    printf("max scratch observed: %d bytes\n", mz_executor_max_scratch());
    printf("%s\n", failures ? "BIT-EXACTNESS: FAIL" : "BIT-EXACTNESS: PASS");
    return failures ? 1 : 0;
}
