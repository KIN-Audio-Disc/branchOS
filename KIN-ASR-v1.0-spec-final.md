# KIN-ASR v1.0 — Build Specification

**Read this file completely before writing any code.**

Standalone, offline, adaptive English speech-to-text for the Ambiq Apollo510D Lite,
built on `AmbiqAI/ns-cmsis-nn` (heliaCORE). Gated note-style dictation with
on-device speaker adaptation and user-corrected vocabulary learning.

This document supersedes `MicroZip-SVDF v1.1`, `MicroZip-SVDF ASR v1.0`, and
`MicroZip-MVE v2026.1`.

---

## 0. Prime directives

1. **Never invent a kernel name or signature.** Every `arm_*` call must be checked
   against the pinned `Include/arm_nnfunctions.h` before use. §4 lists the verified
   subset.
2. **No dynamic allocation after init.** No `malloc`, `free`, `new`, VLA, or
   `alloca` in any file under `src/`. CI-enforced.
3. **Phase gates are hard.** Do not begin Phase N+1 until Phase N's acceptance
   criteria are met and recorded in `reports/`.
4. **Every number in this spec is a hypothesis until measured on target.**
5. **The reference implementation is Python.** The C build must be bit-exact against
   it, layer by layer.
6. **Adaptation must never make things worse.** At cold start the adapter is a
   passthrough. A user who never speaks gets identical accuracy to baseline.
7. **Phonetic first, correct later.** Unknown words, foreign words, and
   low-confidence words are rendered as the system's best phonetic guess. The user
   teaches correct spellings over time. The system never silently drops or replaces
   words it doesn't recognize.

---

## 1. Target, constraints, and operating model

### 1.1 Hardware

| Item | Value |
|---|---|
| SoC | Apollo510D Lite (Apollo5 family) |
| CPU | Arm Cortex-M55 + Helium/MVE |
| Clock | 96 MHz base / 192–250 MHz turboSPOT boost |
| NVM | 2 MB |
| SRAM | 2 MB |
| Helium throughput | up to 8 MACs/cycle |
| Kernel backend | `ns-cmsis-nn` / heliaCORE, pinned revision |
| Arithmetic | integer only; float API disabled |
| Connectivity | none; fully offline |

### 1.2 Operating model

KIN-ASR is **gated, not always-on.** The user triggers recording (button, gesture,
or application event), speaks for a few seconds to a few minutes, and recording
ends by explicit stop or by the endpointer.

**Quality over speed.** Latency is secondary to accuracy. The system produces the
best transcript the model can deliver, taking as long as that requires.

**Streaming preferred.** Partial text appears on KIN's display while the user is
still speaking when the pipeline keeps up. If processing falls behind, buffered
audio is processed as fast as possible. Final-only delivery is acceptable as fallback.

**Clock strategy.** Gated operation means bounded bursts, not sustained load. The
boost clock is available for the full duration of a recording session. Phase 0
confirms empirically. All compute budgets are expressed as RTF (real-time factor).

| Metric | Target |
|---|---|
| RTF at boost clock | < 0.5 |
| Streaming text lag | < 500 ms behind live audio |
| Tail latency after stop | < 1 s |

RTF < 1.0 is the hard floor (streaming impossible below this). RTF < 0.5 is the
target for snappy streaming and fast tail delivery.

### 1.3 Language

**General American English baseline.** The acoustic model and vocabulary are trained
primarily on General American speech. Accent adaptation to other English varieties
(British, Australian, Indian, Nigerian, etc.) is handled by the on-device adaptation
stack (§7), not by separate models.

**Spelling convention:** American English (color, organize, center). The user can
teach British or other spellings through the correction mechanism (§7.5); once
corrected, the learned spelling persists.

**Foreign and unknown words** are rendered as the system's best phonetic
approximation using the English character set. French, Spanish, German, or any other
language words embedded in English speech receive a phonetic English spelling. The
user corrects the spelling on-device; the correction is learned permanently. The
system never drops, skips, or substitutes unknown acoustic content — it always
emits its best guess, however rough, and flags low-confidence regions for review.

---

## 2. Phase gates

Three phases.

### Phase 0 — Feasibility (no model code)

**Nothing else starts until this completes.**

**0.1 — Boost clock under gated load.**
Run a representative MVE int8 matmul continuously for 5 minutes at boost clock.
Record achieved clock, throttling behaviour, and current draw.
Output → `reports/phase0_clock.md`.

**0.2 — Kernel microbenchmarks.**
Benchmark on target at both base and boost clock:

- `arm_svdf_s8` at Stage-B shape (in 144, units 144, rank 1, memory 24)
- `arm_svdf_s8` at Stage-C shape (in 192, units 192, rank 1, memory 32)
- `arm_svdf_state_s16_s8` at the same two shapes
- `arm_fully_connected_s4` at 192×517 (CTC head)
- `arm_fully_connected_s8` at 96×8 and 8×96 (adapter forward)
- `arm_depthwise_conv_wrapper_s8` at 144 ch / kernel 5
- `arm_convolve_wrapper_s8` at the stem shape (§6.2)
- 512-point real FFT + 64-bin mel + PCEN, one frame

Output → `reports/phase0_kernels.md`.

**0.3 — int4 backend reality check.**
Build a tiny s4 conv and `arm_fully_connected_s4`, disassemble, confirm MVE
instruction presence. Output → `reports/phase0_int4.md`.

**Gate criteria.** >150 MMAC/s at boost → proceed to full model. 80–150 → 600K model
only. <80 → stop and report.

### Phase 1 — Complete 600K system

Everything: Python reference, C executor, frontend, encoder, decoder, adaptation
(Levels 1–4), correction feedback loop (Level 5), output formatting, on-device UX
integration, on-target validation. The 600K model (§13) is the target.

**Deliverables:**

