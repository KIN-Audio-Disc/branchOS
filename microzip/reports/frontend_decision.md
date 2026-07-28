# Frontend: why it is log-mel + CMN, and why the FFT is integer on both sides

`src/frontend/frontend.c` and `python/intref/frontend.py` are a bit-exact pair,
checked by `tests/host/test_frontend.c`. This records the two decisions that
got them there, both of which started as bugs that no test could see.

## 1. PCEN is gone

§5 specifies PCEN with a log-mel + per-bin mean fallback. The fixed-point PCEN
was implemented first and measured:

- **92% of outputs were exactly zero** (p50 and p90 both 0.0).
- Root cause: with `delta = 65536` and `r = 0.5`, `sqrt(ratio + 65536) - 256`
  integer-rounds to zero across most of the mel range.
- Separately, `_pow_fixed()` in the Python reference and `mz_pow_fixed()` in C
  did not agree, so neither could arbitrate the other.

Replaced with the sanctioned fallback: `log2(mel + 1)` in Q8 via a 64-entry
mantissa LUT with linear interpolation, then per-bin running-mean subtraction
(`b = 1/64` at 100 Hz, a ~0.6 s window), then a gain into int8.

`FEATURE_GAIN` / `FEATURE_SHIFT` were swept over 48 Speech Commands clips.
`(3, 3)` clipped 40.6% of bins. **`(1, 5)`** lands at std 30.5, 65% nonzero,
0.33% clipped, and is what ships.

## 2. The reference FFT was float, so the two sides were never twins

The Python reference computed the power spectrum with `np.fft.rfft` on float64
and rescaled it into the C's Q-format. The C ran an integer radix-2 FFT. These
agree to a few percent — invisible under PCEN's compression, and decisive once
a logarithm is applied to the result.

Two consequences, and the second is the expensive one:

- **No golden vector could ever reconcile them.** A frontend parity test was
  therefore never written, which is why the frontend was the one stage with no
  host coverage at all — and why a C frontend still computing PCEN shipped
  against a model trained on log-mel + CMN, with every downstream kernel
  bit-exact and the device firing keywords at background noise.
- **The integer FFT was quietly starved of precision.** It scales by 1/2 at
  each of 9 stages to stay inside int32. Starting from a windowed int16 frame,
  a low-energy mel bin ends up with single-digit counts and a relative error
  near 100%.

Both fixed together:

- The reference now runs the **same integer FFT**, vectorized over frames
  (`intref.frontend.int_fft`), including the `>>15` twiddle rounding and the
  `>>1` per-stage scaling. C's arithmetic right shift and NumPy's `>>` on
  signed integers both floor, so the two match bit for bit.
- Twiddles are a **generated table** (`mz_tw_cos_q15` / `mz_tw_sin_q15`) shared
  by both sides. They used to be computed on the target with a Horner sine
  approximation, which left the two free to disagree in the last bit of every
  butterfly.
- The windowed frame is **pre-shifted by `MZ_FFT_PRESCALE = 8`** before the
  FFT, and the `2 * 8` bits come back out of the power spectrum. Every
  downstream scale is unchanged; the low bits now carry information.

`test_frontend.c` feeds a chirp-plus-noise PCM vector through the C frontend
and compares against the reference: **0 of 2560 bins mismatched**. It also
fails if the reference features are mostly zero, because a silent frontend
otherwise passes a parity test by accident — which is exactly how PCEN would
have passed one.

## What this cost

The features changed, so the distilled student was retrained on them. See
`reports/kws_training.md`.
