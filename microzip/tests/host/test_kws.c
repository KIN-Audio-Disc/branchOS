/* Keyword decision layer tests (src/decoder/kws.c).
 *
 * The three failure modes that make a keyword spotter unusable live here, so
 * each gets a test: firing on noise, firing five times for one word, and never
 * firing at all.
 */

#include <stdio.h>
#include <string.h>

#include "kws.h"
#include "model_graph.h"

static mz_kws_t k;
static int8_t frame[MZ_VOCAB_SIZE];

static void set_frame(int cls, int strength)
{
    memset(frame, -20, sizeof(frame));
    if (cls >= 0)
    {
        frame[cls] = (int8_t)strength;
    }
}

static int test_fires_on_confident_word(void)
{
    mz_kws_init(&k);
    mz_kws_result_t hit;
    int fired = 0;
    for (int i = 0; i < 20; ++i)
    {
        set_frame(33, 90); /* "yes" */
        if (mz_kws_step(&k, frame, &hit))
        {
            printf("  fired '%s' score=%d margin=%d at step %d\n",
                   hit.label, (int)hit.score, (int)hit.margin, i);
            ++fired;
        }
    }
    printf("  fires on a confident word: %s (%d detections in 20 steps)\n",
           fired >= 1 ? "ok" : "FAIL", fired);
    return fired >= 1 ? 0 : 1;
}

static int test_refractory(void)
{
    /* One sustained word must not produce a stream of detections. */
    mz_kws_init(&k);
    mz_kws_result_t hit;
    int fired = 0;
    for (int i = 0; i < 40; ++i)
    {
        set_frame(33, 90);
        fired += mz_kws_step(&k, frame, &hit) ? 1 : 0;
    }
    printf("  refractory: %d detections over 40 steps of one held word (%s)\n",
           fired, fired <= 4 ? "ok" : "FAIL");
    return fired <= 4 ? 0 : 1;
}

static int test_silence_never_fires(void)
{
    mz_kws_init(&k);
    mz_kws_result_t hit;
    int fired = 0;
    for (int i = 0; i < 60; ++i)
    {
        set_frame(MZ_VOCAB_SIZE - 1, 80); /* silence class dominant */
        fired += mz_kws_step(&k, frame, &hit) ? 1 : 0;
    }
    printf("  silence never fires: %s (%d detections)\n", fired == 0 ? "ok" : "FAIL", fired);
    return fired == 0 ? 0 : 1;
}

static int test_ambiguous_does_not_fire(void)
{
    /* Two classes neck and neck is exactly when a spotter should stay quiet. */
    mz_kws_init(&k);
    mz_kws_result_t hit;
    int fired = 0;
    for (int i = 0; i < 40; ++i)
    {
        memset(frame, -20, sizeof(frame));
        frame[10] = 40;
        frame[11] = 39;
        fired += mz_kws_step(&k, frame, &hit) ? 1 : 0;
    }
    printf("  ambiguous input stays quiet: %s (%d detections)\n",
           fired == 0 ? "ok" : "FAIL", fired);
    return fired == 0 ? 0 : 1;
}

int main(void)
{
    int rc = 0;
    printf("keyword decision layer (%s, %d classes)\n", MZ_MODEL_NAME, MZ_VOCAB_SIZE);
    rc |= test_fires_on_confident_word();
    rc |= test_refractory();
    rc |= test_silence_never_fires();
    rc |= test_ambiguous_does_not_fire();
    printf("%s\n", rc ? "KWS TESTS: FAIL" : "KWS TESTS: PASS");
    return rc ? 1 : 0;
}
