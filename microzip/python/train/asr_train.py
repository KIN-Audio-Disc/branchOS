"""Streaming CTC training for MicroZip-SVDF-600K.

    python -m train.asr_train --epochs 20 --device cuda

The regime, which is the whole point:

  * Every training window is cut from a **continuous stream**, and is preceded
    by `--context` seconds of the *real* preceding audio. That context is fed
    through the network and then discarded from the loss -- for a causal model
    whose memory is finite (the bridge's 40 SVDF taps at 12.5 Hz = 3.2 s), that
    is exact carried state, with no state plumbing to get wrong.
  * Windows are cut at utterance boundaries, so the CTC target is exactly the
    transcript of the audio being scored -- no half-words with no label.
  * The context deliberately contains silence, room tone and the tail of the
    previous speaker, because that is what the device's states hold when
    somebody starts talking.

The keyword model scored 10/10 on isolated clips and 4/10 on the same clips
played back to back. That gap is what this file exists to close.
"""

import argparse
import json
import os
import sys
import time

# Apple's Metal backend has no `aten::_ctc_loss`; without this the loss alone
# falls back to CPU instead of the run failing. Must be set before torch loads.
os.environ.setdefault("PYTORCH_ENABLE_MPS_FALLBACK", "1")

import numpy as np  # noqa: E402
import torch  # noqa: E402
import torch.nn.functional as F

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from model.config import CONFIGS  # noqa: E402
from tokenizer import wordpiece as WP  # noqa: E402
from train.asr_prepare import CACHE, STEP_FRAMES  # noqa: E402
from train.student import Student  # noqa: E402


def load_streams(cache, split):
    """Sharded memmaps if present, else the legacy single npz.

    The memmap path never brings the dataset into RAM: `feats` entries are
    views, and a window pages in only the frames it touches.
    """
    manifest = os.path.join(cache, f"{split}_manifest.json")
    if os.path.exists(manifest):
        from train.asr_shards import load_shards

        return load_shards(manifest)
    with np.load(os.path.join(cache, f"{split}_streams.npz"), allow_pickle=True) as z:
        return list(z["feats"]), [json.loads(s) for s in z["spans"]], {}


def make_windows(feats, spans, ctx_steps, max_steps, max_tokens=180):
    """Group consecutive utterances into scored windows with real context.

    Returns (stream_index, ctx_start_step, score_start_step, end_step, tokens).
    """
    windows = []
    for si, (f, sp) in enumerate(zip(feats, spans)):
        total_steps = f.shape[0] // STEP_FRAMES
        i = 0
        while i < len(sp):
            start = sp[i][0]
            end, tokens, j = start, [], i
            while j < len(sp):
                s, e, tk = sp[j]
                if e - start > max_steps or len(tokens) + len(tk) > max_tokens:
                    break
                end, j = e, j + 1
                tokens = tokens + tk
            if not tokens or end <= start:
                i += 1
                continue
            end = min(end, total_steps)
            windows.append((si, max(0, start - ctx_steps), start, end, tokens))
            i = j
    return windows


def batchify(windows, feats, ctx_steps, device, spec_augment=None, rng=None):
    """Pad to the batch's longest window; CTC gets the true lengths."""
    b = len(windows)
    scored = [w[3] - w[2] for w in windows]
    smax = max(scored)
    frames = (ctx_steps + smax) * STEP_FRAMES
    x = np.zeros((b, frames, feats[0].shape[1]), dtype=np.float32)

    for k, (si, c0, s0, e0, _tk) in enumerate(windows):
        f = feats[si]
        # Left-pad when the stream starts inside the context window: the model
        # must also work in the first seconds after power-on.
        pad = ctx_steps - (s0 - c0)
        chunk = f[c0 * STEP_FRAMES:e0 * STEP_FRAMES].astype(np.float32)
        off = pad * STEP_FRAMES
        x[k, off:off + chunk.shape[0]] = chunk

    if spec_augment is not None and rng is not None:
        x = spec_augment(x, rng)

    targets = torch.tensor([t for w in windows for t in w[4]], dtype=torch.long)
    target_lengths = torch.tensor([len(w[4]) for w in windows], dtype=torch.long)
    input_lengths = torch.tensor(scored, dtype=torch.long)
    return (torch.from_numpy(x).to(device), targets.to(device),
            input_lengths.to(device), target_lengths.to(device))


def spec_augment(x, rng, time_masks=2, freq_masks=2, time_width=40, freq_width=8):
    for i in range(x.shape[0]):
        for _ in range(time_masks):
            w = int(rng.integers(0, time_width + 1))
            if w and x.shape[1] > w:
                t0 = int(rng.integers(0, x.shape[1] - w))
                x[i, t0:t0 + w, :] = 0
        for _ in range(freq_masks):
            w = int(rng.integers(0, freq_width + 1))
            if w:
                f0 = int(rng.integers(0, x.shape[2] - w))
                x[i, :, f0:f0 + w] = 0
    return x


def greedy(logits, blank=0):
    ids, prev = [], -1
    for t in logits.argmax(-1).tolist():
        if t != prev and t != blank:
            ids.append(t)
        prev = t
    return ids


def edit_distance(a, b):
    prev = list(range(len(b) + 1))
    for i, x in enumerate(a, 1):
        cur = [i]
        for j, y in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (x != y)))
        prev = cur
    return prev[-1]


