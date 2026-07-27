# Phase 0.1 — turboSPOT sustained behaviour — MEASURED

Hardware: AP510DL-EVB, J-Link-OB-Apollo4-CortexM (serial 1160003512).
Firmware: `build/mzasr`, `-DAP510_RUN_PHASE0=ON`, GCC `-Ofast -flto`, MVE enabled.
Raw capture: `phase0_raw_swo.log` (195 lines, ITM stimulus port 0).

## Result

| | |
|---|---|
| `SystemCoreClock`, both perf modes | **96 000 000 Hz** |
| Sustained int8 MVE matmul throughput | **358.3 MMAC/s**, flat for the full 10 min |
| Iterations per 5 s window | 86 396–86 399 (spread of 3 in 120 windows) |
| Throttling observed | **none** |

```
[PHASE0] t=5   s  clock=96000000 Hz  iter=86399  it/s=17279  MMAC/s=358.3
[PHASE0] t=300 s  clock=96000000 Hz  iter=86398  it/s=17279  MMAC/s=358.3
[PHASE0] t=600 s  clock=96000000 Hz  iter=86398  it/s=17279  MMAC/s=358.3
```

## Gate (§2)

Measured sustained throughput **358.3 MMAC/s > 150 MMAC/s** →
**the full model is in scope.** The 600K milestone is not forced by compute.

## turboSPOT did not engage

`nsx_set_perf_mode(NSX_PERF_HIGH)` returns success, but `SystemCoreClock`
reads 96 MHz in *both* perf modes, and the kernel sweep at "HIGH" is not faster
than the sweep at "LOW" (it is slightly slower — see below). On this board and
SDK revision the 192/250 MHz turboSPOT modes were never entered.

That does not change any budget in this repo, because §1 already requires
budgeting against the sustained clock rather than boost. **96 MHz is the
operating point, and every timing number in these reports is at 96 MHz.**

Worth resolving before the full model: whether turboSPOT needs a different API,
a power-rail configuration step, or is unavailable on this silicon variant.

## Caveat on the two sweeps

The kernel sweep runs twice, labelled HIGH then LOW. The second (LOW) sweep is
consistently 5–20% *faster* than the first at identical clock — e.g. the
FC_s8 reference kernel goes 117.9 µs → 90.2 µs. Since the clock is identical,
this is warm-up (MRAM cache and branch-predictor state), not a clock effect.
`phase0_kernels.md` reports the warm (second) numbers as the operating point
and notes the cold ones, because steady-state streaming is the warm case.
