"""Distil the AST teacher into the MicroZip-SVDF student (§9.1).

    python -m train.distill [--epochs 30] [--batch 128]

Loss, following §9.1's shape but with the CTC and alignment terms dropped --
this is a classifier, not a sequence model:

    L = L_CE + kd_weight * T^2 * KL(student/T || teacher/T)

Silence clips carry no teacher target (the teacher has no silence class), so
they contribute only the cross-entropy term. The mask is explicit rather than
implicit, because silently distilling toward a garbage target is the kind of
bug that shows up as "why is it 3% worse" and never gets found.

Silence carries a second, per-step term. The clip-level mean is the right
target for a word -- we have no alignment inside the clip -- but it is far too
weak for silence, which is silence in every frame. See the comment on the loss.
"""

import argparse
import json
import os
import time

import numpy as np
import torch
import torch.nn.functional as F

from model.config import CONFIGS
from train.prepare import CACHE
from train.student import build


def load_split(split):
    """Features, labels and the cached teacher logits, aligned by row.

    The teacher cache is keyed to the word clips, which are the leading rows of
    the split and do not change when the silence count is retuned. Re-tuning
    silence would otherwise either crash on a length mismatch or, worse, shift
    every teacher target by the difference.
    """
    feats = np.load(os.path.join(CACHE, f"{split}_feats.npy"))
    labels = np.load(os.path.join(CACHE, f"{split}_labels.npy"))

    teacher = np.zeros((len(labels), 35), dtype=np.float32)
    valid = np.zeros(len(labels), dtype=bool)
    tpath = os.path.join(CACHE, f"{split}_teacher.npy")
    if os.path.exists(tpath):
        cached = np.load(tpath)
        cached_valid = np.load(os.path.join(CACHE, f"{split}_teacher_valid.npy"))
        n = min(len(cached), len(labels))
        teacher[:n] = cached[:n]
        valid[:n] = cached_valid[:n]
        # A silence row never carries a teacher target, whichever run wrote it.
        valid &= labels != labels.max()
    return feats, labels, teacher, valid


def spec_augment(x, rng, time_masks=2, freq_masks=2, time_width=12, freq_width=8):
    """Mask spans of time and frequency.

    The features are precomputed, so waveform-level augmentation is off the
    table; this is the part of §9.4's augmentation list that still applies once
    features are cached.
    """
    b, t, f = x.shape
    for _ in range(time_masks):
        w = rng.integers(0, time_width, size=b)
        s = rng.integers(0, np.maximum(t - w, 1))
        for i in range(b):
            x[i, s[i] : s[i] + w[i], :] = 0
    for _ in range(freq_masks):
        w = rng.integers(0, freq_width, size=b)
        s = rng.integers(0, np.maximum(f - w, 1))
        for i in range(b):
            x[i, :, s[i] : s[i] + w[i]] = 0
    return x


