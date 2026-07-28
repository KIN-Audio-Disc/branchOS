"""Condition-stratified eval harness for MicroZip-SVDF-600K ASR.

    python -m train.asr_eval --checkpoint ~/.cache/microzip_data/asr/student_ctc.pt

Reports WER per condition (clean, noise_10, music_5, babble_20, negatives, …)
and insertions per minute for negative-only streams.

Every eval run writes a JSON report so a git diff shows whether a change
improved or regressed the model under each acoustic condition, not just
the clean average.
"""

import argparse
import json
import os
import sys
import time

import numpy as np
import torch
import torch.nn.functional as F

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from model.config import CONFIGS  # noqa: E402
from tokenizer import wordpiece as WP  # noqa: E402
from train.asr_augment import (FLOOR_SNR, SAMPLE_RATE, SNR_LABELS, NoiseBank,
                                augment_stream)  # noqa: E402
from train.asr_prepare import CACHE, STEP_FRAMES  # noqa: E402
from train.asr_shards import load_shards  # noqa: E402
from train.asr_train import (batchify, greedy, load_streams,
                              make_windows)  # noqa: E402
from train.student import Student  # noqa: E402


# ------------------------------------------------------------- evaluation --


@torch.no_grad()
def evaluate_condition(model, feats, windows, tok, ctx_steps, device):
    """WER for a single condition.  Returns (wer, errors, total_words)."""
    model.eval()
    errs = words = 0
    for i in range(0, len(windows), 8):
        chunk = windows[i:i + 8]
        x, _, _, _ = batchify(chunk, feats, ctx_steps, device)
        logits = model(x)[:, ctx_steps:]
        for k, w in enumerate(chunk):
            n = w[3] - w[2]
            hyp = tok.decode(greedy(logits[k, :n].cpu().numpy())).split()
            ref = tok.decode(w[4]).split()
            errs += edit_distance(ref, hyp)
            words += len(ref)
    model.train()
    return errs / max(words, 1), errs, words


@torch.no_grad()
def measure_insertions(model, feats, tok, ctx_steps, device, limit_seconds=120.0):
    """Insertions per minute on a negative (no-speech) stream.

    A negative stream contains only noise (MUSAN, domestic, etc.) with no
    utterances.  The ideal ASR outputs silence / <hes>.  Every decoded token
    (beyond silence) is a false insertion.

    Returns insertions per minute of audio.
    """
    model.eval()
    total_seconds = 0
    total_insertions = 0

    for f in feats:
        total_steps = f.shape[0] // STEP_FRAMES
        if total_steps < 1:
            continue
        stream_seconds = f.shape[0] * 10 / 1000  # frame hop = 10 ms
        total_seconds += stream_seconds

        # Run the full stream through the model in one shot (no windowing).
        n = min(total_steps, int(limit_seconds * 12.5))
        x = torch.from_numpy(f[:n * STEP_FRAMES].astype(np.float32)
                             ).unsqueeze(0).to(device)
        logits = model(x)[0]  # [T', V]
        ids = greedy(logits.cpu().numpy())
        decoded = tok.decode(ids)
        # Count non-empty tokens (exclude blanks and hesitations).
        tokens = decoded.split()
        insertions = sum(1 for t in tokens if t.strip() and t != "<hes>")
        total_insertions += insertions

    model.train()
    return total_insertions / max(total_seconds / 60, 1) if total_seconds else 0.0


def edit_distance(a, b):
    prev = list(range(len(b) + 1))
    for i, x in enumerate(a, 1):
        cur = [i]
        for j, y in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (x != y)))
        prev = cur
    return prev[-1]


# ------------------------------------------------------------- report IO --


def load_report(base_dir, label):
    """Load a previous report for a given label, or return empty dict."""
    path = os.path.join(base_dir, f"{label}.json")
    if os.path.exists(path):
        with open(path) as f:
            return json.load(f)
    return {}


def write_report(base_dir, label, data):
    """Write (or merge into) a JSON report."""
    os.makedirs(base_dir, exist_ok=True)
    path = os.path.join(base_dir, f"{label}.json")
    existing = load_report(base_dir, label)
    existing.update(data)
    existing["_updated"] = time.strftime("%Y-%m-%dT%H:%M:%S")
    with open(path, "w") as f:
        json.dump(existing, f, indent=2)
    print(f"[eval] report -> {path}")
    return path


