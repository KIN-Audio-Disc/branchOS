/* Host-driven ASR bridge -- target half.
 *
 * Wire format on the RTT channels (see rtt_bridge.h):
 *   down[0] mzpcm : raw int16 LE PCM, 16 kHz mono, free-running
 *   down[1] mzctl : single-byte commands, mz_rtt_cmd_t
 *   up[0]   mztxt : newline-terminated ASCII, one record per line
 *
 * Records the host understands:
 *   RDY  <model> vocab=<n> sr=<hz> clk=<hz>
 *   TXT  <newly committed text>          (may arrive many times per note)
 *   EOT  <full note text>                (endpointer fired)
 *   STAT samples=.. frames=.. steps=.. drops=.. cyc/step=.. rtf=..
 *   CLK  <hz>
 *
 * The real-time factor is the honest measurement here: cycles spent inside
 * the pipeline divided by cycles of audio consumed. RTF < 1.0 means the
 * Apollo510D Lite keeps up with the microphone at the clock currently set.
 */

#include "mz_bridge.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* am_mcu_apollo.h first: it defines IRQn_Type and __DSP_PRESENT, which
 * core_cm55.h needs and refuses to be included without. */
#include "am_mcu_apollo.h"
#include "microzip_app.h"
#include "frontend_tables.h"
#include "model_graph.h"
#include "nsx_system.h"
#include "rtt_bridge.h"

#if MZ_IS_KWS
#include "kws.h"
static mz_kws_t g_kws;
#endif

#define PCM_CHUNK_SAMPLES 160 /* one 10 ms hop */
#define TEXT_CAP 512

static int16_t pcm_chunk[PCM_CHUNK_SAMPLES];
static char text_buf[TEXT_CAP];
static char line[TEXT_CAP + 128];

static uint64_t g_busy_cycles;
static uint64_t g_samples;
static uint32_t g_notes;

static void cycle_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    DWT->CYCCNT = 0;
}

static uint64_t cycle_since(uint32_t start)
{
    const uint32_t now = DWT->CYCCNT;
    return (now < start) ? (uint64_t)(UINT32_MAX - start + now + 1u) : (uint64_t)(now - start);
}

static uint32_t core_clock(void)
{
    SystemCoreClockUpdate();
    return SystemCoreClock;
}

static void emit(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void emit(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    const int n = vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (n > 0)
    {
        mz_rtt_write(line, (uint32_t)((size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1));
    }
}

static void emit_stats(void)
{
    const mz_app_stats_t *s = mz_app_stats();
    const uint32_t clk = core_clock();

    /* Cycles per encoder step, and RTF = busy time / audio time. */
    const uint32_t cyc_per_step =
        s->encoder_steps ? (uint32_t)(g_busy_cycles / s->encoder_steps) : 0u;
    const uint64_t audio_cycles = g_samples ? (g_samples * clk) / MZ_SAMPLE_RATE : 1u;
    const uint32_t rtf_milli = (uint32_t)((g_busy_cycles * 1000u) / audio_cycles);

    emit("STAT samples=%lu frames=%lu steps=%lu notes=%lu drops=%lu msgdrop=%lu "
         "cyc_step=%lu rtf=%lu.%03lu clk=%lu\n",
         (unsigned long)g_samples, (unsigned long)s->frames, (unsigned long)s->encoder_steps,
         (unsigned long)g_notes, (unsigned long)s->dropped_samples,
         (unsigned long)mz_rtt_dropped_messages(), (unsigned long)cyc_per_step,
         (unsigned long)(rtf_milli / 1000u), (unsigned long)(rtf_milli % 1000u),
         (unsigned long)clk);
}

static void finish_note(void)
{
    mz_app_note_text(text_buf, TEXT_CAP);
    emit("EOT %s\n", text_buf);
    ++g_notes;
    emit_stats();
    mz_app_begin_note();
}

void mz_bridge_run(void)
{
    cycle_init();
    mz_rtt_init();

    if (!mz_app_init())
    {
        /* The only way this fails is a scratch requirement above the compiled
         * cap -- a build defect, so say so rather than limping on. */
        emit("ERR executor init failed: scratch above MZ_MAX_NN_SCRATCH_BYTES\n");
        printf("[MZ] executor init FAILED\r\n");
        for (;;)
        {
        }
    }

#if MZ_IS_KWS
    mz_kws_init(&g_kws);
#endif

    printf("[MZ] ASR bridge up: %s, vocab %u, RTT control block at %p\r\n", MZ_MODEL_NAME,
           (unsigned int)MZ_VOCAB_SIZE, (void *)mz_rtt_control_block());

    emit("RDY %s vocab=%u sr=%u clk=%lu\n", MZ_MODEL_NAME, (unsigned int)MZ_VOCAB_SIZE,
         (unsigned int)MZ_SAMPLE_RATE, (unsigned long)core_clock());

    for (;;)
    {
        uint8_t cmd;
        while (mz_rtt_ctl_read(&cmd))
        {
            switch ((mz_rtt_cmd_t)cmd)
            {
            case MZ_CMD_RESET:
                mz_app_begin_note();
                /* Reset the frame/step counters with the cycle counter:
                 * cyc_step divides one by the other, so resetting only the
                 * numerator understates it on every run after the first. */
                mz_app_reset_stats();
#if MZ_IS_KWS
                /* The smoothing window and refractory counter are run state.
                 * Carrying them over means a run starts mid-decision with
                 * eight steps of the previous run's audio still in the sum. */
                mz_kws_init(&g_kws);
#endif
                g_busy_cycles = 0;
                g_samples = 0;
                g_notes = 0;
                emit("RDY reset\n");
                break;
            case MZ_CMD_STATS:
                emit_stats();
                break;
            case MZ_CMD_FLUSH:
                finish_note();
                break;
            case MZ_CMD_CALIB:
                emit("CLK %lu\n", (unsigned long)core_clock());
                break;
            default:
                break;
            }
        }

        const uint32_t got = mz_rtt_pcm_read(pcm_chunk, sizeof(pcm_chunk));
        if (got < sizeof(int16_t))
        {
            continue;
        }
        const uint32_t samples = got / sizeof(int16_t);
        g_samples += samples;

        const uint32_t t0 = DWT->CYCCNT;
        mz_app_push_pcm(pcm_chunk, (int32_t)samples);
        const int32_t written = mz_app_service(text_buf, TEXT_CAP);
        g_busy_cycles += cycle_since(t0);

#if MZ_IS_KWS
        /* Keyword mode: the app's CTC path is bypassed entirely -- the encoder
         * output goes straight to the keyword decision layer. */
        (void)written;
        mz_app_encoder_out_t enc;
        while (mz_app_take_encoder(&enc))
        {
            mz_kws_result_t hit;
            if (mz_kws_step(&g_kws, enc.logits, &hit))
            {
                emit("KEY %s score=%ld margin=%ld\n", hit.label,
                     (long)hit.score, (long)hit.margin);
            }
        }
#else
        if (written > 0)
        {
            emit("TXT %s\n", text_buf);
        }
        if (mz_app_note_complete())
        {
            finish_note();
        }
#endif
    }
}
