# Phase 0.2 — Kernel microbenchmarks — MEASURED

All figures at the sustained **96 MHz** (§2 of `phase0_clock.md`: turboSPOT
never engaged). 1 000 iterations per row, DWT cycle counter, production flags
(`-Ofast -flto`, MVE enabled). Warm numbers; cold numbers in parentheses.

| Kernel | Shape | cyc/call | µs/call | MMAC/s | MACs/call |
|---|---|---:|---:|---:|---:|
| `arm_svdf_s8` | B: 128→128, r1, m12 | 18 560 | 193.3 (195.5) | **84.7** | 16 384 |
| `arm_svdf_s8` | B full: 144→144, r1, m24 | 29 832 | 310.7 (348.7) | 66.7 | 20 736 |
| `arm_svdf_state_s16_s8` | C: 160→160, r1, m24 | 48 782 | 508.1 (601.0) | **50.4** | 25 600 |
| `arm_svdf_state_s16_s8` | C2: 160→160, r2, m32 | 114 094 | 1 188.5 (1 394.3) | 43.1 | 51 200 |
| `arm_svdf_state_s16_s8` | bridge: 160→160, r2, m40 | 136 310 | 1 419.9 (1 690.9) | **36.1** | 51 200 |
| `arm_svdf_state_s16_s8` | C full: 192→192, r1, m32 | 72 258 | 752.7 (890.2) | 49.0 | 36 864 |
| `arm_fully_connected_s4` | CTC 160×384 | 56 507 | 588.6 (646.5) | **104.4** | 61 440 |
| `arm_fully_connected_s4` | CTC full 192×517 | 88 021 | 916.9 (1 041.6) | 108.3 | 99 264 |
| `arm_fully_connected_s8` | 144×144 (endurance ref) | 8 658 | 90.2 (117.9) | **229.9** | 20 736 |
| `arm_depthwise_conv_wrapper_s8` | B: 128 ch, k5 | 3 869 | 40.3 (41.1) | 15.9 | 640 |
| `arm_depthwise_conv_wrapper_s8` | C: 160 ch, k3 | 3 828 | 39.9 (39.9) | 12.0 | 480 |
| `arm_convolve_wrapper_s8` | stem 5×5 | 141 275 | 1 471.6 | 174.0 | 256 000 |

## What this changes

**§15 question 3 — is `arm_svdf_state_s16_s8` fast enough to justify int16
state in Stage C? Answered: it costs roughly 2× per MAC.**

- int8 SVDF: 84.7 MMAC/s
- int16-state SVDF: 36–50 MMAC/s, worst at the rank-2 bridge (36.1)

The int16 path is not a rounding-error difference — the bridge alone is
1.42 ms per 12.5 Hz step, the single most expensive call in the model. §13 lists
int16 state in Stage C and the bridge as **"do not remove first"**, and the
measured end-to-end RTF (0.597, below) says we can afford it. So it stays. But
if the full model is built and the budget tightens, this table says the bridge's
rank-2 int16 SVDF is where the time is, not the CTC head.

**The depthwise wrapper is latency-bound, not throughput-bound.** 40 µs for 640
MACs is 16 MMAC/s — 5× worse than any other kernel. At these tiny per-step
shapes (H=1, W=k) the call overhead dominates the arithmetic. With 8 depthwise
calls per 12.5 Hz step that is ~0.3 ms of pure overhead. Batching the depthwise
across the stage's time steps would recover most of it; not needed at the
current RTF, but it is the cheapest remaining win.

**The stem Conv2D is the single largest non-SVDF cost** at 1.47 ms, and it runs
at 50 Hz — 4× per low-rate interval. It is also the most MVE-efficient kernel in
the model (174 MMAC/s), so the cost is real work, not overhead.

## End-to-end, on target, with a live microphone

Measured by `mz_bridge_run()` over the RTT bridge, 4.44 s of MacBook microphone
audio at 16 kHz:

```
STAT samples=71040 frames=442 steps=56 notes=1 drops=0 msgdrop=0
     cyc_step=4549950 rtf=0.597 clk=96000000
```

| Criterion (§8.3, §8.4) | Requirement | Measured | |
|---|---|---|---|
| Low-rate interval | < 64 ms per 80 ms | **47.4 ms** | PASS |
| Real-time factor | < 1.0 | **0.597** | PASS |
| Dropped 10 ms hops | 0 | **0** | PASS |
| Host write stalls | — | 0 (no back-pressure) | — |

4 549 950 cycles per 12.5 Hz encoder step at 96 MHz = 47.4 ms against an 80 ms
budget. It is self-consistent with the independently computed RTF: 0.597 x 80 ms
= 47.8 ms.

Read `cyc_step` only from the first run after a power-on. Until the fix in
`mz_bridge.c`, `MZ_CMD_RESET` zeroed the cycle accumulator but not the step
counter, so every later run divided a fresh numerator by a cumulative
denominator and reported a `cyc_step` several times too low. `rtf` was never
affected -- both of its terms reset together -- which is why the two agreeing
is the check that matters.

The 47.4 ms includes the frontend (DC block, integer FFT, mel, PCEN), which the
kernel table above does not cover — the encoder kernels alone account for
roughly 20 ms of it.

The margin is 26% of the interval, not the 5× that a boost-clock budget would
have suggested. That is precisely the trap §1 warns about, and the reason this
number is quoted at 96 MHz sustained.

## Not measured

**§0.3, the int4 MVE backend question, is still open.** Resolving it needs
`tools/check_disasm.sh` run against the target ELF to fill in the `backend`
column of `operator_report.json`. The build already takes the conservative side
(int4 only on dense projections, never on the convolution path), and
`arm_fully_connected_s4` at 104 MMAC/s is clearly not falling back to a scalar
loop — but that is inference from throughput, not disassembly.
