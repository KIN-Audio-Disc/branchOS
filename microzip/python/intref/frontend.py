"""Fixed-point log-mel + per-bin mean subtraction reference (§5).

This is the bit-exact twin of `src/frontend/frontend.c`, down to the integer
FFT. Both consume the same generated tables -- Hann window, mel triangles,
twiddles, log2 mantissa LUT -- so the only way they can disagree is an
arithmetic bug, which `tests/host/test_frontend.c` will catch.

PCEN was the original §5 choice and is gone; see reports/frontend_decision.md.
"""

import functools

import numpy as np

from model.config import FFT_SIZE, FRAME_HOP, FRAME_LEN, MEL_BINS, SAMPLE_RATE

# Per-bin running mean (§5): the log-mel value is a strictly positive,
# slowly-drifting quantity, so without this the int8 feature is one-sided and
# uses half its range. b = 1/64 at 100 Hz is a ~0.6 s adaptation window.
CMN_SHIFT = 5
# Post-CMN gain. Measured over 48 Speech Commands clips: this lands the feature
# distribution at std 30.5, 65% nonzero, 0.33% clipped. Sweep is in
# reports/frontend_decision.md.
FEATURE_GAIN = 1
FEATURE_SHIFT = 5
LOG_LUT_BITS = 6

# ---- PCEN, in the log domain (§5, reports/frontend_decision.md) -------------
#
# The literal §5 formula -- E/(eps+M)^alpha, then (.+delta)^r - delta^r -- was
# implemented, measured, and abandoned: in fixed point it collapsed 92% of its
# output to exactly zero, and it needs a per-bin division and a fractional
# power that no LUT made well-conditioned.
#
# Taking the logarithm first turns both of PCEN's parts into operations this
# frontend already does exactly:
#
#   AGC          log(E) - alpha*log(M)      a shift and a subtract, not a divide
#   compression  soft knee on the result    a shift, not a fractional power
#
# The running mean M is the same per-bin smoother CMN already maintained, so
# PCEN costs no extra state and no extra table. ALPHA_Q8 = 256 with the knee
# disabled reproduces the previous log-mel + CMN output bit for bit, which is
# what makes this safe to land: the old behaviour is a point in the new
# parameter space, and tests/host/test_frontend.c holds both sides to it.
#
#   alpha = 0    no AGC at all, absolute loudness passes through (plain log-mel)
#   alpha = 1    full AGC, every bin normalized to its own running level (CMN)
#
# Values below are chosen by tools/pcen_sweep.py; see reports/pcen_tuning.md.
# The sweep's verdict, which is not what it was set up to find: alpha wants to
# stay at full AGC. The old log-mel + CMN frontend already had PCEN's AGC term
# -- subtracting a per-bin running log level *is* log-domain AGC with alpha=1.
# What it was missing is the compression, and that is where the level
# invariance comes from: mean |feature delta| between the same clip at -18 dB
# and +12 dB falls 22.3 -> 15.9, and clipping goes to zero.
PCEN_ALPHA_Q8 = 256
PCEN_KNEE = 32
PCEN_COMPRESS_SHIFT = 1
# The integer FFT scales by 1/2 per stage (1/N overall) to stay in int32. With
# an int16 input that leaves a low-energy mel bin with a handful of counts and
# a relative error near 100% -- invisible under PCEN's compression, ruinous
# under a logarithm. Pre-shifting the windowed frame buys 8 bits of mantissa;
# the extra 2*8 bits come back out of the power spectrum, so every downstream
# scale is unchanged.
FFT_PRESCALE = 8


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


