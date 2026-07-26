# MicroZip-SVDF v1.1 — Build Specification

**Read this file completely before writing any code.**

Standalone, offline, note-style English speech-to-text for the Ambiq Apollo510D Lite,
built on `AmbiqAI/ns-cmsis-nn` (heliaCORE).

This document supersedes both `MicroZip-SVDF ASR v1.0` and `MicroZip-MVE v2026.1`.
It keeps the v1.0 architecture, discards the MVE/Micro-Mamba design entirely, and
corrects three classes of error found in v1.0 (parameter budget, stem shapes, and
several API assumptions). Every `arm_*` signature quoted here was read from
`Include/arm_nnfunctions.h` on `main`, not from memory.

---

## 0. Prime directives

1. **Never invent a kernel name or signature.** Every `arm_*` call must be checked
   against the pinned `Include/arm_nnfunctions.h` in the vendored tree before use.
   §4 lists the verified subset. If you need something outside §4, read the header.
2. **No dynamic allocation after init.** No `malloc`, `free`, `new`, VLA, or
   `alloca` in any file under `src/`. This is enforced by a CI grep, not by review.
3. **Phase gates are hard.** Do not begin Phase N+1 until Phase N's acceptance
   criteria are met and recorded in `reports/`. Phase 0 in particular can invalidate
   the whole architecture; if it fails, stop and report rather than proceeding.
4. **Every number in this spec is a hypothesis until measured on target.**
   Replace estimates with generated artifacts (`memory_report.json`,
   `operator_report.json`, `timing_report.json`) as soon as they exist.
5. **The reference implementation is Python.** The C build must be bit-exact against
   it, layer by layer. When they disagree, the Python integer reference is right until
   proven otherwise.

---

## 1. Target and constraints

| Item | Value | Source |
|---|---|---|
| SoC | Apollo510D Lite (Apollo5 family) | Ambiq product page |
| CPU | Arm Cortex-M55 + Helium/MVE | — |
| Base clock | **96 MHz** | Ambiq Apollo510 Lite series page |
| Boost clock | 192 / 250 MHz **turboSPOT** | Ambiq Apollo510 Lite series page |
| NVM | 2 MB | Ambiq Apollo510 Lite series page |
| SRAM | 2 MB | Ambiq Apollo510 Lite series page |
| Helium throughput | up to 8 MACs/cycle | Ambiq Apollo510 announcement |
| Kernel backend | `ns-cmsis-nn` / heliaCORE, pinned revision | — |
| Runtime | custom static executor (not TFLM) | — |
| Arithmetic | integer only; float API disabled | — |
| Connectivity | none; fully offline | — |

> **The 250 MHz assumption in v1.0 was wrong.** 250 MHz is turboSPOT, a boost mode.
> The sustained baseline is 96 MHz. An always-on ASR workload cannot be budgeted
> against boost clock without measuring the sustained duty cycle first. This is
> Phase 0.

---

## 2. Phase gates

### Phase 0 — Feasibility (no model code)

**Nothing else starts until this completes.** Three measurements decide whether the
full-size model is reachable, whether only the 600K model is reachable, or whether
the design needs rethinking.

**0.1 — turboSPOT sustained behaviour.**
Write a bare-metal loop that runs a representative MVE int8 matmul continuously for
10 minutes at the highest clock the SDK will grant. Record: achieved clock over time,
whether the SoC throttles back to 96 MHz, thermal behaviour, and current draw.
Output → `reports/phase0_clock.md`.

**0.2 — Kernel microbenchmarks.**
Benchmark, on target, at both 96 MHz and turbo, with production flags:

- `arm_svdf_s8` at Stage-B shape (in 144, units 144, rank 1, memory 24)
- `arm_svdf_s8` at Stage-C shape (in 192, units 192, rank 1, memory 32)
- `arm_svdf_state_s16_s8` at the same two shapes
- `arm_fully_connected_s4` at 192×517 (the CTC head)
- `arm_depthwise_conv_wrapper_s8` at 144 ch / kernel 5
- `arm_convolve_wrapper_s8` at the stem shape (§5.1)
- 512-point real FFT + 64-bin mel + PCEN, one frame

Report cycles/call and derived MMAC/s. Output → `reports/phase0_kernels.md`.

**0.3 — int4 backend reality check.**
`Include/arm_nnfunctions.h` carries this note on `arm_convolve_wrapper_s4_get_buffer_size_mve`:
*"Currently this operator does not have an mve implementation, so dsp will be used."*
The README operator matrix nonetheless lists Conv2D and DepthwiseConv2D int4 as
`Yes` under MVE. These disagree.

