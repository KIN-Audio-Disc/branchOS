/* Application glue: audio ring -> frontend -> executor -> decoder (§8.3).
 *
 * The board's audio driver calls mz_app_push_pcm() from the DMA completion
 * handler; everything downstream runs on the ASR task. No allocation, no
 * external storage access on the inference path (§8.4).
 */

#include "microzip_app.h"

#include <string.h>

#include "executor.h"
#include "frontend.h"
#include "prefix_beam.h"

/* One hop of slack over the frame length so a late task wake-up cannot drop a
 * hop; overflow is counted rather than silently wrapping. */
#define PCM_RING (MZ_FRAME_LEN + 4 * MZ_FRAME_HOP)

static int16_t pcm_ring[PCM_RING];
static int32_t pcm_write;
static int32_t pcm_filled;
static int8_t features[MZ_MEL_BINS];

static mz_frontend_t fe;
static mz_decoder_t dec;
static mz_app_stats_t stats;

/* Small ring of encoder outputs, drained by the keyword decoder. Four is
 * enough: one mz_app_service() call consumes at most a few hops of audio. */
#define ENCODER_RING 4
static mz_app_encoder_out_t encoder_ring[ENCODER_RING];
static int32_t encoder_write;
static int32_t encoder_read;

static void push_encoder(const mz_encoder_out_t *enc)
{
    mz_app_encoder_out_t *slot = &encoder_ring[encoder_write % ENCODER_RING];
    slot->classes = MZ_VOCAB_SIZE;
    memcpy(slot->logits, enc->logits, (size_t)MZ_VOCAB_SIZE);
    memcpy(slot->endpoint, enc->endpoint,
           (size_t)(MZ_ENDPOINT_CLASSES < 8 ? MZ_ENDPOINT_CLASSES : 8));
    ++encoder_write;
    if (encoder_write - encoder_read > ENCODER_RING)
    {
        encoder_read = encoder_write - ENCODER_RING; /* drop oldest */
    }
}

bool mz_app_take_encoder(mz_app_encoder_out_t *out)
{
    if (encoder_read == encoder_write)
    {
        return false;
    }
    *out = encoder_ring[encoder_read % ENCODER_RING];
    ++encoder_read;
    return true;
}

bool mz_app_init(void)
{
    memset(pcm_ring, 0, sizeof(pcm_ring));
    memset(&stats, 0, sizeof(stats));
    encoder_write = 0;
    encoder_read = 0;
    pcm_write = 0;
    pcm_filled = 0;
    mz_frontend_init(&fe);
    mz_decoder_init(&dec);
    return mz_executor_init();
}

void mz_app_push_pcm(const int16_t *samples, int32_t count)
{
    for (int32_t i = 0; i < count; ++i)
    {
        pcm_ring[pcm_write] = samples[i];
        pcm_write = (pcm_write + 1) % PCM_RING;
        if (pcm_filled < PCM_RING)
        {
            ++pcm_filled;
        }
        else
        {
            ++stats.dropped_samples; /* the ASR task is not keeping up */
        }
    }
}

int32_t mz_app_service(char *emitted, int32_t cap)
{
    static int16_t frame[MZ_FRAME_LEN];
    int32_t written = 0;

    if (emitted != NULL && cap > 0)
    {
        emitted[0] = '\0';
    }

    while (pcm_filled >= MZ_FRAME_LEN)
    {
        /* Copy one 25 ms analysis frame out of the ring, then advance by one
         * 10 ms hop -- the frames overlap, so the hop is what is consumed. */
        int32_t start = (pcm_write - pcm_filled + PCM_RING) % PCM_RING;
        for (int32_t i = 0; i < MZ_FRAME_LEN; ++i)
        {
            frame[i] = pcm_ring[(start + i) % PCM_RING];
        }
        pcm_filled -= MZ_FRAME_HOP;
        ++stats.frames;

        mz_frontend_frame(&fe, frame, features);

        mz_encoder_out_t enc;
        if (!mz_executor_step(features, &enc))
        {
            continue;
        }
        ++stats.encoder_steps;
        push_encoder(&enc);

#if !MZ_IS_KWS
        mz_decoder_step(&dec, enc.logits, enc.endpoint);
#endif

#if !MZ_IS_KWS
        if (emitted != NULL && written < cap - 1)
        {
            written += mz_decoder_commit(&dec, emitted + written, cap - written);
        }
        if (mz_decoder_endpointed(&dec))
        {
            ++stats.endpoints;
        }
#endif
    }
    return written;
}

bool mz_app_note_complete(void) { return mz_decoder_endpointed(&dec); }

int32_t mz_app_note_text(char *out, int32_t cap) { return mz_decoder_text(&dec, out, cap); }

void mz_app_begin_note(void)
{
    mz_decoder_init(&dec);
    mz_frontend_init(&fe);
    (void)mz_executor_init();
}

const mz_app_stats_t *mz_app_stats(void) { return &stats; }

void mz_app_reset_stats(void)
{
    memset(&stats, 0, sizeof(stats));
    /* The encoder ring is per-run state too: leaving slots queued from the
     * previous run feeds the decoder logits computed from other audio. */
    encoder_write = 0;
    encoder_read = 0;
}
