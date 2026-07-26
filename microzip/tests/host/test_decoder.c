/* Decoder and frontend host tests (§3 tests/host, §8.4 decoder criteria).
 *
 * No kernels are linked here -- the decoder is deliberately independent of the
 * NN backend so it can be developed and regressed on a laptop.
 */

#include <stdio.h>
#include <string.h>

#include "frontend.h"
#include "prefix_beam.h"

#define FRAMES 40

static int8_t logits[FRAMES * MZ_VOCAB_SIZE];
static mz_decoder_t dec;
static mz_frontend_t fe;

/* A deterministic synthetic posterior stream: a repeating token pattern with
 * blanks between, plus noise, so the beam and greedy paths have something
 * meaningful to disagree about. */
static void make_logits(void)
{
    uint32_t s = 12345u;
    for (int f = 0; f < FRAMES; ++f)
    {
        int8_t *l = &logits[f * MZ_VOCAB_SIZE];
        for (int v = 0; v < MZ_VOCAB_SIZE; ++v)
        {
            s = s * 1664525u + 1013904223u;
            l[v] = (int8_t)((int32_t)((s >> 24) & 0x1F) - 16);
        }
        if (f % 4 == 3)
        {
            l[MZ_TOKEN_BLANK] = 90;
        }
        else
        {
            /* Cycle through a few real word pieces. */
            const int tok = 40 + ((f / 4) % 12);
            l[tok] = 100;
            l[MZ_TOKEN_BLANK] = -20;
        }
    }
}

static int test_beam_vs_greedy(void)
{
    char beam_text[512], greedy_text[512];
    mz_decoder_init(&dec);
    for (int f = 0; f < FRAMES; ++f)
    {
        mz_decoder_step(&dec, &logits[f * MZ_VOCAB_SIZE], NULL);
    }
    mz_decoder_text(&dec, beam_text, sizeof(beam_text));
    mz_decoder_greedy(logits, FRAMES, greedy_text, sizeof(greedy_text));

    printf("  beam  : \"%s\"\n", beam_text);
    printf("  greedy: \"%s\"\n", greedy_text);
    if (beam_text[0] == '\0')
    {
        printf("  FAIL: beam produced no output\n");
        return 1;
    }
    return 0;
}

/* §8.4: committed prefixes are never retracted. */
static int test_commit_monotonic(void)
{
    char chunk[256];
    char accumulated[1024] = {0};
    mz_decoder_init(&dec);
    for (int f = 0; f < FRAMES; ++f)
    {
        mz_decoder_step(&dec, &logits[f * MZ_VOCAB_SIZE], NULL);
        const int32_t n = mz_decoder_commit(&dec, chunk, sizeof(chunk));
        if (n > 0)
        {
            strncat(accumulated, chunk, sizeof(accumulated) - strlen(accumulated) - 1);
        }
    }
    char final_text[1024];
    mz_decoder_text(&dec, final_text, sizeof(final_text));

    /* Every committed character must still be a prefix of the final text
     * (modulo the trailing period the formatter adds at an endpoint). */
    const size_t n = strlen(accumulated);
    int ok = 1;
    for (size_t i = 0, j = 0; i < n; ++i)
    {
        while (j < strlen(final_text) && final_text[j] == ' ' && accumulated[i] != ' ')
        {
            ++j;
        }
        if (j >= strlen(final_text))
        {
            break;
        }
        if (final_text[j] != accumulated[i] && accumulated[i] != ' ')
        {
            ok = 0;
            break;
        }
        ++j;
    }
    printf("  committed: \"%s\"\n", accumulated);
    printf("  retraction check: %s\n", ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

/* §7.4: a long blank run must endpoint. */
static int test_endpoint(void)
{
    int8_t blankish[MZ_VOCAB_SIZE];
    memset(blankish, -30, sizeof(blankish));
    blankish[MZ_TOKEN_BLANK] = 100;
    const int8_t ep[3] = {-10, -10, 60};

    mz_decoder_init(&dec);
    for (int f = 0; f < FRAMES; ++f)
    {
        mz_decoder_step(&dec, &logits[f * MZ_VOCAB_SIZE], NULL);
    }
    for (int f = 0; f < 20 && !mz_decoder_endpointed(&dec); ++f)
    {
        mz_decoder_step(&dec, blankish, ep);
    }
    printf("  endpointed: %s\n", mz_decoder_endpointed(&dec) ? "yes" : "no");
    return mz_decoder_endpointed(&dec) ? 0 : 1;
}

/* Frontend smoke: a 440 Hz tone must produce non-degenerate features. */
static int test_frontend(void)
{
    static int16_t pcm[MZ_FRAME_LEN];
    int8_t feats[MZ_MEL_BINS];
    mz_frontend_init(&fe);
    int nonzero = 0;
    for (int frame = 0; frame < 20; ++frame)
    {
        for (int i = 0; i < MZ_FRAME_LEN; ++i)
        {
            /* Integer square wave at ~500 Hz -- no libm needed. */
            const int t = frame * MZ_FRAME_HOP + i;
            pcm[i] = (int16_t)(((t / 16) % 2) ? 8000 : -8000);
        }
        mz_frontend_frame(&fe, pcm, feats);
        for (int m = 0; m < MZ_MEL_BINS; ++m)
        {
            nonzero += feats[m] != 0;
        }
    }
    printf("  frontend nonzero features: %d\n", nonzero);
    return nonzero > 0 ? 0 : 1;
}

int main(void)
{
    int rc = 0;
    make_logits();
    printf("beam vs greedy (§8.4)\n");
    rc |= test_beam_vs_greedy();
    printf("commit monotonicity (§8.4)\n");
    rc |= test_commit_monotonic();
    printf("endpointing (§7.4)\n");
    rc |= test_endpoint();
    printf("frontend (§5)\n");
    rc |= test_frontend();
    printf("%s\n", rc ? "DECODER TESTS: FAIL" : "DECODER TESTS: PASS");
    return rc;
}
