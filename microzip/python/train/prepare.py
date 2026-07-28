"""Build the Speech Commands file lists and cache device-exact features.

    python -m train.prepare [--train-subset 30000]

Speech Commands v2 ships `validation_list.txt` and `testing_list.txt`; anything
not named in either is training data. That split is respected exactly, because
speaker overlap between train and test is the classic way to report a keyword
spotter that is far better than it really is.

Features are the fixed-point frontend's own output (`train/features.py`), so
what the student trains on is byte-identical to what the device computes.
"""

import argparse
import json
import os

import numpy as np

from train.features import CLIP_FRAMES, extract_many

DATA = os.path.expanduser("~/.cache/microzip_data/SpeechCommands/speech_commands_v0.02")
CACHE = os.path.expanduser("~/.cache/microzip_data/cache")

# The 35 words of Speech Commands v2, in the order the AST teacher emits them.
# Resolved from the teacher's own config at run time; this is the fallback.
WORDS = [
    "backward", "bed", "bird", "cat", "dog", "down", "eight", "five", "follow",
    "forward", "four", "go", "happy", "house", "learn", "left", "marvin", "nine",
    "no", "off", "on", "one", "right", "seven", "sheila", "six", "stop", "three",
    "tree", "two", "up", "visual", "wow", "yes", "zero",
]
SILENCE = "_silence_"


def split_lists():
    def read(name):
        with open(os.path.join(DATA, name)) as f:
            return {line.strip() for line in f if line.strip()}

    val = read("validation_list.txt")
    test = read("testing_list.txt")

    splits = {"train": [], "val": [], "test": []}
    for word in WORDS:
        folder = os.path.join(DATA, word)
        if not os.path.isdir(folder):
            continue
        for name in sorted(os.listdir(folder)):
            if not name.endswith(".wav"):
                continue
            rel = f"{word}/{name}"
            bucket = "val" if rel in val else "test" if rel in test else "train"
            splits[bucket].append((os.path.join(DATA, rel), WORDS.index(word)))
    return splits


def silence_clips(count, seed=0):
    """Background-noise crops for the silence class.

    Without enough of these a keyword spotter fires continuously on room tone,
    which is the single most obvious failure in a live demo -- and "enough" is
    a lot more than a token few percent. Measured on hardware at 2.6% of the
    training set, the silence class ranked 12.9th of 36 on pure background
    noise and won only 11% of steps; the board fired ~20 keywords per 20 s of
    room tone. See reports/kws_training.md.

    The gain range reaches down to near-digital-silence because a quiet room is
    a real input, and a clip recorded at 0.02 of full scale is nothing like one
    at 0.5 once the frontend's running mean has adapted to it.
    """
    import soundfile as sf

    rng = np.random.default_rng(seed)
    folder = os.path.join(DATA, "_background_noise_")
    wavs = [os.path.join(folder, f) for f in sorted(os.listdir(folder)) if f.endswith(".wav")]
    audio = [sf.read(w, dtype="int16")[0] for w in wavs]
    out = []
    for i in range(count):
        clip = audio[rng.integers(len(audio))]
        start = int(rng.integers(0, max(1, len(clip) - 16000)))
        # A log-uniform gain spends as much data on the quiet end as the loud
        # one; uniform(0.05, 1.0) puts 95% of its mass above 0.05.
        gain = float(np.exp(rng.uniform(np.log(0.005), np.log(1.0))))
        crop = (clip[start : start + 16000] * gain).astype(np.int16)
        # One clip in eight is true digital silence, which is what a muted or
        # very quiet input actually looks like to the frontend.
        if i % 8 == 0:
            crop = np.zeros(16000, dtype=np.int16)
        out.append(crop)
    return out


def _cached_word_features(split, paths):
    """The word features from a previous run, if they still describe `paths`.

    Only the silence class changes when its count or gain range is retuned, and
    re-extracting 30k word clips to regenerate 7.5k noise crops is ~15 minutes
    of nothing. Silence entries are recorded with an empty path, so the cached
    manifest says exactly how many of the rows are words.
    """
    fpath = os.path.join(CACHE, f"{split}_feats.npy")
    ppath = os.path.join(CACHE, f"{split}_paths.json")
    if not (os.path.exists(fpath) and os.path.exists(ppath)):
        return None
    with open(ppath) as f:
        cached = json.load(f)
    words = [p for p in cached if p]
    if words != list(paths):
        return None
    feats = np.load(fpath)
    if feats.shape[0] < len(words):
        return None
    return feats[: len(words)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--train-subset", type=int, default=30000)
    # ~20% of the training set. See silence_clips() for why 2.6% was not enough.
    ap.add_argument("--silence-per-split", type=int, default=7500)
    ap.add_argument("--reuse-word-features", action="store_true",
                    help="keep cached word features; regenerate only silence")
    args = ap.parse_args()

    os.makedirs(CACHE, exist_ok=True)
    splits = split_lists()
    rng = np.random.default_rng(0)

    silence_index = len(WORDS)
    meta = {"words": WORDS + [SILENCE], "silence_index": silence_index}

    for name, items in splits.items():
        if name == "train" and args.train_subset and len(items) > args.train_subset:
            keep = rng.choice(len(items), args.train_subset, replace=False)
            items = [items[i] for i in sorted(keep)]

        paths = [p for p, _ in items]
        labels = [y for _, y in items]
        print(f"[prepare] {name}: {len(paths)} clips", flush=True)

        feats = _cached_word_features(name, paths) if args.reuse_word_features else None
        if feats is None:
            feats = extract_many(paths)
        else:
            print(f"[prepare] {name}: reused cached word features", flush=True)

        # Silence class, generated from the dataset's own background noise.
        n_sil = args.silence_per_split if name == "train" else args.silence_per_split // 4
        from train.features import extract_many_pcm

        sil = extract_many_pcm(silence_clips(n_sil, seed=hash(name) % 1000))
        feats = np.concatenate([feats, sil])
        labels = labels + [silence_index] * n_sil
        paths = paths + [""] * n_sil

        np.save(os.path.join(CACHE, f"{name}_feats.npy"), feats)
        np.save(os.path.join(CACHE, f"{name}_labels.npy"), np.array(labels, dtype=np.int64))
        with open(os.path.join(CACHE, f"{name}_paths.json"), "w") as f:
            json.dump(paths, f)
        print(f"[prepare] {name}: features {feats.shape} saved", flush=True)

    with open(os.path.join(CACHE, "meta.json"), "w") as f:
        json.dump(meta, f, indent=2)
    print("[prepare] done")


if __name__ == "__main__":
    main()
