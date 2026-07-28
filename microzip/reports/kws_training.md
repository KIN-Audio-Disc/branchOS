# MicroZip-SVDF-KWS — training, quantization and threshold selection

35-keyword spotter (Speech Commands v2) plus a silence class, distilled from a
pretrained teacher into the MicroZip-SVDF encoder and deployed as int8/int4.

## Pipeline

```bash
cd microzip/python
python -m train.prepare                  # splits, features, silence crops
python -m train.teacher                  # cache AST teacher logits
python -m train.distill                  # CE + KD, 30 epochs
python -m train.eval_int                 # float vs integer accuracy
python -m export.build --config MicroZip-SVDF-KWS \
    --from-checkpoint ~/.cache/microzip_data/cache/student.pt
```

## Data

Speech Commands v2, official speaker-disjoint splits from `validation_list.txt`
and `testing_list.txt`. Silence is cropped from the dataset's own
`_background_noise_` with random gain in [0.05, 1.0]: 800 clips for train, 200
each for val and test. Train subset 30,000 clips → 30,800 with silence.

Features are extracted by `intref.frontend.Frontend` — the bit-exact twin of
the C frontend — not by a float approximation. There is therefore no
train/deploy feature mismatch to debug later.

## Teacher

`MIT/ast-finetuned-speech-commands-v2`, 87M parameters. Measured 98.76% on the
training subset. Its label order differs from ours, so `train/teacher.py`
permutes the logits into `WORDS` order before caching; getting that permutation
wrong trains the student on the wrong words with no visible symptom.

Silence clips get no teacher target (the teacher has no silence class) and are
masked out of the KD term explicitly.

## Student

`MicroZip-SVDF-KWS`: 357.7K parameters, 250.8 KiB of neural weights, 36.5 KiB
of state. Loss `CE + T² · KL(student/T ‖ teacher/T)` with T = 3, SpecAugment
(2 time masks ≤ 12 frames, 2 frequency masks ≤ 8 bins), AdamW at 3e-3 with
OneCycleLR, gradient clip 5.0, 30 epochs on MPS at ~29 s/epoch.

| | accuracy |
|---|---|
| float, validation | 93.05% |
| float, test | 92.79% |
| int8/int4, test (300 clips) | 91.33% |
| quantization cost | 0.67 points |

## Four bugs, and what each one was hiding behind

The first two were caught on the host, before flashing. The last two only
showed up on hardware, because nothing on the host exercised the stage — or, in
the fourth case, the *build* — they lived in.

### Host: two bugs behind "quantization is lossy"

The first integer evaluation came back at **7.00%** against 92.00% float —
chance, near enough. Cosine similarity per layer between the float model and
the integer reference localized both causes immediately, and neither was
quantization.

**1. The stem's S0 convolution padded time symmetrically.** The reference and
the executor both ran `arm_convolve_wrapper_s8` with `padding.w = 2` over a
history exactly `kernel_w` frames deep, then kept the last of the three output
columns. That column's five taps landed on frames t−2, t−1, t and two zeros:
the deployed stem saw three frames of context where the trained one saw five.
The fix is VALID padding in time (`padding.w = 0`), which yields a single
output column with every tap on a real frame. The 50 Hz phase was corrected at
the same time so the grid is 0, 2, 4, … — the phase the strided training graph
produces. Stem cosine went from **−0.54 to +0.99**.

**2. The Python SVDF reference clamped an int16 state to the int8 range.**
`svdf_s8`'s `in_act` defaulted to `(-128, 127)` and was then intersected with
the state range, so for `state_dtype=int16` the intersection stayed at ±127
while the output multiplier still assumed a full ±32767 swing. Every int16
block — all of stage C and the bridge — came out roughly 30× too small
(`|max| = 3` where 99 was expected). The executor was correct here
(`input_activation.min/max` follow `state_is_s16`); the reference was not. The
default now follows the state's own range. Stage C SVDF cosine went from
**+0.45 to +0.97**.

After both: 7.00% → 91.33%. `tests/host/test_golden.c` and `test_stream.c` pass
with zero mismatches, which is what confirms the C and Python fixes are the
same fix.

### Target: the frontend was computing something else entirely

91.33% on the host, flashed, and the board fired keywords continuously at
background noise: 19 detections over a 20 s noise probe, and zero correct
detections over a probe containing ten spoken "yes".

The C frontend was still running **PCEN** while the model had been trained on
**log-mel + CMN**. Everything downstream was bit-exact — that is what
`test_golden` and `test_stream` check — because both start from features the
exporter had already computed in Python. The frontend was the one stage with no
host coverage, so the mismatch was invisible.

Underneath that sat the reason no such test existed: the reference computed its
power spectrum with `np.fft.rfft` on float64 while the target ran an integer
radix-2 FFT, so the two could never have matched bit for bit. Both are fixed —
shared generated twiddles, the same integer FFT in the reference, and 8 bits of
prescale so the FFT's per-stage `1/2` stops starving the quiet mel bins. Detail
in `reports/frontend_decision.md`.