Resolve it empirically: build a tiny s4 conv and a tiny `arm_fully_connected_s4`, then
disassemble and confirm whether MVE instructions (`vldrb`, `vmladav`, `vpst`, …) are
present. Output → `reports/phase0_int4.md`.

**Gate criteria.** Proceed to Phase 1 only if the measured effective int8 throughput
at the *sustained* clock exceeds **150 MMAC/s**. Between 80 and 150 MMAC/s, proceed
but build only the 600K model (§9) and treat the full spec as out of scope. Below
80 MMAC/s, stop and report — the architecture needs to shrink further than the
ablation ladder allows.

### Phase 1 — Python integer reference

Full model in PyTorch + a NumPy integer reference that reproduces the exact
arithmetic each `ns-cmsis-nn` kernel performs (including requantization rounding).
No target code yet. Acceptance: reference runs end-to-end on a WAV file and emits a
transcript; every layer has a golden test vector checked into `test_vectors/`.

### Phase 2 — C executor, 600K model

Static executor, frontend, all kernels wired, greedy decode only. Acceptance:
bit-exact against Phase 1 on every layer; runs in real time on target; no dropped
audio hops over a 30-minute stream.

### Phase 3 — Decoder

CTC prefix beam search, token bigram, bias trie, endpointing, formatting.
Acceptance: §8 criteria.

### Phase 4 — Full model

Only if Phase 0 permitted it and Phase 3's WER justifies the scale-up.

---

## 3. Repository layout

```
microzip/
├─ CLAUDE.md                     ← points at this file; project conventions
├─ third_party/ns-cmsis-nn/      ← vendored, pinned revision (submodule)
├─ python/
│  ├─ model/                     float PyTorch model, QAT wrappers
│  ├─ intref/                    NumPy integer reference (bit-exact target)
│  ├─ export/                    weight packing, C emission, report generation
│  └─ tokenizer/                 unigram wordpiece training + bigram build
├─ src/
│  ├─ frontend/                  DC block, FFT, mel, PCEN, requantize
│  ├─ executor/                  static schedule, buffer arena, layer glue
│  ├─ model/                     generated: weights, quant params, graph
│  ├─ decoder/                   prefix beam, bigram, bias trie, endpointer
│  ├─ format/                    punctuation, capitalization, number merge
│  └─ app/                       audio DMA, ring buffers, main loop
├─ tests/
│  ├─ unit/                      per-layer bit-exactness vs test_vectors/
│  ├─ soak/                      30-min streaming, overflow, no-alloc
│  └─ host/                      decoder tests (host-buildable, no kernels)
├─ reports/                      phase0_*.md, memory_report.json, ...
└─ tools/                        disassembly checks, CI grep rules
```

---

## 4. Verified `ns-cmsis-nn` API surface

Read from `Include/arm_nnfunctions.h` and `Include/arm_nn_types.h` on `main`.
**Re-verify after any revision bump.**

### 4.1 Ambiq fork divergence — read this first

The Ambiq wrapper functions take **two contexts**, not one. Upstream CMSIS-NN code
and any LLM's memory of CMSIS-NN will get this wrong:

```c
arm_cmsis_nn_status arm_convolve_wrapper_s8(const cmsis_nn_context *ctx,
                                            const cmsis_nn_context *weight_sum_ctx,   /* ← Ambiq addition */
                                            const cmsis_nn_conv_params *conv_params,
                                            const cmsis_nn_per_channel_quant_params *quant_params,
                                            const cmsis_nn_dims *input_dims,  const int8_t *input_data,
                                            const cmsis_nn_dims *filter_dims, const int8_t *filter_data,
                                            const cmsis_nn_dims *bias_dims,   const int32_t *bias_data,
                                            const cmsis_nn_dims *output_dims, int8_t *output_data);

arm_cmsis_nn_status arm_depthwise_conv_wrapper_s8(const cmsis_nn_context *ctx,
                                                  const cmsis_nn_context *weight_sum_ctx,  /* ← Ambiq addition */
                                                  const cmsis_nn_dw_conv_params *dw_conv_params,
                                                  const cmsis_nn_per_channel_quant_params *quant_params,
                                                  const cmsis_nn_dims *input_dims,  const int8_t *input_data,
                                                  const cmsis_nn_dims *filter_dims, const int8_t *filter_data,
                                                  const cmsis_nn_dims *bias_dims,   const int32_t *bias_data,
                                                  const cmsis_nn_dims *output_dims, int8_t *output_data);
```