@torch.no_grad()
def evaluate(model, feats, windows, tok, ctx_steps, device, limit=64, batch=8):
    model.eval()
    errs = words = 0
    for i in range(0, min(limit, len(windows)), batch):
        chunk = windows[i:i + batch]
        x, _, _, _ = batchify(chunk, feats, ctx_steps, device)
        logits = model(x)[:, ctx_steps:]
        for k, w in enumerate(chunk):
            n = w[3] - w[2]
            hyp = tok.decode(greedy(logits[k, :n].cpu().numpy())).split()
            ref = tok.decode(w[4]).split()
            errs += edit_distance(ref, hyp)
            words += len(ref)
    model.train()
    return errs / max(words, 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="MicroZip-SVDF-600K")
    ap.add_argument("--cache", default=CACHE)
    ap.add_argument("--epochs", type=int, default=20)
    ap.add_argument("--batch", type=int, default=8)
    ap.add_argument("--lr", type=float, default=3e-3)
    ap.add_argument("--context", type=float, default=4.0, help="carried-state seconds")
    ap.add_argument("--window", type=float, default=8.0, help="scored seconds")
    ap.add_argument("--device", default="cuda" if torch.cuda.is_available() else
                    ("mps" if torch.backends.mps.is_available() else "cpu"))
    ap.add_argument("--out", default=None)
    ap.add_argument("--max-steps-per-epoch", type=int, default=0)
    args = ap.parse_args()

    cfg = CONFIGS[args.config]
    vocab = WP.load()
    if vocab is None:
        raise SystemExit("no trained vocabulary -- run python -m train.asr_prepare first")
    tok = WP.Tokenizer(vocab["pieces"])
    if len(tok.pieces) != cfg.vocab_size:
        raise SystemExit(f"vocab {len(tok.pieces)} != config vocab_size {cfg.vocab_size}")
    vocab_hash = WP.vocab_hash(tok.pieces)

    ctx_steps = int(args.context * 12.5)
    max_steps = int(args.window * 12.5)

    tr_feats, tr_spans, tr_meta = load_streams(args.cache, "train")
    va_feats, va_spans, _ = load_streams(args.cache, "val")

    # Compare hashes, not lengths. Two different 384-piece vocabularies swap
    # cleanly under a length check and the model decodes to fluent nonsense.
    cached = tr_meta.get("vocab_hash")
    if cached and cached != vocab_hash:
        raise SystemExit(
            f"vocabulary mismatch: features were built with {cached}, "
            f"tokenizer/vocab.json is {vocab_hash}. Re-run train.asr_prepare, "
            f"or point --vocab-from at the vocabulary these features were built with.")
    train_w = make_windows(tr_feats, tr_spans, ctx_steps, max_steps)
    val_w = make_windows(va_feats, va_spans, ctx_steps, max_steps)
    print(f"[ctc] {len(train_w)} train windows, {len(val_w)} val windows, "
          f"context {ctx_steps} steps ({args.context:.1f} s), "
          f"scored <= {max_steps} steps ({args.window:.1f} s)")

    device = torch.device(args.device)
    model = Student(cfg).to(device)
    n_params = sum(p.numel() for p in model.parameters())
    print(f"[ctc] {cfg.name}: {n_params/1000:.1f}K parameters on {device}")

    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=1e-2)
    steps_per_epoch = (len(train_w) + args.batch - 1) // args.batch
    if args.max_steps_per_epoch:
        steps_per_epoch = min(steps_per_epoch, args.max_steps_per_epoch)
    sched = torch.optim.lr_scheduler.OneCycleLR(
        opt, max_lr=args.lr, total_steps=max(1, args.epochs * steps_per_epoch))
    rng = np.random.default_rng(3)
    out = args.out or os.path.join(args.cache, "student_ctc.pt")
    best = 1e9

    for epoch in range(args.epochs):
        order = rng.permutation(len(train_w))
        total = seen = 0
        t0 = time.time()
        for step in range(steps_per_epoch):
            idx = order[step * args.batch:(step + 1) * args.batch]
            if len(idx) == 0:
                break
            batch = [train_w[i] for i in idx]
            x, targets, in_len, tgt_len = batchify(
                batch, tr_feats, ctx_steps, device, spec_augment, rng)

            logits = model(x)[:, ctx_steps:]
            logp = F.log_softmax(logits.float(), dim=-1).transpose(0, 1)
            loss = F.ctc_loss(logp, targets, in_len, tgt_len,
                              blank=WP.BLANK, zero_infinity=True)

            opt.zero_grad(set_to_none=True)
            loss.backward()
            torch.nn.utils.clip_grad_norm_(model.parameters(), 5.0)
            opt.step()
            sched.step()
            total += loss.item() * len(idx)
            seen += len(idx)

        wer = evaluate(model, va_feats, val_w, tok, ctx_steps, device)
        print(f"[ctc] epoch {epoch+1:3d}/{args.epochs}  loss {total/max(seen,1):.3f}  "
              f"val WER {wer*100:.1f}%  {time.time()-t0:.0f}s")
        if wer < best:
            best = wer
            torch.save({"model": model.state_dict(), "config": cfg.name,
                        "val_wer": wer, "vocab": tok.pieces,
                        "vocab_hash": vocab_hash}, out)
            print(f"[ctc] saved {out} (WER {wer*100:.1f}%)")

    print(f"[ctc] best val WER {best*100:.1f}%\n"
          f"[ctc] export with:\n"
          f"  cd microzip/python && python -m export.build "
          f"--config {cfg.name} --from-checkpoint {out}")


if __name__ == "__main__":
    main()
