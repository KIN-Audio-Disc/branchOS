# CMSIS meter seam (`src/dsp_engine.h`, `src/dsp_meter.c`)

The meter/analysis contract runs on device through the one admitted DSP
facade, without the noctilio spectrogram engine, codecs, transport, dr_mp3 or
any vendored byte edit. The gain call path is unchanged: the same signature
and the same `arm_scale_f32(..., frames * 2u)` multiplication
(`src/dsp_engine.c:37`) keep its output byte-compatible. The image's gain
backend stays the build-time `BRANCHOS_DSP_BACKEND` choice (default `cmsis`,
optional `noctilio`); the meter is observational and does not change it.

## API

| Call | Contract |
| --- | --- |
| `dsp_engine_gain_stereo_f32(float *interleaved, uint32_t frames, float gain)` | In-place multiply over `2 * frames` floats; no state, no rejection path. |
| `dsp_engine_meter_reset(dsp_engine_meter_t *state)` | Zeroes accumulators and scratch; a reset state reads as silence. |
| `dsp_engine_meter_push(state, const float *block, uint32_t frames)` | Accumulates one interleaved L/R block. Returns `false` and leaves state untouched for NULL pointers, `frames == 0` or `frames > 256`. |
| `dsp_engine_meter_rms_dbfs(state)` | `10*log10(mean(L^2,R^2))`; finite floor `-120 dBFS` on silence, never NaN. |
| `dsp_engine_meter_peak_l/r(state)` | Peak absolute sample magnitude per channel; zero on silence. |
| `dsp_engine_meter_correlation(state)` | `sum(L*R)/sqrt(sum(L^2)*sum(R^2))`, clamped to `[-1,1]`; zero on silence. |

`block` is interleaved stereo f32 (`L0, R0, L1, R1, ...`); `frames` is a
FRAME count, not a sample count.

## State and allocation

`dsp_engine_meter_t` is exactly **2072 bytes**
(`2 * 256 * 4` scratch + `5 * 4` accumulators + one `uint32_t` frame count),
asserted by `_Static_assert` in `tests/test_dsp_meter_gain.c`. The caller owns
the state; there is no heap, no `malloc`, no static instance, no dynamic
allocation and no unbounded buffer. Gain backend choice is a compile-time
fact (`BRANCHOS_DSP_BACKEND=cmsis` defines `BRANCHOS_DSP_BACKEND_CMSIS=1` in
the image, `CMakeLists.txt:35-46,689`), never a runtime probe;
`DSP_ENGINE_METER_FORCE_SCALAR` is the explicit host-test-only dot fallback.

## CMSIS/MVE path and fallback

`arm_dot_prod_f32` computes both sum-of-squares (self-dot, the
`arm_sqr_f32` equivalent for pinned CMSIS-DSP 1.10, which has no
`arm_sqr_f32`) and the L/R correlation numerator
(`src/dsp_meter.c:24-28,79-81`). The pinned CMSIS sources
`arm_dot_prod_f32.c` and `arm_scale_f32.c` are compiled in the image source
list (`CMakeLists.txt:679-690`); on Cortex-M55 with `ARM_MATH_MVE_F32` the
library selects its MVE implementation. If the header is unavailable, or
`DSP_ENGINE_METER_FORCE_SCALAR` is defined, the same sums run as scalar loops
(`src/dsp_meter.c:12-16,31-35`) — host-test-only in this branch.

## Deterministic device-side usage note

The image compiles the facade and meter TUs (`CMakeLists.txt:679-683`). The
real device call site is `audio_player_task()` (`src/audio_player.c:576-580`):
after gain through the facade, the same post-gain `s_f32` block that feeds the
F32→int16 mix/codec path is passed to `dsp_engine_meter_push`. The meter reads
only; codec bytes are unchanged. `audio_player_init()` resets the state
(`src/audio_player.c:357`), and `audio_player_meter_readout()`
(`src/audio_player.c:360-370`, declared in `src/audio_player.h:25-34`) exposes
RMS/peaks/correlation plus the accumulated frame count to a future UI or
diagnostic. No UI change is part of this seam.

The deterministic sequence the device call site mirrors is:

```c
dsp_engine_gain_stereo_f32(block, frames, 0.5f);   /* output path gain */
dsp_engine_meter_reset(&state);                   /* init */
dsp_engine_meter_push(&state, block, frames);     /* observational */
float dbfs = dsp_engine_meter_rms_dbfs(&state);   /* readback */
```

`tests/test_dsp_meter_gain.c` runs that exact sequence on the host with four
frames: after gain `0.5`, `sum(L^2) = sum(R^2) = 0.15625`,
`sum(L*R) = -0.03125`, so RMS is `-14.0823997 dBFS`, peaks are `0.25` and
correlation is `-0.2`. A second gain of `2.0` restores `-8.0617997 dBFS`
with unchanged correlation. The row also asserts gain byte-parity.
`tests/test_audio_player.c:670-708` proves the device call site itself:
frame count advances by 256 per processed block, values stay finite and
non-silent, and `audio_player_init()` returns the readout to the silence
floor. The existing stereo bit-exact passthrough and `test_dsp_meter.c`
gain byte-parity rows remain green.

## Proof boundary

`make ci` proves the host rows (CMSIS, scalar fallback and gain→meter golden),
the Python/Rust suites and, when the pinned Arm toolchain is present, the
firmware build/symbols/size/stack legs. No hardware claim is made here:
flash, J-Link/probe, HIL and on-device measurement are **owner-only**. No
on-device execution was attempted in this branch.