There is also a `arm_depthwise_convolve_weight_sum()` helper for precomputing the
weight-sum buffer. Since our weights are constant, **precompute weight sums offline at
export time** and hold them in NVM rather than recomputing per call.

### 4.2 SVDF — the core operator

```c
/* int8 state */
arm_cmsis_nn_status arm_svdf_s8(const cmsis_nn_context *ctx,          /* 3 contexts */
                                const cmsis_nn_context *input_ctx,
                                const cmsis_nn_context *output_ctx,
                                const cmsis_nn_svdf_params *svdf_params,
                                const cmsis_nn_per_tensor_quant_params *input_quant_params,
                                const cmsis_nn_per_tensor_quant_params *output_quant_params,
                                const cmsis_nn_dims *input_dims,            const int8_t  *input_data,
                                const cmsis_nn_dims *state_dims,                  int8_t  *state_data,
                                const cmsis_nn_dims *weights_feature_dims,  const int8_t  *weights_feature_data,
                                const cmsis_nn_dims *weights_time_dims,     const int8_t  *weights_time_data,
                                const cmsis_nn_dims *bias_dims,             const int32_t *bias_data,
                                const cmsis_nn_dims *output_dims,                 int8_t  *output_data);

/* int16 state — 2 contexts, and weights_time is int16 */
arm_cmsis_nn_status arm_svdf_state_s16_s8(const cmsis_nn_context *input_ctx,
                                          const cmsis_nn_context *output_ctx,
                                          const cmsis_nn_svdf_params *svdf_params,
                                          const cmsis_nn_per_tensor_quant_params *input_quant_params,
                                          const cmsis_nn_per_tensor_quant_params *output_quant_params,
                                          const cmsis_nn_dims *input_dims,           const int8_t  *input_data,
                                          const cmsis_nn_dims *state_dims,                 int16_t *state_data,
                                          const cmsis_nn_dims *weights_feature_dims, const int8_t  *weights_feature_data,
                                          const cmsis_nn_dims *weights_time_dims,    const int16_t *weights_time_data,
                                          const cmsis_nn_dims *bias_dims,            const int32_t *bias_data,
                                          const cmsis_nn_dims *output_dims,                int8_t  *output_data);

typedef struct {
    int32_t rank;
    int32_t input_offset;
    int32_t output_offset;
    cmsis_nn_activation input_activation;
    cmsis_nn_activation output_activation;
} cmsis_nn_svdf_params;
```

**Consequences that drive the architecture:**

- `weights_feature` is **int8 and cannot be packed to int4.** It is the single
  largest weight tensor in the model. §6 is designed around this.
- Quantization is **per-tensor only** for both input and output. Per-channel SVDF
  scales are not available; QAT must reflect that.
- The kernel maintains and shifts the state internally. Do not shift it yourself.
- `state_dims` follows TFLM convention: the state holds `memory_size` time steps of
  `units * rank` values.
- The int16-state variant needs int16 `weights_time`, which doubles that tensor.
  It is still much smaller than `weights_feature`, so prefer int16 state for
  Stage C and the bridge if Phase 0 shows the cycle cost is acceptable.

### 4.3 Fully connected

```c
arm_cmsis_nn_status arm_fully_connected_s4(const cmsis_nn_context *ctx,
                                           const cmsis_nn_fc_params *fc_params,
                                           const cmsis_nn_per_tensor_quant_params *quant_params,  /* per-TENSOR only */
                                           const cmsis_nn_dims *input_dims,  const int8_t *input_data,
                                           const cmsis_nn_dims *filter_dims, const int8_t *filter_data,
                                           const cmsis_nn_dims *bias_dims,   const int32_t *bias_data,
                                           const cmsis_nn_dims *output_dims,       int8_t *output_data);
```

Also available: `arm_fully_connected_s8`, `arm_fully_connected_per_channel_s8`,
`arm_fully_connected_wrapper_s8`. If int4 per-tensor quantization costs more than
2 WER points on a given layer, promote that layer to
`arm_fully_connected_per_channel_s8`.

int4 weights are stored **two signed nibbles per byte inside an `int8_t[]`**.
Do not declare an `int4_t` type.

### 4.4 Activations, elementwise, misc

