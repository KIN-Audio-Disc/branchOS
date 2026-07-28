#!/usr/bin/env python3
"""Tune the log-domain PCEN tail against the three things it exists to do.

    python3 microzip/tools/pcen_sweep.py --clips 24

The previous frontend constants were swept on one metric -- how much of the
int8 range the features used. That is necessary and nowhere near sufficient for
a portable device: it says nothing about whether the same words look the same
when the talker moves closer, and nothing about whether speech is separable
from room tone. All three are measured here:

  level invariance   the same clip at -18 dB and +12 dB, mean |feature delta|.
                     This is PCEN's entire purpose and the reason a MEMS mic at
                     arm's length and at 2 m must not look like two corpora.
  separability       d' between speech frames and noise-only frames, using the
                     feature statistic the gate head actually sees. This is
                     "eliminate silence and noise accurately", as a number.
  range use          std, clipped fraction, nonzero fraction -- the old
                     criteria, kept so a winner cannot quietly wreck them.

The log-mel is computed once per clip and every parameter set is applied to the
cached result, so the grid costs one FFT pass, not one per combination.
"""

import argparse
import glob
import itertools
import os
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "python"))

from intref import frontend as FE  # noqa: E402


def load_clips(n, seed=4):
    """Speech from LibriSpeech; falls back to Speech Commands if it is not
    downloaded yet. Both are real recordings, which is the point."""
    import soundfile as sf

    roots = [
        os.path.expanduser("~/.cache/microzip_data/LibriSpeech/dev-clean/*/*/*.flac"),
        os.path.expanduser(
            "~/.cache/microzip_data/SpeechCommands/speech_commands_v0.02/*/*.wav"),
    ]
    paths = []
    for pattern in roots:
        paths = sorted(glob.glob(pattern))
        if paths:
            break
    if not paths:
        raise SystemExit("no audio found -- run train.asr_prepare or train.prepare first")
    rng = np.random.default_rng(seed)
    picked = rng.choice(len(paths), size=min(n, len(paths)), replace=False)
    out = []
    for i in picked:
        pcm, sr = sf.read(paths[int(i)], dtype="int16")
        if sr == FE.SAMPLE_RATE and pcm.size > FE.SAMPLE_RATE // 2:
            out.append(pcm[: FE.SAMPLE_RATE * 6])
    return out


def scaled(pcm, db):
    return np.clip(pcm.astype(np.float64) * (10.0 ** (db / 20.0)), -32768, 32767).astype(np.int16)


def noisy(pcm, rng, sigma):
    return np.clip(pcm.astype(np.float64) + rng.normal(0, sigma, pcm.size),
                   -32768, 32767).astype(np.int16)


def apply_tail(logmel, params):
    fe = FE.Frontend()
    out = np.empty(logmel.shape, dtype=np.int8)
    for t, y in enumerate(logmel):
        out[t] = fe.tail(y, **params)
    return out


