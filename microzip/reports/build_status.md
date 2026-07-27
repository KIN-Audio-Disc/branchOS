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
| Total image ≤ 2 048 KiB | **PASS** | 1 023 824 B text+data linked into the 1 179 648 B app partition |
| Worst-case low-rate interval < 64 ms at sustained clock | **PASS** | 47.4 ms/interval measured on target at 96 MHz (`phase0_kernels.md`) |
| Real-time on target with a live microphone | **PASS** | RTF 0.597, 0 dropped hops, 4.44 s of MacBook mic audio over the RTT bridge |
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

2. **Phase 0 has now been run on hardware.** `phase0_clock.md` and
   `phase0_kernels.md` carry the measurements; `phase0_status.md` is superseded
   except for §0.3, the int4 disassembly check, which is still open. The gate
   came back at **358.3 MMAC/s sustained**, above the 150 MMAC/s threshold, so
   the full model is in scope on compute grounds. turboSPOT never engaged —
   `SystemCoreClock` reads 96 MHz in both perf modes — so every timing figure is
   at the sustained clock, which is what §1 asks for anyway.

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

## On-target status

The firmware boots straight into `mz_bridge_run()` when built with
`-DAP510_ENABLE_MICROZIP_BRIDGE=ON`, streaming microphone audio in over a
J-Link RTT down-channel and returning transcript, endpoints and timing. The
creative runtime is deliberately not started in that build: `--gc-sections`
then drops the display/WASM/BLE statics, which is what makes the model state
fit (bss 1 964 868 → 1 210 484 bytes).

**The transcript is not English.** The weights are still the deterministic
placeholders from `python/export/weights.py`, so the decoder emits well-formed
wordpiece sequences that mean nothing. What the on-target run demonstrates is
that the frontend, executor, all 9 kernels, the scheduler, the decoder and the
endpointer run in real time on the target against live audio without dropping a
hop. Accuracy needs §9 training and is not claimed.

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