| Need | Verified symbol | Notes |
|---|---|---|
| Hard-Swish | `arm_hard_swish_precise_s8`, `arm_hard_swish_compat_s8` | takes `relu_q3`, `relu_q6`, `prescale`; match to the exporter |
| ReLU6 | **`arm_relu_generic_s8`** with custom bounds | there is **no** `arm_relu6_s8`; `arm_relu6_q7` is a legacy Q7 entry point |
| Residual add | `arm_elementwise_add_s8` *or* `arm_add_s8` | `arm_add_s8` is the dims-aware variant; both exist |
| Gate multiply | `arm_elementwise_mul_s8` | flat `block_size`, no dims |
| Logistic / tanh | `arm_nn_activation_s16` and s8 equivalents | for hard-sigmoid, prefer a fused affine + clamp |
| ArgMax | `arm_argmax_s8` | `int32_t *output_data` |
| Softmax | `arm_softmax_s8`, `arm_softmax_s8_s16` | not needed on the CTC path |
| Pooling | `arm_max_pool_s8`, `arm_avgpool_s8` | — |

### 4.5 Do not use

These appear in the discarded `MicroZip-MVE` document and **do not exist**:

- `arm_depthwise_conv_s16_wrapper` — the real name is `arm_depthwise_conv_wrapper_s16`
- `arm_relu6_s8`
- any 3-argument form of `arm_fully_connected_s8` / `arm_depthwise_conv_wrapper_s8`

And note the dtype convention, which that document inverted: **`_s16` in a conv name
refers to the activation width, not the weight width.** `arm_depthwise_conv_s16`
takes int16 activations, **int8** filters, **int64** bias, and produces int16 output.

### 4.6 Compile-time guard

```c
#include "arm_nn_types.h"
#if !defined(NS_CMSIS_NN)
#  error "MicroZip-SVDF requires Ambiq ns-cmsis-nn / heliaCORE"
#endif
#if NS_CMSIS_NN_VERSION < <PINNED_VERSION>
#  error "ns-cmsis-nn revision older than the validated pin"
#endif
```

Pin the exact revision in the submodule and record it in `reports/`. Do not build
against upstream `ARM-software/CMSIS-NN`: the wrapper signatures differ (§4.1) and
SVDF coverage differs.

---

## 5. Frontend

Fixed-point log-mel + PCEN. A learned raw-waveform frontend is **out of scope for
v1** — it spends model capacity, adds a high-rate convolution, and complicates both
QAT and teacher distillation. Revisit only after a working baseline exists.

```
sample rate     16 000 Hz, mono, signed PCM16
frame length    400 samples (25 ms)
frame hop       160 samples (10 ms)
FFT             512-point real
mel bins        64
output          int8, symmetric, zero-point 0
```

Pipeline: one-pole DC block → optional pre-emphasis (enable only if it improves
validation WER) → Hann window → real FFT (CMSIS-DSP or Ambiq DSP) → int32 power
spectrum → 64 triangular mel bands → PCEN → per-bin running mean with clipped integer
update → symmetric int8 requantization.

PCEN, fixed-point:

```
M_t = (1-s)·M_{t-1} + s·E_t
Y_t = (E_t / (eps + M_t)^alpha + delta)^r - delta^r
```

Approximate the powers with a LUT plus piecewise-linear interpolation. If fixed-point
PCEN is not numerically stable at Phase 1, fall back to log-mel plus running-mean
subtraction and record the decision.

---

## 6. Model architecture

### 6.1 The v1.0 correction

v1.0's block applied a separate int4 expansion FC (`d_model → d_expand`) and then ran
SVDF on `d_expand`. That double-counts: **SVDF's `weights_feature` tensor already *is*
a dense projection** from its input width to `units × rank`. Feeding it the widened
tensor multiplies the one weight matrix that cannot be stored at 4 bits.

Recomputing v1.0 as literally specified:

| Section | v1.0 estimate | Actual |
|---|---:|---:|
| Conv stem | 55–75 KiB | 25 KiB |
| Stage A ×2 | 80–110 KiB | 63 KiB |
| Stage B ×5 | 300–370 KiB | 351 KiB |
| Stage C ×4 | 330–410 KiB | **563 KiB** |
| Context bridge | 80–110 KiB | 105 KiB |
| CTC head | — | 49 KiB |
| **Neural total** | **~990 KiB** | **~1 155 KiB** |

That breaches v1.0's own 1 080 KiB hard limit and its 1 210 KiB acceptance
criterion, before biases and scales. **v1.1 therefore drops the expansion FC** and
lets SVDF do the projection:

| Section | v1.1 |
|---|---:|
| Conv stem | 25 KiB |
| Stage A ×2 | 40 KiB |
| Stage B ×5 | 223 KiB |
| Stage C ×4 | 355 KiB |
| Context bridge (rank 2) | 105 KiB |
| CTC head | 49 KiB |
| **Neural weights** | **~796 KiB** |
| Biases, scales, shifts, weight sums | ~70 KiB |
| **Total** | **~866 KiB** |

The exporter must emit `memory_report.json` with the real figures. If it disagrees
with this table by more than 5%, stop and reconcile before continuing.

### 6.2 Core block (v1.1)

```
x  (d_model, int8)
 ├─► static affine norm            (folded into the next projection offline)
 ├─► causal depthwise Conv1D       int8 weights, kernel k
 ├─► Hard-Swish
 ├─► SVDF                          d_model → units, rank r, memory m   ← the projection
 ├─► gate: FC(d_model → units) s4 → hard sigmoid
 ├─► elementwise multiply
 ├─► FC(units → d_model) s4
 └─► residual add                  (identical scale and zero-point on both branches)
```

Per-block storage: `k·d` (int8 dw) + `units·r·d` (int8 SVDF feature) +
`units·r·m` (int8 or int16 SVDF time) + `d·units/2` (s4 gate) + `units·d/2` (s4 out).

**Kernel policy.** int8 for all convolution and SVDF weights; packed int4 for dense
projections only. Do not put int4 on the convolution path — per §0.3 the s4 conv
wrapper may fall back to DSP.

### 6.3 Stem

Input `[1, 64, T, 1]` int8 (N, freq, time, ch).

| Layer | Op | Kernel | Stride | Out ch | Weights | API |
|---|---|---|---|---|---|---|
| S0 | Conv2D | 5×5 | freq 2, time 2 | 32 | int8 per-channel | `arm_convolve_wrapper_s8` |
| S1 | DepthwiseConv2D | 5×3 | freq 2, time 1 | 32 | int8 | `arm_depthwise_conv_wrapper_s8` |
| S2 | FC (flattened freq×ch → 96) | — | — | 96 | packed int4 | `arm_fully_connected_s4` |

Padding: **SAME on both axes**, causal on time (left-pad only), symmetric on
frequency. With SAME padding, 64 mel bins at stride 2 give 32, then 16.
S2 therefore projects 16×32 = 512 → 96.

> v1.0 stated an S0 output of `[1, 30, T/2, 32]`, which implies VALID frequency
> padding and contradicts its own instruction to pad frequency symmetrically. v1.1
> resolves this to SAME → 32. If you change the padding, change the S2 input width
> to match, and update `operator_report.json`.

Stem output: `[1, 1, T/2, 96]` at 50 Hz.

### 6.4 Encoder stages

| | Stage A | Stage B | Stage C | Bridge |
|---|---|---|---|---|
| Rate | 50 Hz | 25 Hz | 12.5 Hz | 12.5 Hz |
| Blocks | 2 | 5 | 4 | 1 |
| `d_model` | 96 | 144 | 192 | 192 |
| SVDF units | 96 | 144 | 192 | 192 |
| SVDF rank | 1 | 1 | 1, except C3 = 2 | 2 |
| Memory | 16 | 12/16/20/24/24 | 24/32/32/32 | 40 |
| DW kernel | 5 | 5 | 3 | — |
| State dtype | int8 | int8 | **int16** | **int16** |

Stage B uses staggered memory spans (B0=12 … B4=24) so the stack covers a range of
timescales rather than repeating one. At 25 Hz, 24 frames is 960 ms of direct memory;
at 12.5 Hz, 32 frames is 2.56 s, and the bridge's 40 frames is 3.2 s.

Downsamplers between stages: causal depthwise Conv1D kernel 5 stride 2 (int8) →
pointwise projection (packed int4) → Hard-Swish. A→B projects 96→144, B→C 144→192.

Every second Stage-B block may apply a channel shuffle — implement it as an **offline
weight permutation at export time**, never a runtime transpose.

The bridge output feeds the CTC head directly at 12.5 Hz. Do not upsample.

Keep all channel counts a multiple of 16 for MVE lane alignment. Verify by
disassembly that no kernel falls back to a scalar loop.

---

## 7. Output and decoder

### 7.1 Vocabulary

