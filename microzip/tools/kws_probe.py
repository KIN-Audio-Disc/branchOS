#!/usr/bin/env python3
"""Build a deterministic spoken-keyword probe, and say what the model should do.

    python3 microzip/tools/kws_probe.py --words yes no one two three

Writes a 16 kHz mono WAV of real held-out Speech Commands clips separated by
silence, then runs the *integer reference* -- the same arithmetic the device
executes -- over that exact audio and replays `src/decoder/kws.c`'s decision
logic on the result. What it prints is what the board must print for the same
file:

    microzip/tools/mic_bridge.py --wav <the file it wrote>

That turns "I said yes and nothing happened" into a comparison. Identical
output means the port is correct and the model or the thresholds are the
problem; different output means the target still diverges from the reference,
and the difference localizes where.

The thresholds and window are parsed out of the C sources rather than copied,
so this cannot drift away from what the firmware does.
"""

import argparse
import json
import os
import re
import sys
import wave

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # microzip/
sys.path.insert(0, os.path.join(ROOT, "python"))

SAMPLE_RATE = 16000


def c_constant(path, name):
    """Read a `#define <name> <int>` out of a C source, so this tool and the
    firmware cannot disagree about what the decision layer does."""
    text = open(path).read()
    m = re.search(rf"^#define\s+{name}\s+(-?\d+)", text, re.M)
    if not m:
        raise SystemExit(f"{name} not found in {path}")
    return int(m.group(1))


def pick_clips(words, per_word, seed):
    """Held-out test clips only: a training clip would flatter the result."""
    from train.prepare import CACHE

    paths = json.load(open(os.path.join(CACHE, "test_paths.json")))
    labels = np.load(os.path.join(CACHE, "test_labels.npy"))
    meta = json.load(open(os.path.join(CACHE, "meta.json")))
    rng = np.random.default_rng(seed)

    chosen = []
    for word in words:
        if word not in meta["words"]:
            raise SystemExit(f"'{word}' is not in the model's vocabulary: {meta['words']}")
        idx = np.flatnonzero(labels == meta["words"].index(word))
        if idx.size == 0:
            raise SystemExit(f"no held-out test clips for '{word}'")
        for j in rng.choice(idx, size=min(per_word, idx.size), replace=False):
            chosen.append((word, paths[int(j)]))
    return chosen, meta


def read_clip(path):
    with wave.open(path, "rb") as w:
        if w.getframerate() != SAMPLE_RATE or w.getnchannels() != 1 or w.getsampwidth() != 2:
            raise SystemExit(f"{path} is not 16 kHz mono s16")
        return np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16)


def build_wav(clips, gap_s, lead_s):
    """One clip per gap, so each word gets a clean window and the refractory
    period from the previous one has expired."""
    gap = np.zeros(int(gap_s * SAMPLE_RATE), dtype=np.int16)
    parts = [np.zeros(int(lead_s * SAMPLE_RATE), dtype=np.int16)]
    marks = []
    for word, path in clips:
        pcm = read_clip(path)
        marks.append((word, sum(p.size for p in parts) / SAMPLE_RATE, pcm.size / SAMPLE_RATE))
        parts.append(pcm)
        parts.append(gap)
    return np.concatenate(parts), marks