- Python integer reference end-to-end on WAV → timestamped transcript.
- Every layer has golden test vectors.
- C executor bit-exact against Python on every layer.
- Runs within RTF targets at boost clock.
- No audio frame drops over a 5-minute recording.
- Zero dynamic allocation after init (CI-enforced).
- CTC prefix beam search decoding; beam beats greedy by ≥ 10% relative.
- Output format: timestamped sentences with normalized numbers/dates/units.
- Confidence scores per word; low-confidence words flagged.
- Adaptation Levels 1–2 converge without degrading cold-start WER.
- Adapter forward as passthrough; backward arithmetic validated (frozen).
- Correction API accepts a spelling fix and updates trie + bigram.
- NVM persistence round-trips correctly.
- Adaptation reset clears to cold-start.
- `memory_report.json` and `operator_report.json` within 5% of §9 budgets.

### Phase 2 — Full model and adaptation tuning

Only if Phase 0 permitted and Phase 1 WER justifies scale-up.

- Scale encoder to full spec (§6).
- Unfreeze adapter backward; validate on-device learning over multiple sessions.
- Token bigram wired and measured.
- Dynamic vocabulary and correction-driven learning accumulating and persisting.
- Full §9.4 acceptance criteria met.

---

## 3. Repository layout

```
kin-asr/
├─ CLAUDE.md                     ← points at this file
├─ third_party/ns-cmsis-nn/      ← vendored, pinned revision
├─ python/
│  ├─ model/                     float PyTorch model, QAT wrappers
│  ├─ intref/                    NumPy integer reference (bit-exact)
│  ├─ export/                    weight packing, C emission, reports
│  ├─ tokenizer/                 unigram wordpiece training + bigram
│  ├─ itn/                       inverse text normalization rules
│  ├─ adaptation/                archetype clustering, adapter QAT
│  └─ data/                      augmentation, TTS generation, sharding
├─ src/
│  ├─ frontend/                  DC block, FFT, mel, PCEN, CMVN, requantize
│  ├─ executor/                  static schedule, buffer arena, layer glue
│  ├─ model/                     generated: weights, quant params, graph
│  ├─ adapt/                     CMVN, archetypes, adapter fwd/bwd, persistence
│  ├─ decoder/                   prefix beam, bigram, bias trie, endpointer
│  ├─ correct/                   correction API, dynamic trie, confidence
│  ├─ format/                    ITN, punctuation, capitalization, timestamps
│  └─ app/                       audio capture, ring buffers, main loop, UX glue
├─ tests/
│  ├─ unit/                      per-layer bit-exactness
│  ├─ soak/                      5-min recording, overflow, no-alloc
│  ├─ adapt/                     adapter convergence, reset, persistence
│  ├─ correct/                   correction round-trip, trie update, learning
│  ├─ format/                    ITN edge cases, timestamp accuracy
│  └─ host/                      decoder tests (host-buildable)
├─ reports/
└─ tools/                        disassembly checks, CI grep rules
```

---

## 4. Verified `ns-cmsis-nn` API surface

Read from `Include/arm_nnfunctions.h` and `Include/arm_nn_types.h` on `main`.
**Re-verify after any revision bump.**

### 4.1 Ambiq fork divergence

Ambiq wrappers take **two contexts**, not one:

```c
arm_cmsis_nn_status arm_convolve_wrapper_s8(const cmsis_nn_context *ctx,
                                            const cmsis_nn_context *weight_sum_ctx,
                                            const cmsis_nn_conv_params *conv_params,
                                            const cmsis_nn_per_channel_quant_params *quant_params,
                                            const cmsis_nn_dims *input_dims,  const int8_t *input_data,
                                            const cmsis_nn_dims *filter_dims, const int8_t *filter_data,
                                            const cmsis_nn_dims *bias_dims,   const int32_t *bias_data,
                                            const cmsis_nn_dims *output_dims, int8_t *output_data);

arm_cmsis_nn_status arm_depthwise_conv_wrapper_s8(const cmsis_nn_context *ctx,
                                                  const cmsis_nn_context *weight_sum_ctx,
                                                  const cmsis_nn_dw_conv_params *dw_conv_params,
                                                  const cmsis_nn_per_channel_quant_params *quant_params,
                                                  const cmsis_nn_dims *input_dims,  const int8_t *input_data,
                                                  const cmsis_nn_dims *filter_dims, const int8_t *filter_data,
                                                  const cmsis_nn_dims *bias_dims,   const int32_t *bias_data,
                                                  const cmsis_nn_dims *output_dims, int8_t *output_data);
```

Precompute weight sums offline via `arm_depthwise_convolve_weight_sum()`. Hold in NVM.

### 4.2 SVDF

```c
arm_cmsis_nn_status arm_svdf_s8(const cmsis_nn_context *ctx,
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

Key constraints: `weights_feature` is int8 only; quantization is per-tensor only;
the kernel manages state shifting internally; int16-state variant takes int16
`weights_time`.

### 4.3 Fully connected

```c
arm_cmsis_nn_status arm_fully_connected_s4(const cmsis_nn_context *ctx,
                                           const cmsis_nn_fc_params *fc_params,
                                           const cmsis_nn_per_tensor_quant_params *quant_params,
                                           const cmsis_nn_dims *input_dims,  const int8_t *input_data,
                                           const cmsis_nn_dims *filter_dims, const int8_t *filter_data,
                                           const cmsis_nn_dims *bias_dims,   const int32_t *bias_data,
                                           const cmsis_nn_dims *output_dims,       int8_t *output_data);
