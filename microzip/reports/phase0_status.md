# Phase 0 — status: NOT RUN (no target hardware in this session)

Spec §2 makes Phase 0 a hard gate: nothing else starts until 0.1, 0.2 and 0.3
are measured **on an Apollo510D Lite**. That measurement was not possible here,
so this file records what was built instead, and exactly what has to be
measured before any of it is trusted.

## What was built without the gate

Phase 0 decides *how big* the model may be. It does not change the shape of the
system around the model: frontend, static executor, exporter, decoder, memory
accounting and the bit-exactness harness are all identical whichever way the
gate falls. Those were built, at the §12 600K size — the configuration the spec
already designates as the one to build first and the one that survives even the
80–150 MMAC/s middle band.

If Phase 0 comes back **below 80 MMAC/s**, the ablation ladder (§13) applies to
`python/model/config.py` alone; nothing in `src/` changes shape.

**No number in this repository is a measurement.** Cycle counts, MMAC/s,
sustained clock and worst-case interval are all still unknown.

## 0.1 — turboSPOT sustained behaviour

Not run. Procedure: bare-metal MVE int8 matmul loop for 10 minutes at the
highest clock the SDK grants; record achieved clock over time, whether the SoC
falls back to 96 MHz, thermals and current draw. Output → `phase0_clock.md`.

The v1.0 assumption of 250 MHz is a boost mode; the sustained baseline is
96 MHz (§1). Every timing budget in §8.3 is against the *sustained* clock.

## 0.2 — Kernel microbenchmarks

Not run. The shapes to benchmark are already enumerated per layer in
`operator_report.json` (symbol, dims, quantization, scratch), so the benchmark
harness can read them rather than re-deriving them. Benchmark at both 96 MHz
and turbo with production flags. Output → `phase0_kernels.md`.

For the 600K configuration the per-encoder-step work is:

| Stage | Rate | Blocks | d_model | SVDF feature MACs/step |
|---|---|---|---|---|
| A | 50 Hz | 2 | 80 | 6 400 each |
| B | 25 Hz | 4 | 128 | 16 384 each |
| C | 12.5 Hz | 3 | 160 | 25 600 (C2: 51 200) |
| bridge | 12.5 Hz | 1 | 160 | 51 200 |

## 0.3 — int4 backend reality check

Not run. The contradiction is real and still unresolved: the header note on
`arm_convolve_wrapper_s4_get_buffer_size_mve` says s4 conv has no MVE
implementation and falls back to DSP, while the README operator matrix lists
int4 Conv2D/DepthwiseConv2D as MVE-capable.

The build already takes the conservative side of that disagreement: **int4 is
used only on dense projections**, never on the convolution path (§6.2 kernel
policy). `tools/check_disasm.sh` fills in the `backend` column of
`operator_report.json` from a target ELF and flags any layer that reports C or
DSP where MVE was expected.

## Gate criteria, for whoever runs this

| Measured sustained int8 throughput | Action |
|---|---|
| > 150 MMAC/s | Phase 4 full model is in scope |
| 80–150 MMAC/s | 600K only — which is what is built |
| < 80 MMAC/s | Stop; shrink further than §13 allows |
