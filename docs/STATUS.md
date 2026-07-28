# Firmware & Model Status

Last updated: 2026-07-28

## Platform

| Property | Value |
|---|---|
| SoC | Apollo510L (Cortex-M55, Armv8.1-M) |
| Toolchain | arm-none-eabi-gcc 15.2.rel1 |
| Extensions | MVE/Helium (`__ARM_FEATURE_MVE=3`), DSP (`__ARM_FEATURE_DSP=1`), FPU |
| SIMD width | 128-bit (MVE), 4×f32 / 8×i16 / 16×i8 |
| FP16 | Hardware half-float via MVE |
| SRAM | 1210 KiB BSS budget (creative runtime build), 1210 KiB (bridge build) |
| Flash | 336 KiB text, 19 KiB data (current build) |
| App partition | 1 179 648 B (with BLE flash reservation) |

## Firmware Map

### DSP library — CMSIS-DSP v1.17.1 [`modules/ns-cmsis-dsp/`]

| Status | Component | Groups compiled | Notes |
|---|---|---|---|
| **DONE** | Library integrated | All 16 groups | `nsx::cmsis_dsp` linked; unused functions discarded by `--gc-sections` |
| **DONE** | MVE acceleration | Compiler auto-vectorizes; MVE intrinsics available | `__ARM_FEATURE_MVE=3` via `-mcpu=cortex-m55` (GCC 15.2) |
| DONE | FIR filters | `arm_fir_f32/q31/q15/q7` | Helium-optimized paths auto-selected |
| DONE | Biquad filters | `arm_biquad_cascade_df1/df2T_f32`, q31, q15 | DF1 + DF2T transposed forms |
| DONE | FFT | `arm_cfft_f32/q31/q15`, `arm_rfft_fast_f32/f64/f16` | Radix-4, mixed-radix; MVE-optimized |
| DONE | MFCC | `arm_mfcc_f32/q31/q15/f16` | Mel-frequency cepstral coefficients |
| DONE | Basic math | add, sub, mult, scale, abs, negate, offset, clip, dot_prod | All f32/q31/q15/q7/u8 variants |
| DONE | Statistics | max, min, mean, RMS, std, variance | Audio metering |
| DONE | Window functions | Hamming, Hanning, Blackman, etc. | For FFT pre-processing |
| DONE | Support | copy, fill, convert, float-to-fixed, etc. | |
| PENDING | Application audio pipeline | No DSP processing in audio_service.c yet | Audio is passthrough PDM→I2S |

### Neural network — CMSIS-NN (ns-cmsis-nn)

| Status | Component | Groups compiled | Notes |
|---|---|---|---|
| **DONE** | Library integrated | 8 groups (activation, basicmath, convolution, fullyconnected, svd, nnsupport, transpose, softmax) | `nsx::cmsis_nn` linked |
| **DONE** | MVE acceleration | `ARM_MATH_AUTOVECTORIZE` enables Helium C paths | Inline DSP asm disabled to avoid register conflict with MVE |

### MicroZip ASR — on `microzip-svdf-v1.1` branch only

This branch contains the KIN foundation only. The ASR pipeline lives at
`origin/microzip-svdf-v1.1`: frontend, executor, decoder, RTT bridge,
Phase 0 validated at 358.3 MMAC/s, training code, keyword spotting.
Trained weights and WER baseline are pending.

### Audio pipeline [`src/audio_service.c`]

| Component | Status | Notes |
|---|---|---|
| PDM capture (I2S) | **DONE** | DMA-based, via nsx-audio module |
| I2S codec output | **DONE** | External codec bindings |
| MP3 backend | **DONE** | Software MP3 decoder |
| **DSP processing** (FIR, EQ, biquad, volume, mixer, limiter) | **PENDING** | No processing pipeline between capture and output yet |
| GPU-accelerated FFT visualization | **PENDING** | Display service exists, no audio viz |

### Other subsystems

| Component | Status | Notes |
|---|---|---|
| BLE (Cordio) | DONE | GATT stack, KDP transport |
| NemaGFX GPU | DONE | 2D GPU rendering |
| WASM (WAMR) | DONE | Creative-code runtime |
| TinyUSB MSC | DONE | eMMC as USB drive |
| FreeRTOS | DONE | Scheduler, tasks for audio/display/BLE/WASM |

## Training Status

All ASR training work lives on `origin/microzip-svdf-v1.1`. This branch
is focused on the KIN music player and audio DSP pipeline.

## Known Issues

1. CMSIS-NN `ARM_MATH_AUTOVECTORIZE` is forced ON because MVE register pressure makes the hand-tuned DSP inline asm (`arm_nn_mat_mul_core_4x_s8.c`) unbuildable under MVE. GCC auto-vectorizes the C path with Helium instructions instead — functional, but the hand-tuned path may be more efficient.
2. Audio pipeline (`audio_service.c`) has no DSP processing — it is pure I/O passthrough between PDM capture and I2S playback. This is the P0 blocker.