def twiddles_q15(fft=FFT_SIZE):
    """Q15 cos/sin twiddles, emitted as a generated table.

    They used to be computed on the target with a Horner sine approximation,
    which meant the C and the reference could disagree in the last bit of every
    butterfly with nothing to catch it. A shared table removes the question.
    """
    theta = 2.0 * np.pi * np.arange(fft // 2) / fft
    return (np.cos(theta) * 32767).round().astype(np.int64), \
           (np.sin(theta) * 32767).round().astype(np.int64)


def _bit_reverse_index(n):
    bits = int(np.log2(n))
    idx = np.arange(n)
    out = np.zeros(n, dtype=np.int64)
    for b in range(bits):
        out |= ((idx >> b) & 1) << (bits - 1 - b)
    return out


@functools.lru_cache(maxsize=4)
def _fft_tables(n):
    """Twiddles, twiddle strides and the bit-reversal permutation.

    Cached: feature extraction runs this per frame over millions of frames, and
    rebuilding a 256-entry cosine each time dominates the transform itself.
    """
    tw_cos, tw_sin = twiddles_q15(n)
    return tw_cos, tw_sin, _bit_reverse_index(n)


def int_fft(re, im):
    """Radix-2 DIT FFT in int64, bit-exact with `fft()` in frontend.c.

    Operates on a trailing axis of length FFT_SIZE so a whole utterance of
    frames goes through at once; the arithmetic per butterfly is identical to
    the scalar C loop, including the >>15 twiddle rounding and the >>1
    per-stage scaling (both floor, matching C's arithmetic right shift).
    """
    n = re.shape[-1]
    tw_cos, tw_sin, perm = _fft_tables(n)
    re = re[..., perm].astype(np.int64).copy()
    im = im[..., perm].astype(np.int64).copy()

    length = 2
    while length <= n:
        half = length // 2
        step = n // length
        c = tw_cos[np.arange(half) * step]
        s = -tw_sin[np.arange(half) * step]
        shape = re.shape[:-1] + (n // length, length)
        r = re.reshape(shape)
        i_ = im.reshape(shape)
        ur, ui = r[..., :half], i_[..., :half]
        lr, li = r[..., half:], i_[..., half:]
        vr = (lr * c - li * s) >> 15
        vi = (lr * s + li * c) >> 15
        top_r, top_i = (ur + vr) >> 1, (ui + vi) >> 1
        bot_r, bot_i = (ur - vr) >> 1, (ui - vi) >> 1
        r[..., :half], i_[..., :half] = top_r, top_i
        r[..., half:], i_[..., half:] = bot_r, bot_i
        re, im = r.reshape(re.shape), i_.reshape(im.shape)
        length <<= 1
    return re, im


def log2_lut(bits=LOG_LUT_BITS):
    """log2(m) for m in [1,2), Q8. 64 entries + 1 for interpolation."""
    m = 1.0 + np.arange((1 << bits) + 1) / (1 << bits)
    return (np.log2(m) * 256.0).round().astype(np.int32)



class Frontend:
    """One instance per stream. No allocation after construction."""

    def __init__(self):
        self.window = hann_q15()
        self.bands = mel_filterbank()
        self.dc_state = 0
        self._mel_mat = None
        self.cmn_mean = np.zeros(MEL_BINS, dtype=np.int64)
        self.primed = False

    def reset(self):
        self.dc_state = 0
        self._prev_x = 0
        self.cmn_mean[:] = 0
        self.primed = False

    def dc_block(self, pcm):
        """One-pole DC blocker, y[n] = x[n] - x[n-1] + 0.995*y[n-1] in Q15.

        The clamps are plain comparisons rather than np.clip, and the loop runs
        over a Python list rather than a NumPy array. This is not a style
        preference: the loop executes 16 000 times per second of audio, and
        np.clip on a scalar builds converters and returns a 0-d array each
        call. The arithmetic is unchanged -- Python ints are arbitrary
        precision and >> floors toward negative infinity either way, which is
        what mz_dc_block() in frontend.c does -- but the whole frontend goes
        from 3.9x to ~59x realtime per core. That is the difference between a
        corpus costing three hours and fifty.

        Note the 2.5x redundancy here is deliberate, not waste: frontend.c
        DC-blocks a full 400-sample frame per 160-sample hop with state carried
        across calls, and this mirrors it exactly. Do not "optimise" it.
        """
        y = self.dc_state
        prev = getattr(self, "_prev_x", 0)
        out = []
        append = out.append
        for x in pcm.astype(np.int32).tolist():
            y = x - prev + ((32604 * y) >> 15)
            if y < -1073741824:  # -(1 << 30)
                y = -1073741824
            elif y > 1073741823:  # (1 << 30) - 1
                y = 1073741823
            prev = x
            append(-32768 if y < -32768 else (32767 if y > 32767 else y))
        self.dc_state = y
        self._prev_x = prev
        return np.array(out, dtype=np.int32)

    def power_spectrum(self, frame):
        """512-point integer FFT -> int32 power spectrum (257 bins).

        This runs the same integer FFT the target does rather than a float
        stand-in. A float reference here is not a reference: it agrees to
        within a few percent, which is invisible under PCEN and decisive under
        a logarithm, and no golden vector can ever reconcile the two.
        """
        win = (frame.astype(np.int64) * self.window) >> 15
        re = np.zeros(FFT_SIZE, dtype=np.int64)
        re[:FRAME_LEN] = win << FFT_PRESCALE
        im = np.zeros(FFT_SIZE, dtype=np.int64)
        re, im = int_fft(re, im)
        # The prescale comes back out here, so mel and log2 see the same
        # Q-format they always did -- only with the low bits actually carrying
        # information.
        power = (re * re + im * im) >> (2 * FFT_PRESCALE)
        return np.clip(power, 0, 2**31 - 1)[: FFT_SIZE // 2 + 1]

    def mel_matrix(self):
        """The sparse bands as a dense [MEL_BINS, FFT/2+1] int64 matrix.

        A matmul over int64 sums exactly the same products in the same order of
        magnitude as the C accumulator loop, so this is a speed change and not
        a numerical one -- and feature extraction runs it a few million times.
        """
        if self._mel_mat is None:
            m = np.zeros((MEL_BINS, FFT_SIZE // 2 + 1), dtype=np.int64)
            for b, (lo, w) in enumerate(self.bands):
                seg = w[: m.shape[1] - lo]
                m[b, lo : lo + seg.size] = seg
            self._mel_mat = m
        return self._mel_mat

    def mel(self, power):
        return self.mel_batch(np.asarray(power)[None, :])[0]

    def mel_batch(self, power):
        """power [T, FFT/2+1] -> [T, MEL_BINS], clamped like the C accumulator."""
        acc = (power.astype(np.int64) @ self.mel_matrix().T) >> 15
        return np.clip(acc, 0, 2**31 - 1)

    def log2_q8(self, x):
        """Integer log2 in Q8. Exact twin of mz_log2_q8() in frontend.c.

        e = position of the top set bit; the mantissa is normalised to [1,2)
        in Q15 and looked up in a 64-entry Q8 table with linear interpolation.
        Well-conditioned everywhere above zero, which is what PCEN was not.
        """
        x = np.maximum(np.asarray(x, dtype=np.int64), 1)
        e = np.floor(np.log2(x.astype(np.float64))).astype(np.int64)
        mant = (x << 15) >> e  # Q15 in [32768, 65536)
        idx = ((mant - 32768) >> (15 - LOG_LUT_BITS)).clip(0, (1 << LOG_LUT_BITS) - 1)
        frac = (mant - 32768) & ((1 << (15 - LOG_LUT_BITS)) - 1)
        lut = log2_lut()
        a, b = lut[idx], lut[idx + 1]
        m = a + (((b - a) * frac) >> (15 - LOG_LUT_BITS))
        return (e << 8) + m

    def tail(self, y, alpha=None, gain=None, shift=None,
             cmn_shift=None, knee=None, compress=None):
        """One frame of log-mel Q8 -> int8 feature, PCEN in the log domain.

        Stateful: advances the per-bin running mean. Parameters are exposed so
        `tools/pcen_sweep.py` can sweep them over cached log-mel without
        re-running the FFT; production always uses the module constants.
        """
        alpha = PCEN_ALPHA_Q8 if alpha is None else alpha
        gain = FEATURE_GAIN if gain is None else gain
        shift = FEATURE_SHIFT if shift is None else shift
        cmn_shift = CMN_SHIFT if cmn_shift is None else cmn_shift
        knee = PCEN_KNEE if knee is None else knee
        compress = PCEN_COMPRESS_SHIFT if compress is None else compress

        if not self.primed:
            self.cmn_mean[:] = y
            self.primed = True

        # AGC: subtract alpha times the running level, not all of it. alpha < 1
        # keeps some absolute loudness, which is what lets the model tell a
        # quiet room from a quiet talker.
        centred = y - ((self.cmn_mean * alpha) >> 8)
        # The smoother tracks the true level, independent of alpha.
        self.cmn_mean = self.cmn_mean + ((y - self.cmn_mean) >> cmn_shift)

        v = (centred * gain) >> shift
        # Soft knee: linear up to `knee`, then compressed. This is PCEN's
        # dynamic-range compression as a shift -- monotonic, exact in integers,
        # and with none of the fractional-power conditioning problems.
        sign = np.sign(v)
        mag = np.abs(v)
        mag = np.where(mag > knee, knee + ((mag - knee) >> compress), mag)
        return np.clip(sign * mag, -128, 127).astype(np.int8)

    def logmel_stream(self, pcm):
        """PCM -> [T, MEL_BINS] log-mel in Q8, before any per-bin adaptation.

        Split out so a parameter sweep pays for the FFT once.
        """
        starts = range(0, len(pcm) - FRAME_LEN + 1, FRAME_HOP)
        blocked = np.stack([self.dc_block(pcm[s: s + FRAME_LEN]) for s in starts]) \
            if len(pcm) >= FRAME_LEN else np.zeros((0, FRAME_LEN), dtype=np.int32)
        if blocked.size == 0:
            return np.zeros((0, MEL_BINS), dtype=np.int64)
        win = (blocked.astype(np.int64) * self.window) >> 15
        re = np.zeros((len(blocked), FFT_SIZE), dtype=np.int64)
        re[:, :FRAME_LEN] = win << FFT_PRESCALE
        im = np.zeros_like(re)
        re, im = int_fft(re, im)
        power = np.clip((re * re + im * im) >> (2 * FFT_PRESCALE),
                        0, 2**31 - 1)[:, : FFT_SIZE // 2 + 1]
        return self.log2_q8(self.mel_batch(power) + 1)

    def frame(self, pcm_frame):
        """pcm_frame: FRAME_LEN int16 samples -> MEL_BINS int8 features.

        log-mel + per-bin running mean (§5 fallback). Fixed-point PCEN was
        measured to collapse 92% of its output to zero -- see
        reports/frontend_decision.md -- and §5 sanctions this fallback
        explicitly.
        """
        blocked = self.dc_block(pcm_frame)
        y = self.log2_q8(self.mel(self.power_spectrum(blocked)) + 1)
        return self.tail(y)

    def stream(self, pcm):
        """Whole-utterance wrapper; hops by FRAME_HOP.

        Identical arithmetic to calling `frame()` in a loop, but the transform
        runs over every frame at once. The DC blocker and the running mean stay
        sequential because they are; only the stateless middle is batched.
        """
        starts = range(0, len(pcm) - FRAME_LEN + 1, FRAME_HOP)
        blocked = np.stack([self.dc_block(pcm[s : s + FRAME_LEN]) for s in starts])
        if blocked.size == 0:
            return np.zeros((0, MEL_BINS), dtype=np.int8)

        win = (blocked.astype(np.int64) * self.window) >> 15
        re = np.zeros((len(blocked), FFT_SIZE), dtype=np.int64)
        re[:, :FRAME_LEN] = win << FFT_PRESCALE
        im = np.zeros_like(re)
        re, im = int_fft(re, im)
        power = np.clip((re * re + im * im) >> (2 * FFT_PRESCALE),
                        0, 2**31 - 1)[:, : FFT_SIZE // 2 + 1]
        logmel = self.log2_q8(self.mel_batch(power) + 1)

        out = np.empty(logmel.shape, dtype=np.int8)
        for t, y in enumerate(logmel):
            out[t] = self.tail(y)
        return out  # [T, MEL_BINS]



FRAME_INFO = {
    "sample_rate": SAMPLE_RATE,
    "frame_len": FRAME_LEN,
    "frame_hop": FRAME_HOP,
    "fft": FFT_SIZE,
    "mel_bins": MEL_BINS,
}