```

Also: `arm_fully_connected_s8`, `arm_fully_connected_per_channel_s8`,
`arm_fully_connected_wrapper_s8`. int4: two signed nibbles per byte in `int8_t[]`.

### 4.4 Activations, elementwise, misc

| Need | Symbol | Notes |
|---|---|---|
| Hard-Swish | `arm_hard_swish_precise_s8`, `arm_hard_swish_compat_s8` | — |
| ReLU6 | `arm_relu_generic_s8` with bounds | no `arm_relu6_s8` |
| Residual add | `arm_elementwise_add_s8` or `arm_add_s8` | — |
| Gate multiply | `arm_elementwise_mul_s8` | flat `block_size` |
| Logistic/tanh | `arm_nn_activation_s16` and s8 | — |
| ArgMax | `arm_argmax_s8` | — |
| Softmax | `arm_softmax_s8`, `arm_softmax_s8_s16` | not needed on CTC |
| Pooling | `arm_max_pool_s8`, `arm_avgpool_s8` | — |

### 4.5 Do not use

- `arm_depthwise_conv_s16_wrapper` → real: `arm_depthwise_conv_wrapper_s16`
- `arm_relu6_s8` → does not exist
- Any 3-argument conv/FC wrapper
- `_s16` in a conv name = activation width, not weight width

### 4.6 Compile-time guard

```c
#include "arm_nn_types.h"
#if !defined(NS_CMSIS_NN)
#  error "KIN-ASR requires Ambiq ns-cmsis-nn / heliaCORE"
#endif
#if NS_CMSIS_NN_VERSION < <PINNED_VERSION>
#  error "ns-cmsis-nn revision older than the validated pin"
#endif
```

---

## 5. Frontend

Fixed-point log-mel + PCEN + speaker-adaptive CMVN (§7.1).

```
sample rate     16 000 Hz, mono, signed PCM16
frame length    400 samples (25 ms)
frame hop       160 samples (10 ms)
FFT             512-point real
mel bins        64
output          int8, symmetric, zero-point 0
```

Pipeline: one-pole DC block → optional pre-emphasis → Hann window → real FFT →
int32 power spectrum → 64 triangular mel bands → PCEN → slow CMVN (§7.1) →
symmetric int8 requantization.

PCEN, fixed-point:

```
M_t = (1-s)·M_{t-1} + s·E_t
Y_t = (E_t / (eps + M_t)^alpha + delta)^r - delta^r
```

Approximate powers with LUT + piecewise-linear interpolation. If unstable at
Phase 1, fall back to log-mel + running-mean subtraction.

---

## 6. Model architecture

### 6.1 Core block

```
x  (d_model, int8)
 ├─► static affine norm            (folded offline)
 ├─► causal depthwise Conv1D       int8, kernel k
 ├─► Hard-Swish
 ├─► SVDF                          d_model → units, rank r, memory m
 ├─► gate: FC(d_model → units) s4 → hard sigmoid
 ├─► elementwise multiply
 ├─► FC(units → d_model) s4
 └─► residual add                  (matching scale/zero-point)
```

int8 for convolution and SVDF weights; packed int4 for dense projections only.

### 6.2 Stem

Input `[1, 64, T, 1]` int8.

| Layer | Op | Kernel | Stride | Out ch | Weights | API |
|---|---|---|---|---|---|---|
| S0 | Conv2D | 5×5 | freq 2, time 2 | 32 | int8 per-ch | `arm_convolve_wrapper_s8` |
| S1 | DWConv2D | 5×3 | freq 2, time 1 | 32 | int8 | `arm_depthwise_conv_wrapper_s8` |
| S2 | FC (512→96) | — | — | 96 | int4 | `arm_fully_connected_s4` |

SAME padding, causal on time. 64→32→16 mel bins. S2 projects 16×32=512→96.
Output: `[1, 1, T/2, 96]` at 50 Hz.

### 6.3 Adaptation injection point

```
stem output x  (96-dim, int8, 50 Hz)
  ├─► speaker archetype bias       (§7.2)
  ├─► rank-8 bottleneck adapter    (§7.3)
  └─► into Stage A
```

Both passthrough at cold start.

### 6.4 Encoder stages

| | Stage A | Stage B | Stage C | Bridge |
|---|---|---|---|---|
| Rate | 50 Hz | 25 Hz | 12.5 Hz | 12.5 Hz |
| Blocks | 2 | 5 | 4 | 1 |
| `d_model` | 96 | 144 | 192 | 192 |
| SVDF units | 96 | 144 | 192 | 192 |
| SVDF rank | 1 | 1 | 1, C3=2 | 2 |
| Memory | 16 | 12/16/20/24/24 | 24/32/32/32 | 40 |
| DW kernel | 5 | 5 | 3 | — |
| State dtype | int8 | int8 | int16 | int16 |

Downsamplers: causal DW Conv1D kernel 5 stride 2 (int8) → pointwise (int4) →
Hard-Swish. A→B 96→144, B→C 144→192. Channel shuffle in Stage B: offline weight
permutation. All widths multiple of 16. Bridge feeds CTC head at 12.5 Hz.

### 6.5 Neural NVM

| Section | Size |
|---|---:|
| Conv stem | 25 KiB |
| Stage A ×2 | 40 KiB |
| Stage B ×5 | 223 KiB |
| Stage C ×4 | 355 KiB |
| Bridge (rank 2) | 105 KiB |
| CTC head | 49 KiB |
| Archetypes + adapter init | 5 KiB |
| Biases, scales, shifts, weight sums | ~70 KiB |
| **Total neural** | **~872 KiB** |

Exporter emits `memory_report.json`. Disagrees by >5% → stop and reconcile.

---

## 7. On-device adaptation

Five levels, all integer, all static memory. Levels 1–4 are passive (learn from
usage). Level 5 is active (learn from explicit user corrections). Each level is
independently useful.

### 7.1 Level 1 — Speaker-adaptive CMVN (seconds)

Slow per-bin running mean/variance after PCEN, before requantization.

```
speaker_mean[bin]  += α * (frame[bin] - speaker_mean[bin])
speaker_var[bin]   += α * ((frame[bin] - speaker_mean[bin])² - speaker_var[bin])
normalized[bin]    = (frame[bin] - speaker_mean[bin]) * rsqrt_lut(speaker_var[bin] + ε)
```

α ≈ 0.001. 256-entry int16 LUT for reciprocal sqrt. Initialized from population
statistics.

```c
typedef struct {
    int32_t mean[64];
    int32_t var[64];
} adapt_cmvn_state_t;    // 512 bytes
```

### 7.2 Level 2 — Speaker archetypes (minutes)

K=16 speaker clusters from training. Each has a 96-dim int8 correction vector.
Runtime classifier (96→16, int8) selects dominant archetype via EMA. Correction
added before Stage A.

```c
typedef struct {
    int8_t  corrections[16][96];   // 1 536 B NVM
    int8_t  centroids[16][96];     // 1 536 B NVM
    int32_t centroid_bias[16];     //    64 B NVM
    int16_t running_scores[16];    //    32 B SRAM
    int8_t  active_archetype;
    int8_t  confidence;
} adapt_archetype_state_t;
```

### 7.3 Level 3 — Rank-8 dual-speed adapter (minutes to weeks)

Rank-8 linear bottleneck with residual after archetype bias. Learns on-device via
approximate integer backpropagation.

**Forward (every stem output):**

```
x (int8, 96) → W1_fast (96×4) → h_fast (4)
             → W1_slow (96×4) → h_slow (4)
             → concat → h (8) → W2 (8×96) → requant → add x → output
