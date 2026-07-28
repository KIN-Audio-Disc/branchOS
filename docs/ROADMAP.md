# Firmware Roadmap — Apollo510D Lite

Last updated: 2026-07-28
Target: Cortex-M55 @ 96 MHz, MVE/Helium, 1 179 648 B app partition

Legend:  P0 = blocking  |  P1 = core feature  |  P2 = polish

---

## P0 — Blocking (must land before anything else matters)

### 0.1 Audio DSP pipeline

`audio_service.c` today is a shell — it counts DMA interrupts and binds
backends but runs zero sample processing between PDM capture and I2S
playback. CMSIS-DSP is linked but unused.

**What's needed:**

- [ ] **Audio pipeline buffer.** A lock-free double-buffer (or
  cross-task ring) that the I2S DMA ISR consumes while the DSP task
  fills.  The DMA tick is 48 kHz × 128 frames / 2 = ~2.67 ms — tight
  enough that the DSP work lives in a FreeRTOS task, not the ISR.

- [ ] **DSP task.** A FreeRTOS task at `configMAX_PRIORITIES - 2`
  that picks up PDM DMA buffers, runs a processing chain, and writes
  into the I2S DMA output buffer.

- [ ] **Gain stage (first processing block).** `arm_scale_f32` —
  trivial, but it proves the pipeline end-to-end: mic → DSP task →
  speaker.  Everything else stacks on top.

- [ ] **Pipeline API.**  A way to insert/remove processing stages at
  runtime (or at least compile-time) so later blocks don't require
  touching the core loop.  A linked list of `process(pcm_block_t *in,
  pcm_block_t *out)` function pointers is sufficient for P0.

**Blocking reason:**  Without this, the DSP library, the FFT viz, the
EQ, the mixer, every audio feature is dead code.

**Effort:** moderate (2–3 weeks).  The hard part is the DMA-safe
buffer handoff; the CMSIS-DSP calls themselves are one-liners.

### 0.2 MicroZip ASR — training run

The model architecture, executor, decoder, and RTT bridge all work and
have been validated on target at 358.3 MMAC/s.  The weights are
deterministic placeholders — the system streams live audio and
produces well-formed wordpieces that mean nothing.

**What's needed:**

- [ ] **Training dataset.**  The code in `python/train/` expects
  sharded TFRecord-style audio features.  No dataset is checked in
  (audio data is large and licensed).  A recipe or script to
  download + shard LibriSpeech / Common Voice / in-house data is
  P0.

- [ ] **Training run.** `asr_train.py` exists but hasn't been
  invoked end-to-end.  Needs a GPU (or patience) and configuration.
  The student model is an int8 SVDF-600K; the teacher can be any
  floating-point model that produces aligned logits for
  distillation.

- [ ] **Weight export + substitution.**  Trained checkpoint →
  `python/export/weights.py` → `model_weights.c` is one pipeline
  step, but has never been exercised with real weights.

- [ ] **WER baseline.**  Without a test-set measurement there is no
  way to know whether the model works, regresses, or is pure noise.

**Blocking reason:**  The ASR feature is the headline ML workload.
Without trained weights the entire MicroZip subsystem is
infrastructure with no output.

**Effort:** high (dataset acquisition + training time).  The code is
written; the missing piece is running it.

---

## P1 — Core features (complete the product)

### 1.1 Parametric EQ (biquad cascade)

- [ ] Chain of `arm_biquad_cascade_df1_f32` stages implementing
  peaking, low-shelf, high-shelf, low-pass, high-pass filters.
- [ ] Coefficients pre-computed on host or at init time (no runtime
  `sin`/`cos` in the audio task).
- [ ] Bypass-per-band flag for zero-cost passthrough when unused.

### 1.2 Volume / mixing

- [ ] `arm_scale_f32` per-stream gain (master volume).
- [ ] Stereo balance via per-channel scale.
- [ ] Crossfade / ramp between gain changes (envelope to avoid
  zipper noise).

### 1.3 FFT spectroscope for display

- [ ] `arm_rfft_fast_f32` on a windowed audio block.
- [ ] `arm_cmplx_mag_f32` for magnitude spectrum.
- [ ] Feed the result to the display service as a 240-pixel
  bar/line graph (or as raw bins for a WASM sketch).
- [ ] Window selection: Hamming, Hanning, Blackman-Harris via
  `arm_hamming_f32` etc.

### 1.4 MicroZip KWS model training

- [ ] `kws.c` / `kws.h` exist on the microzip branch (keyword
  spotting decoder).  Needs a trained KWS model.
- [ ] The KWS model is smaller than the full ASR model and could
  serve as a "wake word" → gate the full ASR pipeline.

### 1.5 Flash tool production hardening

- [ ] Single-pass partition read and compare (already in progress
  from `test_flash_tool.py` changes).