def d_prime(speech, noise):
    """Separability of the per-frame feature energy, the statistic a gate head
    keys on. Reported in standard deviations, so 2.0 is a clean split."""
    a = np.abs(speech.astype(np.float64)).mean(axis=1)
    b = np.abs(noise.astype(np.float64)).mean(axis=1)
    var = 0.5 * (a.var() + b.var())
    return float(abs(a.mean() - b.mean()) / np.sqrt(var + 1e-9))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--clips", type=int, default=24)
    ap.add_argument("--quiet-db", type=float, default=-18.0)
    ap.add_argument("--loud-db", type=float, default=12.0)
    ap.add_argument("--noise-sigma", type=float, default=120.0)
    ap.add_argument("--top", type=int, default=12)
    args = ap.parse_args()

    rng = np.random.default_rng(9)
    clips = load_clips(args.clips)
    print(f"pcen sweep: {len(clips)} clips, "
          f"level test {args.quiet_db:+.0f} dB vs {args.loud_db:+.0f} dB")

    # One FFT pass per condition, reused by every parameter set.
    cache = []
    for pcm in clips:
        noise = noisy(np.zeros(FE.SAMPLE_RATE * 2, dtype=np.int16), rng, args.noise_sigma)
        cache.append({
            "ref": FE.Frontend().logmel_stream(pcm),
            "quiet": FE.Frontend().logmel_stream(scaled(pcm, args.quiet_db)),
            "loud": FE.Frontend().logmel_stream(scaled(pcm, args.loud_db)),
            "noise": FE.Frontend().logmel_stream(noise),
        })
    print(f"pcen sweep: log-mel cached ({sum(c['ref'].shape[0] for c in cache)} frames)")

    grid = list(itertools.product(
        [0, 128, 192, 232, 256],      # alpha: 0 = no AGC, 256 = full CMN
        [(1, 5), (1, 4), (3, 6)],     # (gain, shift)
        [5, 6, 7],                    # cmn_shift = PCEN's smoother s
        [(127, 0), (48, 1), (32, 1), (48, 2)],  # (knee, compress); 127/0 = off
    ))

    rows = []
    for alpha, (gain, shift), cmn_shift, (knee, compress) in grid:
        p = dict(alpha=alpha, gain=gain, shift=shift, cmn_shift=cmn_shift,
                 knee=knee, compress=compress)
        drift, dp, stds, clip, nz = [], [], [], [], []
        for c in cache:
            q = apply_tail(c["quiet"], p).astype(np.float64)
            ln = apply_tail(c["loud"], p).astype(np.float64)
            n = min(q.shape[0], ln.shape[0])
            drift.append(np.abs(q[:n] - ln[:n]).mean())
            ref = apply_tail(c["ref"], p)
            dp.append(d_prime(ref, apply_tail(c["noise"], p)))
            stds.append(ref.std())
            clip.append(np.mean(np.abs(ref) >= 127))
            nz.append(np.mean(ref != 0))
        rows.append((float(np.mean(drift)), float(np.mean(dp)), float(np.mean(stds)),
                     float(np.mean(clip)), float(np.mean(nz)), p))

    # Rank: level invariance first, separability second -- a frontend that is
    # not level invariant costs accuracy on every clip recorded at a different
    # distance, which no threshold can recover.
    usable = [r for r in rows if r[2] > 12.0 and r[3] < 0.02 and r[4] > 0.5]
    if not usable:
        print("warning: no combination met the range criteria; showing all")
        usable = rows
    usable.sort(key=lambda r: (r[0] / max(r[1], 1e-6)))

    print(f"\n{'drift':>7} {'d-prime':>8} {'std':>6} {'clip%':>6} {'nz%':>6}  parameters")
    for drift, dp, std, clip, nz, p in usable[: args.top]:
        print(f"{drift:7.2f} {dp:8.2f} {std:6.1f} {clip*100:6.2f} {nz*100:6.1f}  "
              f"alpha={p['alpha']:>3} gain={p['gain']} shift={p['shift']} "
              f"cmn={p['cmn_shift']} knee={p['knee']} compress={p['compress']}")

    base = [r for r in rows if r[5] == dict(alpha=256, gain=1, shift=5, cmn_shift=6,
                                            knee=127, compress=0)]
    if base:
        d, dp, std, clip, nz, _ = base[0]
        print(f"\n{d:7.2f} {dp:8.2f} {std:6.1f} {clip*100:6.2f} {nz*100:6.1f}  "
              f"<- shipped log-mel + CMN (alpha=256, no knee)")

    best = usable[0][5]
    print(f"\nwinner: PCEN_ALPHA_Q8 = {best['alpha']}, PCEN_KNEE = {best['knee']}, "
          f"PCEN_COMPRESS_SHIFT = {best['compress']}, CMN_SHIFT = {best['cmn_shift']}, "
          f"FEATURE_GAIN = {best['gain']}, FEATURE_SHIFT = {best['shift']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