```

1 536 trainable bytes. ~1 200 MACs forward.

**Backward (high-confidence frames only, 1–5× per minute):**

```
target  = EMA of stem outputs during confident frames
error   = adapter_output - target
dW2     = h ⊗ error           dh    = W2ᵀ @ error → ReLU mask → split
dW1_f   = x ⊗ dh_fast         dW1_s = x ⊗ dh_slow

W1_fast -= dW1_fast >> 7      // session-level (room, mic, fatigue)
W1_slow -= dW1_slow >> 10     // identity-level (vocal tract, accent)
W2      -= dW2 >> 8
clamp [-127, +127]
```

~2 300 MACs. Stability: residual connection, rank bottleneck, weight clamp,
confidence gating.

```c
typedef struct {
    int8_t  W1_fast[384];
    int8_t  W1_slow[384];
    int8_t  W2[768];
    int16_t grad_W1_fast[384];
    int16_t grad_W1_slow[384];
    int16_t grad_W2[768];
    int8_t  h_saved[8];
    int8_t  x_saved[96];
    int8_t  target_ema[96];
    uint16_t update_count;
} adapt_adapter_state_t;      // ~4.8 KiB SRAM
```

### 7.4 Level 4 — Dynamic vocabulary frequency (days to weeks)

Token-pair frequency table updated after each confirmed end-of-note. Biases beam
search toward frequent sequences.

```c
typedef struct {
    uint16_t token_a, token_b;
    int8_t   bias;
    uint8_t  count;
} vocab_freq_entry_t;             // 6 B

typedef struct {
    vocab_freq_entry_t entries[512];
    uint16_t num_entries;
    uint8_t  decay_counter;
} adapt_vocab_state_t;            // ~3.1 KiB
```

512 entries, LRU eviction, counts decay every N end-of-note events (default 50).

### 7.5 Level 5 — Correction-driven learning

The active feedback loop. Low-confidence words are flagged on KIN's display. The
user can select a flagged word and provide the correct spelling. The correction
teaches the system at three levels simultaneously.

**7.5.1 Confidence scoring**

Every emitted word carries a confidence score derived from beam search:

```
word_confidence = log_prob_best_beam - log_prob_second_beam
```

This is a natural byproduct of prefix beam search — it costs nothing to compute.
Words below a configurable threshold are flagged. The threshold itself adapts: it
starts conservative (flags many words) and rises as the user's vocabulary stabilizes,
so experienced users see fewer flags.

```c
typedef struct {
    uint16_t token_start;         // first token index of this word
    uint16_t token_end;           // last token index (exclusive)
    int16_t  confidence;          // beam gap, higher = more confident
    uint16_t frame_start;         // encoder frame that produced first token
    uint16_t frame_end;           // encoder frame that produced last token
    uint8_t  flags;               // FLAGGED, CORRECTED, CONFIRMED
} word_confidence_t;
```

**7.5.2 Correction input**

When the user selects a flagged word on KIN's display, they provide the correct
spelling via the device's input method. The correction is a UTF-8 string that
replaces the flagged word in the transcript.

```c
typedef struct {
    uint16_t word_index;          // which word in the transcript
    char     correct_spelling[48]; // UTF-8, null-terminated
    uint16_t correct_tokens[8];   // retokenized into wordpieces
    uint8_t  num_correct_tokens;
} correction_input_t;
```

The engine retokenizes the correction using the existing wordpiece vocabulary. If
the correction contains character sequences not in the vocabulary, it is stored as
character-level fallback pieces — the vocabulary's character coverage guarantees any
spelling is representable.

**7.5.3 What happens on correction**

Three systems update:

**Dynamic correction trie.** The corrected wordpiece sequence is inserted into a
trie structure that biases beam search. This is stronger than the Level 4 frequency
bias — it associates specific acoustic contexts with specific spellings. When the
model next encounters similar acoustics, the trie biases the decoder toward the
corrected form.

```c
typedef struct {
    uint16_t token;               // wordpiece at this node
    int8_t   bias;                // additive log-prob bias
    uint8_t  num_children;
    uint8_t  children_offset;     // into correction_trie_nodes[]
    uint8_t  correction_count;    // how many times corrected (saturating)
} correction_trie_node_t;         // 6 B per node