512 unigram wordpieces trained on normalized English note-style text, plus CTC blank,
begin-of-note, end-of-note, unknown/noise, and an optional hesitation token = **517
classes**.

The vocabulary must preserve common whole words, common suffixes, apostrophe forms,
digit fragments, and a complete set of fallback character pieces so any spelling is
representable. A pure grapheme vocabulary is too weak at this model size; 2 000–8 000
tokens makes the head and decoder too expensive.

### 7.2 CTC head

`192 → 517`, packed int4 weights, int32 bias, int8 logits, `arm_fully_connected_s4`.
Packed size 192 × 517 / 2 ≈ 48.5 KiB. No full softmax: take top-k logits and use a
calibrated integer log-probability LUT.

### 7.3 Prefix beam search

Greedy character decoding is the single largest accuracy mistake available here. Use
CTC prefix beam search from the start.

```
beam width          6
top tokens/frame    8
blank pruning       enabled
score precision     int16 or int32
```

Per encoder step: top-8 logits plus blank → integer log-probs → extend blank and
non-blank prefix states → apply token bigram → apply optional bias trie → merge
identical prefixes → keep best 6.

**Token bigram.** Quantized sparse table, 512 tokens, 5–8 average successors, int8
scores, uint16 indices, 80–140 KiB, with a backoff default for unseen transitions.
Not a language model — it mostly fixes wordpiece transitions, apostrophes, suffixes,
spacing, and simple number expressions.

**Bias trie.** Optional static trie in NVM for names, projects, products, places, and
abbreviations. Biases existing wordpiece sequences; must never require retraining.

### 7.4 Endpointing

Auxiliary head on the bridge output: `192 → 3` (speech / short-pause / end-of-note),
int8 or s4. Combine with energy VAD and CTC blank history.

Short pause 300–500 ms; sentence pause 700–1 000 ms; final endpoint 1.2–2.0 s;
keep a 200 ms trailing audio buffer so final consonants are not clipped.

### 7.5 Formatting

Deterministic post-processing only — a neural punctuation model does not fit.
Capitalize the first alphabetic character after an endpoint; append a period at a
final endpoint; optionally append `?` when the 3-class prosody head is confident;
join apostrophe pieces; normalize repeated spaces; merge spoken number patterns;
preserve dictionary acronyms; use user-vocabulary casing where available.
The acoustic model emits lowercase lexical content only.

---

## 8. Memory, scheduling, and acceptance

### 8.1 NVM budget

| Component | Target | Hard limit |
|---|---:|---:|
| Neural weights | 800 KiB | 900 KiB |
| Biases, scales, shifts, weight sums | 70 KiB | 110 KiB |
| Vocabulary and strings | 12 KiB | 20 KiB |
| Token bigram | 80 KiB | 140 KiB |
| Frontend constants and LUTs | 12 KiB | 20 KiB |
| Executor and decoder code | 180 KiB | 260 KiB |
| Audio, board, RTOS, application | 400 KiB | 550 KiB |
| Boot, metadata, reserve | 180 KiB | 280 KiB |
| **Total** | **1 734 KiB** | **2 048 KiB** |

Link with `-ffunction-sections -fdata-sections -Wl,--gc-sections` and LTO, and
exclude unused `ns-cmsis-nn` kernel groups via the Zephyr `CONFIG_NS_CMSIS_NN_*`
symbols or the CMake operator-group options.

### 8.2 SRAM budget

| Component | Target |
|---|---:|
| Audio DMA and PCM rings | 16 KiB |
| FFT / mel / PCEN workspace | 24 KiB |
| Feature ring | 8 KiB |
| Encoder persistent SVDF state | 96 KiB |
| Convolution histories | 16 KiB |
| Activation ping-pong arena | 64 KiB |
| Shared `cmsis_nn_context` scratch | 96 KiB |
| Decoder beams and text buffers | 80 KiB |
| **ASR working set** | **400 KiB** |

```c
alignas(16) static int8_t   activation_a[ACT_A_BYTES];
alignas(16) static int8_t   activation_b[ACT_B_BYTES];
alignas(16) static uint8_t  nn_scratch[MAX_NN_SCRATCH_BYTES];
alignas(16) static uint8_t  weight_sum_scratch[MAX_WEIGHT_SUM_BYTES];
alignas(16) static int8_t   conv_history[CONV_HISTORY_BYTES];
alignas(16) static int16_t  svdf_state_c[SVDF_STATE_C_ELEMENTS];
alignas(16) static int8_t   svdf_state_ab[SVDF_STATE_AB_BYTES];
static decoder_beam_t       decoder_beams[6];
```