# ------------------------------------------------------------------- main --


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="MicroZip-SVDF-600K")
    ap.add_argument("--checkpoint", default=os.path.join(CACHE, "student_ctc.pt"))
    ap.add_argument("--cache", default=CACHE)
    ap.add_argument("--device", default="cuda" if torch.cuda.is_available() else
                    ("mps" if torch.backends.mps.is_available() else "cpu"))
    ap.add_argument("--context", type=float, default=4.0)
    ap.add_argument("--window", type=float, default=8.0)

    # Eval set selection: "all" runs every condition that has prepared features.
    # "clean" runs only clean, "negatives" only negative, etc.
    ap.add_argument("--conditions", nargs="+",
                    default=["clean"],
                    help="Conditions to evaluate: clean negatives noise_10 music_5 ...")

    ap.add_argument("--no-write", action="store_true",
                    help="Print results without writing a report file")

    # Negative/noise-only eval: generate a pure-noise stream on the fly.
    ap.add_argument("--negative-seconds", type=float, default=120.0,
                    help="Duration of noise-only eval audio (seconds)")
    ap.add_argument("--report-dir",
                    default=os.path.join(CACHE, "asr", "eval_reports"))
    args = ap.parse_args()

    # Validate conditions.
    valid_conditions = set(SNR_LABELS)
    for cond in args.conditions:
        if cond not in valid_conditions:
            all_conds = ", ".join(sorted(valid_conditions))
            raise SystemExit(f"unknown condition '{cond}'. Valid: {all_conds}")

    # Tokenizer.
    vocab = WP.load()
    if vocab is None:
        raise SystemExit("no vocabulary -- run python -m train.asr_prepare first")
    tok = WP.Tokenizer(vocab["pieces"])

    # Model.
    cfg = CONFIGS[args.config]
    if cfg.vocab_size != len(tok.pieces):
        raise SystemExit(f"config vocab_size {cfg.vocab_size} != vocab {len(tok.pieces)}")
    device = torch.device(args.device)

    model = Student(cfg).to(device)
    if os.path.exists(args.checkpoint):
        ckpt = torch.load(args.checkpoint, map_location=device, weights_only=False)
        model.load_state_dict(ckpt["model"])
        print(f"[eval] loaded checkpoint: {args.checkpoint}  "
              f"(WER {ckpt.get('val_wer', '?'):.1%} at save time)")
    else:
        print(f"[eval] WARNING: no checkpoint at {args.checkpoint} -- using random weights")
    model.eval()

    ctx_steps = int(args.context * 12.5)
    max_steps = int(args.window * 12.5)

    results = {"config": args.config, "checkpoint": args.checkpoint,
               "conditions": {}}

    # -----------------------------------------------------------------
    # Clean condition: use existing prepared features.
    # -----------------------------------------------------------------
    if "clean" in args.conditions:
        feats, spans, meta = load_streams(args.cache, "val")
        if len(feats) == 0:
            print("[eval] no clean features found -- skip clean condition")
        else:
            windows = make_windows(feats, spans, ctx_steps, max_steps)
            print(f"[eval] clean: {len(windows)} windows from {len(feats)} streams")
            wer, errs, n_words = evaluate_condition(
                model, feats, windows, tok, ctx_steps, device)
            print(f"  WER {wer*100:.2f}%  ({errs}/{n_words} errors)")
            results["conditions"]["clean"] = {
                "wer": round(wer, 6), "errors": errs, "words": n_words}

    # -----------------------------------------------------------------
    # Negative condition (noise-only → measure insertion rate).
    # -----------------------------------------------------------------
    if "negatives" in args.conditions:
        print(f"[eval] negatives: building {args.negative_seconds}s of noise-only audio...")
        bank = NoiseBank()
        neg_feats = _build_negative_streams(bank, args.negative_seconds,
                                            rng=np.random.default_rng(7))
        if neg_feats:
            ins_per_min = measure_insertions(model, neg_feats, tok, ctx_steps, device)
            print(f"  insertions/min: {ins_per_min:.3f}")
            results["conditions"]["negatives"] = {
                "insertions_per_min": round(ins_per_min, 4),
                "seconds": args.negative_seconds}
        else:
            print("[eval] negatives: no noise bank data -- skip")

    # -----------------------------------------------------------------
    # Noisy conditions: load prepared noisy eval sets.
    # -----------------------------------------------------------------
    for cond in args.conditions:
        if cond in ("clean", "negatives"):
            continue
        cond_path = os.path.join(args.cache, "asr", f"{cond}_manifest.json")
        if not os.path.exists(cond_path):
            print(f"[eval] {cond}: no prepared features at {cond_path} -- skip")
            continue
        feats, spans, meta = load_shards(cond_path)
        if len(feats) == 0:
            continue
        windows = make_windows(feats, spans, ctx_steps, max_steps)
        print(f"[eval] {cond}: {len(windows)} windows")
        wer, errs, n_words = evaluate_condition(
            model, feats, windows, tok, ctx_steps, device)
        print(f"  WER {wer*100:.2f}%  ({errs}/{n_words} errors)")
        results["conditions"][cond] = {
            "wer": round(wer, 6), "errors": errs, "words": n_words}

    # -----------------------------------------------------------------
    # Summary and report.
    # -----------------------------------------------------------------
    print(f"\n[{'-'*50}")
    print(f"[eval] {'Condition':<20s} {'Metric':>12s}")
    print(f"[eval] {'-'*32}")
    for cond, data in results["conditions"].items():
        if "wer" in data:
            print(f"[eval] {cond:<20s} WER {data['wer']*100:>7.2f}%")
        if "insertions_per_min" in data:
            print(f"[eval] {cond:<20s} {data['insertions_per_min']:>8.3f} ins/min")

    if not args.no_write:
        path = write_report(args.report_dir, f"eval_{int(time.time())}", results)
        print(f"[eval] report -> {path}")

    return results


def _build_negative_streams(bank, total_seconds, rng, stream_seconds=60.0):
    """Build pure-noise streams with no speech for insertion measurement.

    Returns a list of feature arrays (same format as load_shards).
    """
    from intref import frontend as FE

    categories = ["noise", "music", "speech", "domestic", "anomaly"]
    feats = []
    remaining = total_seconds
    while remaining > 0:
        dur = min(stream_seconds, remaining)
        cat = categories[int(rng.integers(0, len(categories)))]
        noise, _src = bank.sample(cat, dur, rng)
        if noise is None:
            continue
        pcm = noise[:int(dur * SAMPLE_RATE)]
        if len(pcm) < 160:
            continue

        f = FE.Frontend().stream(pcm.astype(np.int16))
        feats.append(f.astype(np.int8))
        remaining -= len(pcm) / SAMPLE_RATE

    print(f"[eval] negatives: built {len(feats)} streams"
          f" ({sum(f.shape[0]*10 for f in feats)/1000:.1f}s audio)")
    return feats


if __name__ == "__main__":
    main()