typedef struct {
    correction_trie_node_t nodes[512];  // 3 072 B
    uint16_t num_nodes;
    uint16_t num_corrections;
} correction_trie_t;                    // ~3.1 KiB
```

**Token bigram boost.** The token transitions within the corrected word get a strong
bias. If "Lausanne" is `["lau", "sanne"]`, the bigram `lau→sanne` receives a high
score so the decoder strongly prefers that completion.

**Adapter targeted update (optional).** If the correction's source frames are still
in the feature buffer, the adapter runs a targeted backward pass where the error
signal is derived from the difference between what the encoder produced and what
would have been needed to decode the correct token sequence. This is more aggressive
than the passive confidence-based updates and should be gated by a maximum of one
targeted update per correction to prevent overcorrection.

**7.5.4 Confidence threshold adaptation**

```c
typedef struct {
    int16_t  threshold;           // current confidence threshold for flagging
    uint16_t total_words;         // running count (saturating)
    uint16_t corrected_words;     // running count (saturating)
    uint16_t flag_rate_target;    // target: flag N% of words (default 15%)
} confidence_adapt_t;             // 8 B
```

The threshold adjusts so that approximately `flag_rate_target`% of words are flagged.
As the system learns the user's vocabulary, fewer words fall below threshold
naturally. If the user corrects many flagged words, the threshold holds or drops. If
the user rarely corrects (the flags are false alarms), the threshold rises.

The floor: the threshold never rises so high that genuinely novel words pass
unflagged. A secondary rule flags any word whose token sequence has never appeared
in the user's correction trie or frequency table, regardless of beam confidence.

### 7.6 Adaptation reset

Clears all adaptation state (Levels 1–5) to cold-start defaults:

```c
void adapt_reset(adapt_state_t *state) {
    memcpy(&state->cmvn, &CMVN_POPULATION_INIT, sizeof(adapt_cmvn_state_t));
    memset(state->archetype.running_scores, 0, 32);
    state->archetype.active_archetype = -1;
    state->archetype.confidence = 0;
    memcpy(state->adapter.W1_fast, ADAPTER_W1_FAST_INIT, 384);
    memcpy(state->adapter.W1_slow, ADAPTER_W1_SLOW_INIT, 384);
    memcpy(state->adapter.W2,      ADAPTER_W2_INIT,      768);
    memset(&state->adapter.grad_W1_fast, 0, 768 + 768 + 1536);
    memset(state->adapter.target_ema, 0, 96);
    state->adapter.update_count = 0;
    memset(&state->vocab, 0, sizeof(adapt_vocab_state_t));
    memset(&state->corrections, 0, sizeof(correction_trie_t));
    state->confidence.threshold = CONFIDENCE_THRESHOLD_INIT;
    state->confidence.total_words = 0;
    state->confidence.corrected_words = 0;
    adapt_persist_to_nvm(state);
}
```

### 7.7 Persistence

Last sector of NVM, raw write at shutdown.

```c
#define ADAPT_NVM_MAGIC     0x4B415301
#define ADAPT_NVM_VERSION   1

typedef struct {
    uint32_t              magic;
    uint32_t              version;
    adapt_cmvn_state_t    cmvn;              //   512 B
    int16_t               arch_scores[16];   //    32 B
    int8_t                arch_active;
    int8_t                arch_confidence;
    int8_t                adapter_W1_fast[384];
    int8_t                adapter_W1_slow[384];
    int8_t                adapter_W2[768];
    int8_t                adapter_target_ema[96];
    uint16_t              adapter_update_count;
    adapt_vocab_state_t   vocab;             // 3 075 B
    correction_trie_t     corrections;       // 3 074 B
    confidence_adapt_t    confidence;        //     8 B
    uint32_t              checksum;          //     4 B
} adapt_nvm_block_t;                         // ~8.4 KiB
```

On boot: if magic/version valid, restore. If corrupt or absent, load population
defaults. Gradients are SRAM-only, zeroed on boot.

---

## 8. Output format

### 8.1 Structure

KIN-ASR output is a sequence of timestamped sentences. Each sentence carries:

```c
typedef struct {
    uint32_t timestamp_ms;        // time offset from recording start
    char     text[256];           // UTF-8, formatted
    uint8_t  num_words;
    word_confidence_t words[32];  // per-word confidence and flags
} asr_sentence_t;
```

Timestamps are derived from the encoder frame index at which the endpointer
committed the sentence. At 12.5 Hz encoder rate, timestamp resolution is 80 ms.

Example output:

```
[00:00.320]  Pick up milk and bread.
[00:02.880]  Meeting at 3:30 with Sarah.
[00:06.400]  Check the rezu·may for the new hire.
                                ^^^^^^ flagged