@torch.no_grad()
def evaluate(model, feats, labels, device, silence_index, batch=256):
    """Returns (overall, words-only, silence-only) accuracy.

    Reported separately because silence is ~20% of the set and nearly free to
    classify: a single overall number moves when the silence share changes and
    reads as progress.
    """
    model.eval()
    hit = np.zeros(len(labels), dtype=bool)
    for i in range(0, len(labels), batch):
        x = torch.from_numpy(feats[i : i + batch]).float().to(device)
        pred = model.clip_logits(x).argmax(1).cpu().numpy()
        hit[i : i + batch] = pred == labels[i : i + batch]
    words = labels != silence_index
    sil = ~words
    return (hit.mean(),
            hit[words].mean() if words.any() else 0.0,
            hit[sil].mean() if sil.any() else 0.0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="MicroZip-SVDF-KWS")
    ap.add_argument("--epochs", type=int, default=30)
    ap.add_argument("--batch", type=int, default=128)
    ap.add_argument("--lr", type=float, default=3e-3)
    ap.add_argument("--kd-weight", type=float, default=1.0)
    ap.add_argument("--temperature", type=float, default=3.0)
    ap.add_argument("--silence-weight", type=float, default=1.0,
                    help="weight on the per-step silence cross-entropy")
    ap.add_argument("--out", default=os.path.join(CACHE, "student.pt"))
    args = ap.parse_args()

    device = "mps" if torch.backends.mps.is_available() else "cpu"
    cfg = CONFIGS[args.config]
    model, n_params = build(cfg, device)
    print(f"[distill] {cfg.name}: {n_params/1e3:.1f}K params on {device}", flush=True)

    tr_x, tr_y, tr_t, tr_v = load_split("train")
    va_x, va_y, _, _ = load_split("val")
    print(f"[distill] train {tr_x.shape}, val {va_x.shape}, "
          f"teacher targets on {tr_v.mean()*100:.0f}% of train", flush=True)

    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=1e-2)
    steps = args.epochs * max(1, len(tr_y) // args.batch)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=args.lr, total_steps=steps)
    rng = np.random.default_rng(0)

    n_classes = cfg.vocab_size
    best = 0.0
    for epoch in range(args.epochs):
        model.train()
        order = rng.permutation(len(tr_y))
        total, seen, t0 = 0.0, 0, time.time()
        for i in range(0, len(order) - args.batch + 1, args.batch):
            idx = order[i : i + args.batch]
            xb = spec_augment(tr_x[idx].astype(np.float32).copy(), rng)
            x = torch.from_numpy(xb).to(device)
            y = torch.from_numpy(tr_y[idx]).to(device)
            tl = torch.from_numpy(tr_t[idx]).to(device)
            vm = torch.from_numpy(tr_v[idx]).to(device)

            step_logits = model(x)                 # [B, T', classes]
            logits = step_logits.mean(dim=1)
            loss = F.cross_entropy(logits, y)

            # Silence is supervised at every step, not just clip-pooled.
            #
            # The decoder consumes one 12.5 Hz step at a time; a clip-level
            # mean lets a handful of steps be confidently wrong as long as the
            # average is right, and those are exactly the steps that fire. On
            # room tone the clip-pooled model put silence 12.9th of 36 and the
            # board fired ~20 keywords per 20 s. A word clip gets no per-step
            # target because we have no alignment inside it -- but a silence
            # clip is silence in every frame, no alignment needed.
            sil = y == (n_classes - 1)
            if sil.any():
                s_logits = step_logits[sil].reshape(-1, n_classes)
                s_target = torch.full((s_logits.shape[0],), n_classes - 1,
                                      dtype=torch.long, device=device)
                loss = loss + args.silence_weight * F.cross_entropy(s_logits, s_target)

            if vm.any():
                T = args.temperature
                # Teacher covers the 35 words; the student also has silence.
                s = F.log_softmax(logits[vm][:, : tl.shape[1]] / T, dim=1)
                t = F.softmax(tl[vm] / T, dim=1)
                loss = loss + args.kd_weight * (T * T) * F.kl_div(s, t, reduction="batchmean")

            opt.zero_grad(set_to_none=True)
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 5.0)
            opt.step()
            sched.step()
            total += loss.item() * len(idx)
            seen += len(idx)

        acc, w_acc, s_acc = evaluate(model, va_x, va_y, device, n_classes - 1)
        flag = ""
        if acc > best:
            best = float(acc)
            torch.save({"model": model.state_dict(), "config": cfg.name, "val_acc": float(acc)},
                       args.out)
            flag = "  <- saved"
        print(f"[distill] epoch {epoch+1:3d}/{args.epochs}  loss {total/max(seen,1):.4f}  "
              f"val {acc*100:.2f}% (words {w_acc*100:.2f}%, silence {s_acc*100:.2f}%)  "
              f"{time.time()-t0:.0f}s{flag}", flush=True)

    print(f"[distill] best val accuracy {best*100:.2f}%  -> {args.out}")

    te_x, te_y, _, _ = load_split("test")
    ckpt = torch.load(args.out, map_location=device, weights_only=False)
    model.load_state_dict(ckpt["model"])
    acc, w_acc, s_acc = evaluate(model, te_x, te_y, device, n_classes - 1)
    print(f"[distill] test accuracy {acc*100:.2f}% "
          f"(words {w_acc*100:.2f}%, silence {s_acc*100:.2f}%)")


if __name__ == "__main__":
    main()
