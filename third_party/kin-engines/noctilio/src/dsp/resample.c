/**
 * @file resample.c
 * @brief Noctilio resampler — linear interpolation, from scratch.
 *
 * Streaming linear-interpolation resampler. Supports arbitrary rates in
 * both directions (upsampling with ratio < 1 produces MORE output than
 * input), is allocation-free, and carries a fractional read position across
 * calls so consecutive DMA buffers stay sample-continuous.
 *
 * The phase vocoder (pitch.c) handles the high-quality pitch path.
 *
 * Proprietary — KIN Apollo510D Lite. All rights reserved.
 */

#include "noctilio/noctilio.h"

void noctilio_resample_linear(noctilio_resampler_t *res, const noctilio_stereo_f32_t *in,
                              uint32_t in_frames, noctilio_stereo_f32_t *out, uint32_t out_capacity,
                              uint32_t *out_frames) {
    if (!res || !in || !out || !out_frames)
        return;
    if (res->ratio <= 0.0f) {
        *out_frames = 0;
        return;
    }

    /* Fractional read position in the input stream, carried across calls. */
    float pos = res->position;
    uint32_t written = 0;

    while (written < out_capacity) {
        uint32_t idx = (uint32_t)pos;
        if (idx >= in_frames)
            break; /* input exhausted */

        float frac = pos - (float)idx;
        if (idx + 1 < in_frames) {
            /* Linear interpolation between adjacent frames */
            float inv_frac = 1.0f - frac;
            out[written].left = in[idx].left * inv_frac + in[idx + 1].left * frac;
            out[written].right = in[idx].right * inv_frac + in[idx + 1].right * frac;
        } else {
            /* Last frame — no neighbour to interpolate against */
            out[written] = in[idx];
        }
        written++;
        pos += res->ratio;
    }

    /* Carry the read position into the next call: the surplus beyond this
     * buffer is the offset at which the next contiguous chunk of the input
     * stream continues, so N followed by M frames produce exactly the same
     * samples as N+M frames in one call. If the output capacity was
     * exhausted before the input ran out the phase cannot continue, so it
     * resets. */
    float carry = pos - (float)in_frames;
    res->position = (carry > 0.0f) ? carry : 0.0f;

    *out_frames = written;
}

void noctilio_speed_tape(const noctilio_stereo_f32_t *in, uint32_t in_frames,
                         noctilio_stereo_f32_t *out, uint32_t out_capacity, uint32_t *out_frames,
                         float rate) {
    if (!in || !out || !out_frames || rate <= 0.0f) {
        *out_frames = 0;
        return;
    }

    noctilio_resampler_t res = {.ratio = rate, .position = 0.0f};
    noctilio_resample_linear(&res, in, in_frames, out, out_capacity, out_frames);
}