```

### 8.2 Inverse text normalization (ITN)

Spoken number expressions are normalized to written form. This is a deterministic
finite-state transducer operating on the decoded token sequence, not a neural model.

| Spoken | Written |
|---|---|
| three thirty | 3:30 |
| january third twenty twenty six | January 3rd, 2026 |
| fifty dollars | $50 |
| two point five percent | 2.5% |
| one hundred and twenty three | 123 |
| five foot ten | 5'10" |
| ninety six megahertz | 96 MHz |
| eight hundred kilobytes | 800 KB |
| plus one four one five five five oh one two three | +1 (415) 555-0123 |

**Scope of ITN:**
- Cardinal and ordinal numbers
- Times (12h and 24h)
- Dates (month-day-year, flexible spoken order)
- Currency ($, €, £, ¥ — symbols for the four most common)
- Percentages
- Measurements (feet/inches, meters, kg, lbs, MHz, KB/MB/GB)
- Phone numbers (US format)
- Simple arithmetic expressions ("two plus three" → "2 + 3")

**What ITN does not touch:**
- Words that happen to be numbers but are used idiomatically ("one of a kind")
- Ambiguous cases resolved conservatively — "oh" vs "0" depends on context
  (phone numbers: 0; standalone: "oh")
- Everything else passes through as spoken

ITN rules are defined as a table in `src/format/itn_rules.c`, exported from
`python/itn/`. They are not learned — they are hand-written, tested, and frozen.
New rules can be added without retraining.

### 8.3 Capitalization and punctuation

- First character after a sentence boundary: capitalized.
- Period at sentence endpoint (final endpoint from §8.6).
- Question mark when the 3-class prosody head reports high confidence.
- Apostrophe pieces joined: `do` + `n't` → `don't`.
- Repeated spaces collapsed.
- Acronyms from a small dictionary preserved in caps (USA, FBI, ASAP, etc.).
- User-corrected words use the casing the user provided.
- Everything else lowercase.

### 8.4 Unknown and foreign word handling

Words not in the vocabulary or below the confidence threshold are rendered
phonetically using the English character set. The system never drops content.

**Phonetic rendering rules:**
- Use the closest English grapheme sequence for the heard phonemes.
- No IPA, no special characters, no diacritics in the raw output.
- The word is marked as `FLAGGED` in `word_confidence_t`.
- On KIN's display, flagged words are visually distinguished (underline,
  highlight, or different color — defined by the display layer, not the ASR engine).

When the user corrects a flagged word, the corrected spelling — including any
non-ASCII characters (café, naïve, résumé) — is stored in the correction trie and
used verbatim in future transcripts. The ASR engine stores and emits UTF-8; the
display layer handles rendering.

### 8.5 Word boundaries

CTC with wordpiece tokens does not produce explicit word boundaries. The formatter
derives them from the token sequence:

- A wordpiece that does not start with a continuation marker begins a new word.
- Whitespace is inserted between words.
- Apostrophe tokens (contractions) attach to the preceding word without space.
- Hyphenated compounds: if both sides are known words, join with hyphen; otherwise
  treat as two words (the user can correct).

### 8.6 Endpointing and sentence segmentation

Auxiliary head on bridge output: `192 → 3` (speech / short-pause / end-of-sentence).
Combined with energy VAD and CTC blank history.

| Event | Threshold | Action |
|---|---|---|
| Short pause | 300–500 ms | Insert comma or natural break |
| Sentence boundary | 700–1 000 ms | Commit sentence, timestamp, new line |
| Final endpoint | 1.2–2.0 s | End of note, final sentence commit |
| Recording stop (user) | immediate | Flush and commit remaining text |

200 ms trailing audio buffer so final consonants are not clipped.

Within a gated recording, endpointing segments sentences — it does not control
recording start/stop (that is the user's trigger).

---

## 9. Memory, scheduling, and acceptance

### 9.1 NVM budget

| Component | Target | Hard limit |
|---|---:|---:|
| Neural weights + adapter init | 805 KiB | 905 KiB |
| Biases, scales, shifts, weight sums | 70 KiB | 110 KiB |
| Archetype corrections + classifier | 4 KiB | 6 KiB |
| Vocabulary and strings | 12 KiB | 20 KiB |
| Token bigram | 80 KiB | 140 KiB |
| ITN rules table | 6 KiB | 12 KiB |
| Frontend constants and LUTs | 12 KiB | 20 KiB |
| Executor, decoder, formatter code | 200 KiB | 290 KiB |
| Audio, board, RTOS, application | 400 KiB | 550 KiB |
| Boot, metadata, reserve | 157 KiB | 240 KiB |
| Adaptation + corrections persistence | 12 KiB | 16 KiB |
| **Total** | **~1 758 KiB** | **2 048 KiB** |

Link with `-ffunction-sections -fdata-sections -Wl,--gc-sections` and LTO.

### 9.2 SRAM budget

| Component | Target |
|---|---:|
| Audio capture buffer | 16 KiB |
| FFT / mel / PCEN workspace | 24 KiB |
| CMVN state | 0.5 KiB |
| Feature ring | 8 KiB |
| SVDF state (all stages) | 96 KiB |
| Convolution histories | 16 KiB |
| Activation ping-pong arena | 64 KiB |
| Shared `cmsis_nn_context` scratch | 96 KiB |
| Adapter state + gradients | 5 KiB |
| Archetype runtime | 0.1 KiB |
| Decoder beams + text buffers | 80 KiB |
| Dynamic vocab + correction trie | 6.2 KiB |
| Sentence output buffer | 4 KiB |
| Per-word confidence array | 2 KiB |
| **ASR working set** | **~418 KiB** |

Place SVDF state and conv histories in DTCM.

### 9.3 Schedule

At each 10 ms hop: update frontend (including CMVN) → stem → archetype + adapter
forward → downsample cascade (A 50 Hz → B 25 Hz → C + bridge 12.5 Hz) → CTC head →
decoder (including trie, bigram, dynamic vocab, correction trie biases) → confidence
scoring → emit stable prefixes with timestamps → format (ITN, capitalization,
punctuation).

If processing falls behind, buffer audio and catch up. Adapter backward and
correction-driven updates run in remaining compute — best-effort, never load-bearing.

### 9.4 Acceptance criteria

**Correctness**
- Bit-exact against Python reference, every layer (excluding adapter drift).
- 5-minute recording, no overflow or overrun.
- Zero dynamic allocation after init.
- Adapter passthrough at init ± 1 LSB.
- Reset restores cold-start exactly.
- Persistence round-trips correctly.
- Correction trie update produces correct bias on next decode.

**Performance**

| Metric | Target | Hard limit |
|---|---|---|
| RTF at boost clock | < 0.5 | < 1.0 |
| Streaming text lag | < 500 ms | < 2 s |
| Tail latency after stop | < 1 s | < 3 s |
| Neural weights + constants | ≤ 1 020 KiB | — |
| Total NVM image | ≤ 2 048 KiB | — |
| ASR working set | ≤ 512 KiB | — |

**Accuracy** — each condition reported separately:

| Condition | Cold WER | Adapted WER (30+ min) |
|---|---:|---:|
| Clean read speech | ≤ 18% | ≤ 15% |
| Spontaneous quiet notes | ≤ 25% | ≤ 21% |
| Noisy near-field notes | ≤ 32% | ≤ 28% |
| Endpoint deletion rate | < 1% | < 1% |

Adapted targets are secondary. Degradation > 1 absolute point is a defect.

**Decoder and formatting**
- Beam beats greedy by ≥ 10% relative.
- Bigram improves WER without exceeding RTF target.
- Dynamic vocab improves repeated-term recall within a session.
- Correction trie: a word corrected once decodes correctly ≥ 80% of subsequent
  occurrences in similar acoustic conditions.
- Committed prefixes never retracted.
- ITN: 100% of test cases in `tests/format/` pass (deterministic rules).
- Timestamps accurate to ± 160 ms (two encoder frames).
- Flagged words: ≥ 90% of user corrections target words that were flagged (i.e.
  the confidence system catches most errors, not the other way around).

---

## 10. User experience

This section specifies behaviour at the system boundary — what the user sees and
does. The display layer and input method are defined by KIN's application firmware,
not by the ASR engine. The engine provides the data structures and callbacks below;
the application decides rendering.

### 10.1 Recording lifecycle

```
IDLE → [user trigger] → RECORDING → [user stop or endpointer] → FINALIZING → IDLE
```

During RECORDING: audio is captured and processed. If RTF < 1.0, streaming text
appears on display. If RTF ≥ 1.0, display shows a progress indicator and text
appears during FINALIZING.

During FINALIZING: any buffered audio is processed, final sentence committed,
adaptation state updated, and NVM persistence written.

### 10.2 Display contract

The ASR engine emits events to the application layer:

```c
typedef enum {
    ASR_EVENT_PARTIAL,        // unstable prefix, may change
    ASR_EVENT_COMMITTED,      // stable sentence, will not change
    ASR_EVENT_FLAGGED_WORD,   // word below confidence threshold
    ASR_EVENT_FINAL,          // recording complete, all text committed
    ASR_EVENT_ADAPTING,       // adaptation state changed (optional UX cue)
} asr_event_type_t;