def replay_kws(logits, words, window, refractory, min_score, min_margin):
    """`mz_kws_step()` in Python, class for class."""
    silence = len(words) - 1
    ring = np.zeros((window, len(words)), dtype=np.int64)
    total = np.zeros(len(words), dtype=np.int64)
    head = filled = 0
    refract = 0
    fires, trace = [], []

    for step, vec in enumerate(logits):
        total -= ring[head]
        ring[head] = vec
        total += ring[head]
        head = (head + 1) % window
        filled = min(filled + 1, window)

        n = max(filled, 1)
        order = np.argsort(total)[::-1]
        best, second = int(order[0]), int(order[1])
        score = total[best] // n
        margin = (total[best] - total[second]) // n
        trace.append((step, words[best], int(score), int(margin)))

        if refract > 0:
            refract -= 1
            continue
        if filled < window:
            continue
        if best == silence:
            continue
        if score < min_score or margin < min_margin:
            continue
        fires.append((step, words[best], int(score), int(margin)))
        refract = refractory
    return fires, trace


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--words", nargs="+", default=["yes", "no", "one", "two", "three"])
    ap.add_argument("--per-word", type=int, default=2)
    ap.add_argument("--gap", type=float, default=1.2, help="silence between clips, seconds")
    ap.add_argument("--lead", type=float, default=1.0, help="silence before the first clip")
    ap.add_argument("--seed", type=int, default=5)
    ap.add_argument("--out", default=os.path.join(ROOT, "test_vectors", "kws_probe.wav"))
    ap.add_argument("--config", default="MicroZip-SVDF-KWS")
    ap.add_argument("--checkpoint", default=None)
    ap.add_argument("--trace", action="store_true", help="print every step, not just firings")
    args = ap.parse_args()

    import torch

    from intref import frontend as FE
    from intref.model import ReferenceModel
    from model.config import CONFIGS
    from train.prepare import CACHE
    from train.quantize import build_bag, calibrate
    from train.student import Student

    clips, meta = pick_clips(args.words, args.per_word, args.seed)
    pcm, marks = build_wav(clips, args.gap, args.lead)

    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with wave.open(args.out, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        w.writeframes(pcm.tobytes())
    print(f"probe: {args.out} ({pcm.size / SAMPLE_RATE:.1f} s, {len(clips)} clips)")
    for word, at, dur in marks:
        print(f"  {at:6.2f} s  {word} ({dur:.2f} s)")

    cfg = CONFIGS[args.config]
    ckpt_path = args.checkpoint or os.path.join(CACHE, "student.pt")
    model = Student(cfg)
    ckpt = torch.load(ckpt_path, map_location="cpu", weights_only=False)
    model.load_state_dict(ckpt["model"])
    model.eval()
    cal = calibrate(model, np.load(os.path.join(CACHE, "val_feats.npy")), "cpu")
    bag, _ = build_bag(model, cal)

    feats = FE.Frontend().stream(pcm)
    outs = ReferenceModel(cfg, bag).run(feats)
    logits = np.array([o["logits"] for o in outs], dtype=np.int64)
    print(f"\nreference: {feats.shape[0]} frames -> {len(outs)} encoder steps "
          f"(12.5 Hz, {len(outs) / 12.5:.1f} s)")

    kws_c = os.path.join(ROOT, "src", "decoder", "kws.c")
    kws_h = os.path.join(ROOT, "src", "decoder", "kws.h")
    window = c_constant(kws_h, "MZ_KWS_WINDOW")
    refractory = c_constant(kws_h, "MZ_KWS_REFRACTORY")
    min_score = c_constant(kws_c, "MZ_KWS_MIN_SCORE")
    min_margin = c_constant(kws_c, "MZ_KWS_MIN_MARGIN")
    print(f"decision layer: window {window}, refractory {refractory}, "
          f"score >= {min_score}, margin >= {min_margin}")

    fires, trace = replay_kws(logits, meta["words"], window, refractory, min_score, min_margin)

    if args.trace:
        print("\nper-step winner:")
        for step, label, score, margin in trace:
            print(f"  step {step:4d}  {step / 12.5:6.2f} s  {label:<10} "
                  f"score {score:4d}  margin {margin:4d}")

    print(f"\nexpected on target ({len(fires)} firings):")
    for step, label, score, margin in fires:
        print(f"  {step / 12.5:6.2f} s  KEY {label} score={score} margin={margin}")
    if not fires:
        print("  (none -- the reference itself does not fire on this audio, so a silent "
              "board is agreeing with it, not diverging from it)")

    spoken = [w for w, _, _ in marks]
    hit = sum(1 for _, label, _, _ in fires if label in spoken)
    print(f"\n{hit}/{len(spoken)} spoken words produced a matching firing")
    print(f"\nnow run the same audio through the board:\n"
          f"  microzip/tools/mic_bridge.py --wav {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
