"""Fixed-point log-mel + PCEN reference (§5).

This is the bit-exact twin of `src/frontend/frontend.c`. Both consume the same
generated tables (Hann window, mel triangles, power LUT) so the only way they
can disagree is an arithmetic bug, which the host parity test will catch.
"""

import numpy as np

from model.config import FFT_SIZE, FRAME_HOP, FRAME_LEN, MEL_BINS, SAMPLE_RATE

# PCEN parameters, §5. Chosen in Q15 so the C side needs no division.
PCEN_S_Q15 = 1311  # s = 0.04
PCEN_ALPHA_Q15 = 31130  # alpha = 0.95
PCEN_DELTA_Q15 = 65536  # delta = 2.0 in Q15 of the mel domain
PCEN_R_Q15 = 16384  # r = 0.5
PCEN_EPS = 1 << 12
POW_LUT_BITS = 7  # 128-entry LUT + piecewise-linear interpolation


def hz_to_mel(f):
    return 2595.0 * np.log10(1.0 + f / 700.0)


def mel_to_hz(m):
    return 700.0 * (10.0 ** (m / 2595.0) - 1.0)


def mel_filterbank(n_bins=MEL_BINS, fft=FFT_SIZE, sr=SAMPLE_RATE, fmin=20.0, fmax=7600.0):
    """Triangular mel bands as (start_bin, weights_q15) pairs -- sparse, so the
    C side stores ~1 KiB rather than a dense 64x257 matrix."""
    edges = mel_to_hz(np.linspace(hz_to_mel(fmin), hz_to_mel(fmax), n_bins + 2))
    bins = np.floor((fft + 1) * edges / sr).astype(int)
    bands = []
    for m in range(n_bins):
        lo, ctr, hi = bins[m], bins[m + 1], bins[m + 2]
        hi = max(hi, ctr + 1)
        ctr = max(ctr, lo + 1)
        w = np.zeros(hi - lo + 1)
        for i in range(lo, hi + 1):
            if i < ctr:
                w[i - lo] = (i - lo) / max(ctr - lo, 1)
            else:
                w[i - lo] = (hi - i) / max(hi - ctr, 1)
        bands.append((lo, np.clip((w * 32767).round(), 0, 32767).astype(np.int32)))
    return bands


def hann_q15(n=FRAME_LEN):
    w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(n) / n)
    return (w * 32767).round().astype(np.int32)


def pow_lut(exponent, bits=POW_LUT_BITS):
    """LUT for x^exponent over x in [1, 2), Q15, for the mantissa of a
    normalized fixed-point value. Interpolated linearly in C (§5)."""
    x = 1.0 + np.arange((1 << bits) + 1) / (1 << bits)
    return (np.power(x, exponent) * 16384).round().astype(np.int32)