`MAX_NN_SCRATCH_BYTES` is the **maximum** over every layer's
`arm_*_get_buffer_size()` result, computed at export time. Do not sum mutually
exclusive scratch buffers. Where a kernel's documentation asks for it, clear scratch
after use — these buffers hold audio-derived intermediates.

Place SVDF state and conv histories in DTCM.

### 8.3 Schedule

At each 10 ms hop: update frontend → on each valid frame run the stem → every 2nd
stem output run Stage A → every 2nd Stage-A output run Stage B → every 2nd Stage-B
output run Stage C and the bridge → CTC head at 12.5 Hz → decoder update → emit
stable prefixes.

Hard real-time: **each 80 ms low-rate interval completes in < 64 ms worst case**, at
the sustained clock established in Phase 0 — not at turbo.

### 8.4 Acceptance criteria

*Correctness*
- Bit-exact against the Python integer reference, every layer.
- 30 minutes of continuous streaming with no state overflow.
- No buffer overrun at maximum note length.
- Zero dynamic allocation after init (CI-enforced).
- No external storage access at any point.

*Performance*
- Neural weights + constants ≤ 1 010 KiB.
- Total image ≤ 2 048 KiB.
- ASR working set ≤ 512 KiB SRAM.
- Worst-case low-rate interval < 64 ms at sustained clock.
- No dropped 10 ms hops.

*Accuracy* — report separately, never as one blended number:

| Condition | Target WER |
|---|---:|
| Clean read speech | ≤ 18% |
| Spontaneous quiet notes | ≤ 25% |
| Noisy near-field notes | ≤ 32% |
| Endpoint deletion rate | < 1% |

*Decoder*
- Beam decoding beats greedy by ≥ 10% relative.
- Bigram improves WER without pushing RTF above 0.8.
- Bias trie improves target-name recall without excessive insertions.
- Committed prefixes are never retracted.

These targets are ambitious for the memory class and depend on strong distillation
and large training data. Treat a miss as information, not failure.

---

## 9. Training

### 9.1 Distillation

A sub-2 MiB recognizer must not be trained from hard transcripts alone. Use a strong
offline teacher to supply normalized transcripts, token posteriors, frame alignments,
confidences, endpoint labels, and optionally hidden-feature targets. The teacher is a
training-time tool and ships nothing.

```
L = L_CTC + 0.50·L_logit_KD + 0.10·L_alignment + 0.10·L_endpoint + 0.02·L_state_range
```

`L_state_range` penalizes SVDF state magnitudes approaching the int8/int16 rails —
it is what makes 30-minute streaming stable.

### 9.2 Sequence

1. Train float32 streaming student.
2. Introduce exact causal chunking and state resets.
3. Train with random note lengths and pauses.
4. Distill logits and alignments.
5. Channel and rank pruning.
6. Quantize activations and conv weights to int8.
7. Quantize dense weights to int4 **last**.
8. Export bit-exact reference vectors.
9. Fine-tune with deployment arithmetic in the loop.
10. Sequence-level fine-tune through the embedded decoder.

### 9.3 Quantization rules

- Symmetric activations, zero-point 0 wherever possible.
- Per-output-channel scales for convolution.
- **Per-tensor only** for `arm_fully_connected_s4` and for SVDF input/output.
- Residual branches share scale and zero-point exactly.
- Fold affine norms into adjacent projection weights offline.
- No runtime division.
- Constrain shifts to the exact ranges the chosen kernels accept.
- Calibrate on clean, noisy, near-field, far-field, accented, and long-note audio.

Keep these int8 if int4 costs more than 2 absolute WER points: stem Conv2D, first
Stage-A projection, all SVDF feature weights (mandatory — int8 only), CTC classifier,
endpoint head.

### 9.4 Data

2 000+ h high-quality labeled, 20 000+ h teacher-pseudo-labeled, 500+ h
dictation-specific. Must include spontaneous notes, fragments, self-corrections,
long and short pauses, numbers/dates/times/units/names, multiple accents, near- and
far-field MEMS mics, reverberation, music/road/keyboard/fan/handling noise, clipped
and low-level audio, and non-speech negatives. Augment online for RIR, gain,
band-limiting, clipping, background noise, and speaking rate.

---

## 10. Export