`tests/host/test_frontend.c` now feeds PCM through the C frontend and compares
against the reference: 0 of 2560 bins mismatched. It also fails if the
reference features come out mostly zero, because a silent frontend passes a
parity test by accident — which is how PCEN would have passed one.

Because the features changed, the student was retrained on them.

### Target: the Helium kernels were adding the wrong buffer

Even with the frontend fixed, the board kept scoring 34–38 on pure room noise
where the host peaked at ~14, and the silence logit sat pinned at −128 while
the host averaged +9.0 and never railed. Everything comparable was compared and
came back clean: frontend parity bit-exact, executor parity bit-exact over 48
steps (past the bridge's 32-deep SVDF memory), label table correct, flash
current, the apparent 16 000-sample "deficit" a reporting artifact of reading
`STAT` while the target was still draining the RTT buffer, and the PCM ring
exonerated by `tests/host/test_app.c`.

What none of that could reach is the difference between the two *builds*.
Several `ns-cmsis-nn` kernels take a caller-owned int32 buffer and, under
`ARM_MATH_MVEI`, add it to the accumulator **in place of the bias**:

| kernel | buffer | required contents |
|---|---|---|
| `arm_convolve_s8` | `weight_sum_ctx->buf` | `bias + input_offset * sum(w)` |
| `arm_depthwise_conv_s8_opt` | `weight_sum_ctx->buf` | `bias + input_offset * sum(w)` |
| `arm_svdf_s8` | `ctx->buf` | `input_offset * sum(w)` per output row |

The generic-C and DSP paths do the exact opposite — they add `bias` and
`(void)weight_sum_ctx`. So the two builds compute the same function only when
those buffers hold exactly what `arm_convolve_weight_sum()` and
`arm_depthwise_convolve_weight_sum()` produce. Ours held three different wrong
things:

1. **Every depthwise conv** got the bare `sum(w)` the exporter had been
   emitting since §4.1 was first read — the *weight* sum, with the bias never
   folded in. Blocks, downsamplers and stem S1.
2. **The stem's S0 convolution** got a zeroed static scratch array, so the
   first layer of the network ran with no bias at all.
3. **Every int8-state SVDF** — all of stage A and B — got `nn_scratch`, the
   shared arena, which by that point in the step holds the depthwise im2col of
   the same frame. The core operator was adding the previous layer's
   intermediate data to its own accumulator on every step.

The host suite builds the C path, so all of it was invisible: `test_golden`,
`test_stream` and `test_frontend` were bit-exact throughout, and had no way not
to be.

Fixed by generating the buffers with the kernels' own convention
(`export/weights.py:weight_sums`/`kernel_sums`, and the matching path in
`train/quantize.py`), pointing the executor at them instead of scratch, and
having `mz_executor_init()` refuse to start if any of them is NULL.
`MZ_MAX_WEIGHT_SUM_BYTES` is gone from `model_dims.h`: a scratch constant with
that name is what invited the mistake.

`tests/host/test_weight_sums.c` closes the gap the only way a host can. It
cannot run the Helium path, so it checks the contract instead: every sum buffer
in the graph, recomputed from the same weights and biases the graph points at,
must match exactly. It fails on the old convention on all 19 buffers.

### Target: the PCM ring, cleared rather than assumed

`tests/host/test_app.c` was written for this hunt and stays as coverage. It
pushes 53 120 samples through `mz_app_push_pcm`/`mz_app_service` in 64-, 160-,
233- and 512-sample bursts — the bridge feeds 160 — and requires the encoder
logits to match a flat frontend→executor run over the same PCM. All four match
exactly, with zero dropped samples, so `src/app`'s ring and hop bookkeeping are
correct for any chunk size. A burst wider than `PCM_RING` with no service in
between is checked separately: it must count the loss in `dropped_samples`
rather than wrap silently.

## Threshold selection

`MZ_KWS_MIN_SCORE` and `MZ_KWS_MIN_MARGIN` in `src/decoder/kws.c` are swept
against the trained integer model over 393 held-out keyword clips, replaying
`kws.c`'s own logic (8-step running mean, 10-step refractory, silence never
fires). Units are int8 logits averaged over the window.

| score | margin | correct | wrong word | missed |
|---|---|---|---|---|
| 8 | 2 | 85.0% | 11.2% | 3.8% |
| 8 | 6 | 81.9% | 1.5% | 16.5% |
| 10 | 2 | 86.5% | 8.7% | 4.8% |
| **12** | **4** | **84.0%** | **3.1%** | **13.0%** |
| 16 | 4 | 74.0% | 1.0% | 24.9% |
| 20 | 4 | 38.4% | 0.0% | 61.6% |

Shipping **(12, 4)**. The margin trades wrong-word firings against misses; the
score floor is what keeps room tone quiet, so it carries the conservative end
of the trade. Past a score floor of 16 the hit rate collapses without buying
much.

No silence clip fired at any setting in the sweep, but the test split holds
only 7 of them — that is not evidence of a low false-alarm rate on continuous
room audio, and the live figure should be measured over the mic bridge rather
than inferred from this table.

## Live

```bash
microzip/tools/mic_bridge.py --mic 1 --seconds 15
```

Detections arrive as `KEY <word> score=N margin=N` on the `mztxt` channel.