typedef struct {
    asr_event_type_t type;
    uint32_t         timestamp_ms;
    const char      *text;            // UTF-8
    uint16_t         word_index;      // for FLAGGED_WORD
    int16_t          confidence;      // for FLAGGED_WORD
} asr_event_t;

// Callback registered by the application
typedef void (*asr_event_cb_t)(const asr_event_t *event, void *user_data);
```

**Partial vs committed:** partial text is the current beam search hypothesis — it
may change as more audio arrives. Committed text is a sentence that the endpointer
has finalized and the beam search has flushed. The display should visually
distinguish them (e.g. partial in gray, committed in white).

**Flagged words:** emitted as events so the display can highlight them. The display
decides the visual treatment. The engine provides the word index and confidence.

### 10.3 Correction flow

```
1. User sees a flagged (or any wrong) word on display.
2. User selects the word (tap, scroll, or whatever KIN's input affords).
3. Device presents an input method (character entry, selection from suggestions).
4. User enters correct spelling.
5. Engine receives correction_input_t.
6. Engine updates correction trie, bigram, optionally runs adapter update.
7. Display replaces the word with the corrected spelling.
8. Correction is persisted at next NVM write.
```

The engine also accepts corrections on non-flagged words — the user should be able
to fix anything, not just flagged content.

### 10.4 Adaptation feedback

The user should have a sense that the device is learning, but the feedback must be
subtle — not a progress bar or a percentage. Suggested cues (application layer
decides):

- On first boot, a brief indication that the device will improve with use.
- After the first successful correction, a one-time acknowledgment.
- Declining flag rate over time is the primary signal — the user sees fewer
  highlighted words as the system learns their voice and vocabulary.
- No numeric scores, no "adaptation complete" messages. The experience is that
  the device quietly gets better.

### 10.5 Multi-note session

A single power-on session may contain multiple recordings. SVDF state and conv
histories are cleared between recordings (each note starts fresh acoustically).
Adaptation state (CMVN, archetype, adapter, vocab, corrections) is NOT cleared
between recordings — it persists within and across sessions.

---

## 11. Training

### 11.1 Data pipeline

**Layer 1 — Real labeled speech.**
LibriSpeech (960 h), Common Voice English (2000+ h), TED-LIUM 3, SPGISpeech.

**Layer 2 — Teacher pseudo-labeling.**
Whisper large-v3 over Librivox, VoxPopuli, podcast audio. Filter by confidence.
Target 20 000+ h.

**Layer 3 — Online augmentation.**

| Augmentation | Parameters |
|---|---|
| Speed perturbation | 0.85–1.15× (highest priority) |
| Pitch shift | ±2–3 semitones |
| RIR convolution | MIT IR Survey, OpenSLR, BUT ReverbDB, ACE, pyroomacoustics |
| Additive noise | MUSAN + DNS Challenge, SNR -5 to +30 dB |
| Gain variation | -12 to +6 dB |
| Hard clipping | random threshold |
| Band-limiting | random LP/HP cutoffs |
| SpecAugment | time + frequency masking, post-mel |

**Layer 4 — Synthetic note-style speech.**
Open TTS (F5-TTS, Fish Speech, Coqui XTTS) over hand-written note templates:
fragments, self-corrections, hesitations, numbers, dates, names, foreign words
embedded in English. Diverse speakers and rates. Run through Layer 3.
Target 500+ h.

Mini-batches contain multiple utterances per speaker for speaker-invariant learning.

### 11.2 Distillation

```
L = L_CTC + 0.50·L_logit_KD + 0.10·L_alignment + 0.10·L_endpoint
    + 0.02·L_state_range + 0.05·L_speaker_invariance
```

`L_state_range`: penalizes SVDF state near int8/int16 rails.
`L_speaker_invariance`: gradient-reversal after §6.3, forces speaker information
into adaptation layers.

### 11.3 Training sequence

1. Float32 streaming student.
2. Causal chunking and state resets.
3. Random note lengths and pauses.
4. Distill logits and alignments.
5. Cluster speakers → 16 archetypes, compute corrections.
6. Speaker-adversarial loss after adaptation injection point.
7. Insert rank-8 adapter, near-zero init, weight-magnitude constraint, train E2E.
8. Channel and rank pruning.
9. QAT: int8 activations and conv weights (not post-hoc).
10. QAT: int4 dense weights **last**.
11. Export bit-exact reference vectors.
12. Fine-tune with deployment arithmetic including adapter fwd/bwd.
13. Sequence-level fine-tune through embedded decoder.

### 11.4 Quantization rules

- Symmetric activations, zero-point 0.
- Per-output-channel scales for convolution.
- Per-tensor only for `arm_fully_connected_s4` and SVDF.
- Residual branches share scale and zero-point exactly.
- Fold affine norms offline. No runtime division.
- Adapter output quantization fixed at export; weight range constrained in training.

Keep int8 if int4 costs > 2 WER: stem Conv2D, first Stage-A projection, all SVDF
feature weights (mandatory), CTC head, endpoint head.

### 11.5 ITN development

ITN rules are developed and tested in `python/itn/`, exported as a C table. The
test suite in `tests/format/` covers:

- All number formats (cardinal, ordinal, decimal, negative)
- Time formats (12h, 24h, durations)
- Date formats (spoken order variations, with/without year)
- Currency (four symbols: $, €, £, ¥)
- Measurements (imperial, metric, digital)
- Phone numbers
- Edge cases: "oh" vs "0", "one" as article vs number, ordinals in context
- Pass-through: words that sound like numbers but aren't

Each rule has positive and negative test cases. The test suite is run on host
without the acoustic model.

---

## 12. Export

Artifacts: `model_weights.{c,h}`, `model_quant.{c,h}`, `model_graph.{c,h}`,
`weight_sums.{c,h}`, `tokenizer.{c,h}`, `decoder_bigram.{c,h}`,
`adapt_init.{c,h}`, `itn_rules.{c,h}`, `test_vectors/`, `memory_report.json`,
`operator_report.json`.

`operator_report.json`: per layer, exact `arm_*` symbol, tensor dims, quantization
mode, scratch size, backend (C/DSP/MVE). Any C/DSP where MVE expected = build defect.

---

## 13. Build configuration

```
CPU                 cortex-m55
MVE                 enabled
ARM_NN_ENABLE_F32   off
ARM_NN_ENABLE_F16   off
LTO                 enabled
function/data sections + --gc-sections
exceptions / RTTI   disabled
dynamic allocation  disabled (malloc stubs that trap)
optimization        -Ofast; compare -O2 size/speed
```

Confirm by disassembly that representative kernels contain MVE instructions.

---

## 14. First milestone: KIN-ASR-600K

Phase 1 target. Validates the complete system.

```
Stage A     2 × 80 channels
Stage B     4 × 128 channels
Stage C     3 × 160 channels
vocabulary  384 wordpieces
beam        4
adapter     rank-8 (80-dim stem)
archetypes  8
neural NVM  ~500–600 KiB
ITN         numbers and times only (dates, currency, measurements Phase 2)
```

Scale up only after the 600K system meets RTF targets, Levels 1–2 improve WER for
≥ 3 test speakers, and the correction flow works end-to-end.

---

## 15. Ablation order

Reduce in this order if NVM or compute exceeded:

1. Stage-C block C3 rank 2 → 1.
2. Bridge rank 2 → 1.
3. Stage-B blocks 5 → 4.
4. Stage-B width 144 → 128.
5. Stage-C width 192 → 176.
6. Bigram successors per token.
7. Vocabulary 512 → 384.
8. Beam width 6 → 4.
9. Archetypes 16 → 8.
10. Adapter rank 8 → 4 (remove slow group).
11. Correction trie 512 → 256 nodes.
12. ITN scope (drop measurements, keep numbers/times/dates).

**Do not remove:** prefix beam decoder, 12.5 Hz stage, distillation, int16 state
in Stage C/bridge, token fallback pieces, Levels 1–2, confidence scoring, correction
API.

---

## 16. Out of scope for v1

Learned raw-waveform frontends; self-attention/Transformer; Mamba/SSM; autoregressive
neural LMs; floating-point inference; greedy character CTC; off-chip memory; always-on
operation; multi-user speaker identification (reset is the mechanism); neural
punctuation model; neural ITN; any language other than English (foreign words handled
via phonetic fallback + correction learning).

---

## 17. Adaptation and learning timeline

| Time | Event |
|---|---|
| Cold boot | Population CMVN, no archetype, adapter passthrough. Baseline WER. Many words flagged. |
| ~15 seconds | CMVN converges. Spectral normalization active. |
| ~1–2 minutes | Archetype locks. Correction vector applied. |
| First corrections | User teaches 5–10 words. Correction trie begins biasing. Flag rate starts to drop. |
| ~5–10 minutes | Adapter fast group contributing. Session-level adaptation active. |
| 30+ minutes cumulative | Adapted WER targets reachable. Flag rate noticeably lower. |
| Shutdown | State written to last NVM sector. |
| Next boot | State restored. No cold-start penalty. Learned vocabulary intact. |
| Days/weeks | Slow group converges. Vocab frequencies and correction trie mature. Device rarely flags familiar vocabulary. Novel words still flagged and learnable. |
| Reset command | All state cleared. Returns to cold-boot baseline. All learned vocabulary lost. |

---

## 18. Open questions

Record answers in `reports/`.

1. Boost clock under gated burst (Phase 0.1).
2. s4 conv MVE status (Phase 0.3).
3. `arm_svdf_state_s16_s8` cycle cost vs accuracy.
4. Per-tensor SVDF quantization WER cost.
5. PCEN stability vs log-mel + CMN.
6. Actual `MAX_NN_SCRATCH_BYTES`.
7. Bigram 80–140 KiB vs equivalent model weight budget.
8. Adapter confidence signal quality vs prompted enrollment.
9. Optimal archetype count (8 vs 16).
10. Adapter backward gating interval.
11. Write-at-shutdown sufficiency vs periodic writes.
12. Correction trie capacity (512 nodes) — is this enough for a year of use?
13. Confidence threshold adaptation rate — how fast should the threshold rise?
14. ITN ambiguity rate in practice — how often does "one" as article vs number
    cause errors?
15. KIN display constraints — character width, refresh rate, input method
    capabilities — needed to finalize the correction UX.