- [ ] Skip-erase optimization for already-blank sectors.
- [ ] Error recovery: retry on verify failure, fallback on partial
  flash.

---

## P2 — Polish (delight / performance / robustness)

### 2.1 Dynamics processor

- [ ] Hard clipper / limiter: `arm_clip_f32` with attack/release
  envelope.
- [ ] RMS-based compressor: `arm_rms_f32` as side-chain input,
  scaled gain via `arm_scale_f32`.
- [ ] Noise gate: `arm_std_f32` trigger → mute below threshold.
- [ ] Lookahead delay buffer for the limiter (prevent intersample
  peaks).

### 2.2 Convolution reverb (short IR)

- [ ] Room impulse response as a `const float32_t` array in flash.
- [ ] `arm_conv_f32` for wet-path convolution.
- [ ] Dry/wet mix via `arm_add_f32`.
- [ ] IR length limited to ~512 taps (2 KIB @ f32) to fit the
  2.67 ms budget and flash constraint.

### 2.3 GPU-accelerated audio visualization

- [ ] FFT magnitude → NemaGFX blit (bars, waveform, spectrogram).
- [ ] Frame-rate decoupled from audio rate: display at 30 fps,
  average FFT bins between display ticks.
- [ ] WASM API: expose FFT bins to creative-code sketches.

### 2.4 USB Audio Class 2.0

- [ ] TinyUSB UAC2 isif isochronous OUT from a DAW.
- [ ] Requires isochronous PHY validation (marked as not
  hardware-ready in CMakeLists.txt today).
- [ ] Once working: DSP pipeline applies to USB audio input too.

### 2.5 WASM audio API

- [ ] Expose `pcm_block_t` to WASM sketches via the native_mailbox.
- [ ] Let creative-code sketches install their own DSP function
  into the pipeline (with a cycle budget guard).
- [ ] Safe: WASM is sandboxed by WAMR; cycles are limited per
  frame.

### 2.6 CMSIS-DSP FFT for MicroZip frontend

- [ ] The frontend uses a self-contained integer radix-2 FFT to
  stay host-buildable.  Add a compile-time switch
  (`MZ_USE_CMSIS_DSP_FFT`) that substitutes `arm_rfft_fast_f32` or
  `arm_cfft_f32` on target for better MVE throughput.
- [ ] Benchmark both paths; the winner becomes the default.

### 2.7 MicroZip full ASR on-target validation

- [ ] With trained weights: stream live microphone audio through
  the RTT bridge, compare transcript against ground truth.
- [ ] Measure RTF, peak SRAM, tail latency.
- [ ] Gate release on WER ≤ target.

---

## Dependency graph

```
P0.1 Audio pipeline ──────────────────────────────────────────┐
    ├── P1.1 Parametric EQ (biquad cascade)                   │
    ├── P1.2 Volume / mixing                                  │
    ├── P1.3 FFT spectroscope ─── P2.3 GPU audio viz ─── P2.5 WASM API
    ├── P2.1 Dynamics (clipper, compressor, gate)            │
    ├── P2.2 Convolution reverb                               │
    └── P2.4 USB Audio Class 2.0                              │
                                                              │
P0.2 MicroZip training ───────────────────────────────────────┤
    ├── P1.4 KWS model training                               │
    ├── P2.6 CMSIS-DSP FFT in frontend                        │
    └── P2.7 Full ASR on-target validation                    │
                                                              │
P1.5 Flash tool hardening ── (independent, no audio deps)     │
```

## Known constraints that affect all priorities

1. **2.67 ms per DSP tick.**  At 48 kHz / 128 frames, the audio
   task has ~2.67 ms to finish before the next DMA buffer arrives.
   Every processing block must fit.  Budget: FIR filter @ 128 taps ≈
   0.02 ms (MVE); biquad cascade @ 10 bands ≈ 0.005 ms; FFT 256-pt
   ≈ 0.05 ms.  Room for ~20–30 blocks before saturation.

2. **1 179 648 B app partition.**  With BLE reservation the flash
   budget is tight.  CMSIS-DSP's `--gc-sections` drops unused
   kernels, but enabling large features (MFCC tables, large FFT
   twiddle factors) adds fixed overhead.

3. **1210 KiB SRAM.**  The creative runtime (display framebuffer +
   WASM heap + BLE stack) consumes most of it.  The audio DSP
   pipeline should budget < 64 KiB for all buffers + state.

4. **No dynamic allocation.**  The project convention (enforced by
   `ci_no_alloc.sh`) bans `malloc` in the firmware.  All DSP state
   (filter instances, FFT contexts, delay lines) is either static
   or stack-allocated at init.

5. **MicroZip lives on a branch.**  `origin/microzip-svdf-v1.1`
   holds the full ASR pipeline, training code, tokenizer, KWS, and
   notebooks.  Merges to main are scoped per-feature.
