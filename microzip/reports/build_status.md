# MicroZip-SVDF-600K — build status

Generated artifacts: `memory_report.json`, `operator_report.json`.
Reproduce everything with:

```bash
cd microzip/python && python3 -m export.build && make -C ../tests/host check
```

## Acceptance criteria (§8.4) — measured where possible

| Criterion | Status | Evidence |
|---|---|---|
| Bit-exact vs Python integer reference, every layer | **PASS** | `tests/host/test_golden.c`, 9/9 kernels, 0 mismatched elements |
| Bit-exact end to end (encoder + CTC logits) | **PASS** | `tests/host/test_stream.c`, 6/6 steps, 0/160 encoder and 0/384 logit mismatches |
| 30 min continuous streaming, no state overflow | **PASS** (host) | 1 800 s → 22 500 encoder steps, 0 blocks with >10% of SVDF state at the rails |
| No dropped 10 ms hops | **PASS** (host) | encoder step count exactly matches the 12.5 Hz schedule |
| Zero dynamic allocation after init, CI-enforced | **PASS** | `tools/ci_no_alloc.sh` |
| No external storage access on the inference path | **PASS** | by construction; all weights are `const` in NVM |
| Neural weights + constants ≤ 1 010 KiB | **PASS** | 549.2 KiB weights + 43.1 KiB aux = 592.3 KiB |
| ASR working set ≤ 512 KiB SRAM | **PASS (partial)** | 74 KiB SVDF state + 5.7 KiB conv history + 3 KiB activations + 32 KiB scratch cap; audio rings and decoder buffers included, frontend workspace measured on target |
| Total image ≤ 2 048 KiB | **not measured** | needs a target link |
| Worst-case low-rate interval < 64 ms at sustained clock | **not measured** | Phase 0 |
| Beam beats greedy by ≥ 10% relative | **not measured** | needs a trained model and a test set |
| Committed prefixes never retracted | **PASS** | `tests/host/test_decoder.c` |
| WER targets | **not measured** | needs training (§9) |

## Deviations from the spec, recorded rather than absorbed

1. **§6.1 full-model weight table.** Recomputing §6.4 as literally specified
   gives **876 KiB**, not the 796 KiB in the table — a +10% deviation, past the
   5% reconcile threshold the spec sets for itself. The gap is the two
   inter-stage downsamplers (21 KiB) and rank-2 accounting in C3 and the
   bridge. The 600K configuration we build is unaffected and lands at 549 KiB,
   inside §12's 500–600 KiB range. Run
   `python3 -m export.build --config MicroZip-SVDF-v1.1` to regenerate the full
   figure.

2. **Phase 0 was not run** — no hardware in this session. See
   `phase0_status.md` for what that invalidates and what it does not.

3. **Weights are generated, not trained.** §9 training does not exist yet. The
   weights are deterministic from a fixed seed so that every system-level
   property above is genuinely testable; accuracy numbers are not, and none are
   claimed. Swapping in trained tensors is confined to
   `python/export/weights.py`.

4. **Frontend FFT is a self-contained integer radix-2**, not CMSIS-DSP, so the
   frontend builds and regresses on a host. §0.2 should benchmark both before
   this is settled.

5. **PCEN is kept** (§5 permits a log-mel + CMN fallback). It is numerically
   stable in the host test; the §15 question 5 decision needs real audio.

## Two bugs the bit-exactness harness caught

Both were invisible to inspection and would have been extremely expensive to
find on target:

- **Requantization rounding.** `arm_nn_divide_by_power_of_two` uses
  `remainder_mask >> 1` as its threshold and corrects on the sign of the
  *result*, not the dividend. The obvious from-memory implementation is off by
  one LSB on roughly 3% of elements.
- **`arm_hard_swish_precise_s8`'s `prescale` is a shift count, not a
  multiplier**, and the kernel *subtracts* the input zero point. The header does
  not say either; the source does. Getting it wrong pinned 63% of outputs to
  −128.

A third, `mz_stem`'s S1 history being stored `[time][freq][ch]` when the
depthwise wrapper reads NHWC as `[freq][time][ch]`, was caught by the
end-to-end stream comparison after all nine per-kernel cases already passed —
which is the argument for having both levels of test.