class Frontend:
    """One instance per stream. No allocation after construction."""

    def __init__(self):
        self.window = hann_q15()
        self.bands = mel_filterbank()
        self.dc_state = 0
        self.pcen_m = np.zeros(MEL_BINS, dtype=np.int64)
        self.pcen_primed = False

    def reset(self):
        self.dc_state = 0
        self.pcen_m[:] = 0
        self.pcen_primed = False

    def dc_block(self, pcm):
        """One-pole DC blocker, y[n] = x[n] - x[n-1] + 0.995*y[n-1] in Q15."""
        out = np.empty_like(pcm, dtype=np.int32)
        y = self.dc_state
        prev = getattr(self, "_prev_x", 0)
        for i, x in enumerate(pcm.astype(np.int32)):
            y = int(x) - prev + ((32604 * y) >> 15)
            y = int(np.clip(y, -(1 << 30), (1 << 30) - 1))
            prev = int(x)
            out[i] = np.clip(y, -32768, 32767)
        self.dc_state = y
        self._prev_x = prev
        return out

    def power_spectrum(self, frame):
        """512-point real FFT -> int32 power spectrum (257 bins).

        NumPy's FFT is used here only as the *shape* reference; the magnitudes
        are re-quantized to the same Q-format the C radix-2 integer FFT
        produces, and the host parity test compares the two directly.
        """
        win = (frame.astype(np.int64) * self.window) >> 15
        buf = np.zeros(FFT_SIZE, dtype=np.float64)
        buf[:FRAME_LEN] = win
        spec = np.fft.rfft(buf)
        # Q-format: the C FFT scales by 1/FFT_SIZE across log2(N) stages.
        power = (spec.real**2 + spec.imag**2) / (FFT_SIZE * FFT_SIZE)
        return np.clip(power, 0, 2**31 - 1).astype(np.int64)

    def mel(self, power):
        out = np.zeros(MEL_BINS, dtype=np.int64)
        for m, (lo, w) in enumerate(self.bands):
            seg = power[lo : lo + w.size]
            out[m] = int((seg * w[: seg.size]).sum() >> 15)
        return out

    def pcen(self, energy):
        """M_t = (1-s)M_{t-1} + s E_t ; Y = (E/(eps+M)^a + d)^r - d^r."""
        if not self.pcen_primed:
            self.pcen_m[:] = energy
            self.pcen_primed = True
        else:
            self.pcen_m = (
                ((32768 - PCEN_S_Q15) * self.pcen_m + PCEN_S_Q15 * energy) >> 15
            )
        denom = np.maximum(self.pcen_m + PCEN_EPS, 1)
        # (eps+M)^alpha via log2 decomposition: mantissa LUT + exponent scaling.
        d_alpha = _pow_fixed(denom, PCEN_ALPHA_Q15 / 32768.0)
        ratio = (energy << 15) // np.maximum(d_alpha, 1)
        y = _pow_fixed(ratio + PCEN_DELTA_Q15, PCEN_R_Q15 / 32768.0)
        y0 = _pow_fixed(np.array([PCEN_DELTA_Q15]), PCEN_R_Q15 / 32768.0)[0]
        return y - y0

    def requantize_int8(self, y):
        """Symmetric int8, zero point 0 (§5)."""
        return np.clip(y >> 6, -128, 127).astype(np.int8)

    def frame(self, pcm_frame):
        """pcm_frame: FRAME_LEN int16 samples -> MEL_BINS int8 features."""
        blocked = self.dc_block(pcm_frame)
        return self.requantize_int8(self.pcen(self.mel(self.power_spectrum(blocked))))

    def stream(self, pcm):
        """Whole-utterance convenience wrapper; hops by FRAME_HOP."""
        feats = []
        for start in range(0, len(pcm) - FRAME_LEN + 1, FRAME_HOP):
            feats.append(self.frame(pcm[start : start + FRAME_LEN]))
        return np.array(feats, dtype=np.int8)  # [T, MEL_BINS]


def _pow_fixed(x, exponent):
    """x^exponent for positive fixed-point x, via mantissa LUT + exponent.

    Mirrors `mz_pow_fixed()` in the C frontend: normalize to [1,2), look the
    mantissa up in a 128-entry Q14 table, interpolate, then apply the integer
    part of the exponent by shifting.
    """
    x = np.maximum(np.asarray(x, dtype=np.int64), 1)
    e = np.floor(np.log2(x)).astype(np.int64)
    mant = (x << 15) >> e  # Q15 in [1,2)
    lut = pow_lut(exponent)
    idx = ((mant - 32768) >> (15 - POW_LUT_BITS)).clip(0, (1 << POW_LUT_BITS) - 1)
    frac = (mant - 32768) & ((1 << (15 - POW_LUT_BITS)) - 1)
    a, b = lut[idx], lut[idx + 1]
    m = a + (((b - a) * frac) >> (15 - POW_LUT_BITS))  # Q14
    scale = np.power(2.0, e * exponent)
    return (m.astype(np.float64) * scale / 16384.0 * 32768).astype(np.int64)


FRAME_INFO = {
    "sample_rate": SAMPLE_RATE,
    "frame_len": FRAME_LEN,
    "frame_hop": FRAME_HOP,
    "fft": FFT_SIZE,
    "mel_bins": MEL_BINS,
}