Artifacts: `model_weights.{c,h}`, `model_quant.{c,h}`, `model_graph.{c,h}`,
`weight_sums.{c,h}`, `tokenizer.{c,h}`, `decoder_bigram.{c,h}`, `test_vectors/`,
`memory_report.json`, `operator_report.json`.

```c
alignas(16) const int8_t  stage_b2_svdf_feature_s8[]  = { /* int8 */ };
alignas(16) const int8_t  stage_b2_svdf_time_s8[]     = { /* int8 */ };
alignas(16) const int8_t  stage_b2_gate_weights_s4[]  = { /* two signed nibbles per byte */ };
alignas(16) const int32_t stage_b2_bias[]             = { /* int32 */ };
alignas(16) const int32_t stage_b2_dw_weight_sums[]   = { /* precomputed, see §4.1 */ };
```

`operator_report.json` must list, per layer: the exact `arm_*` symbol called, all
tensor dims, quantization mode, scratch size, and the backend the disassembler found
(C / DSP / MVE). Any layer reporting a C or DSP backend where MVE was expected is a
build defect.

---

## 11. Build configuration

```
CPU                 cortex-m55
MVE                 enabled
ARM_NN_ENABLE_F32   off
ARM_NN_ENABLE_F16   off
LTO                 enabled
function/data sections + --gc-sections
exceptions / RTTI   disabled
dynamic allocation  disabled (malloc stubs that trap)
optimization        -Ofast default; try -O2 and compare size/speed
```

Never build the kernels at `-O0` without `ARM_MATH_AUTOVECTORIZE` on Helium parts.
Confirm by disassembly that representative kernels contain MVE instructions.

Consider `NN_DISABLE_SPECIALIZATION` during bring-up to validate specialized kernels
against generic paths, then turn it back off.

---

## 12. First milestone: MicroZip-SVDF-600K

Build this before the full model. It exists to validate the *system*, not the accuracy.

```
Stage A     2 × 80 channels
Stage B     4 × 128 channels
Stage C     3 × 160 channels
vocabulary  384 wordpieces
beam        4
neural NVM  ~500–600 KiB
```

It validates the frontend, static scheduler, s4 packing, SVDF state management,
CTC decoder, memory accounting, MVE utilization, QAT export, and on-target WER.
Scale up only after the whole 600K system runs in real time within budget.

---

## 13. Ablation order

If NVM or compute is exceeded, reduce in this order:

1. Stage-C block C3 rank 2 → 1.
2. Bridge rank 2 → 1 (saves ~43 KiB).
3. Stage-B blocks 5 → 4.
4. Stage-B width 144 → 128.
5. Stage-C width 192 → 176.
6. Bigram successors per token.
7. Vocabulary 512 → 384.
8. Beam width 6 → 4.

**Do not remove first:** the prefix beam decoder, the 12.5 Hz stage, dictation-domain
distillation, int16 state in Stage C and the bridge, or the token fallback pieces.
Each is disproportionately important to whether the output is usable as notes.

---

## 14. Explicitly out of scope for v1

Learned raw-waveform frontends; self-attention or Transformer encoders; Mamba or any
selective-scan SSM; autoregressive neural LMs; floating-point inference; greedy
character CTC; any off-chip memory access on the inference path.

On Mamba specifically, since it was proposed and rejected: a selective SSM needs
input-dependent Δ, B, C and a discretization step (`exp(ΔA)`). None of that is
expressible in `arm_elementwise_mul_s8` plus `arm_add_s8`. Building it means writing
a custom int8 LUT-based scan by hand and then keeping an exponentially-decaying int8
state numerically stable across a 30-minute stream. SVDF gives streaming, bounded,
factorized temporal memory as one tuned kernel call, with an int16-state variant
available. That is the entire argument.

---

## 15. Open questions to resolve during the build

Record answers in `reports/`, and update this spec.

1. Sustained turboSPOT duty cycle (Phase 0.1). Everything downstream depends on it.
2. Whether s4 conv/depthwise genuinely reach MVE on this revision (Phase 0.3).
3. Whether `arm_svdf_state_s16_s8` is fast enough to justify int16 state in Stage C.
4. Whether per-tensor-only SVDF quantization costs measurable WER versus a
   per-channel formulation, and if so whether restructuring is worth it.
5. Whether fixed-point PCEN is stable enough to keep, or log-mel + CMN is better.
6. Actual `MAX_NN_SCRATCH_BYTES` — 96 KiB is a guess.
7. Whether the bigram table earns its 80–140 KiB against spending that NVM on model
   weights instead. Measure both.
