"""Speech corpora -> continuous feature streams, the way the device hears them.

    python -m train.asr_prepare --split dev-clean --workers 8

The decision that shapes everything: **features are computed over a continuous
stream, not per utterance.** The deployed frontend's per-bin running mean never
resets and the SVDF states never reset, so a corpus of independently normalized
three-second clips trains a model for a regime that does not exist on the
device. That is exactly how the keyword model reached 10/10 on isolated clips
and 4/10 on the same clips played back to back.

So utterances are concatenated into ~60 s streams with noise between them, the
frontend runs once over each whole stream, and every utterance keeps a
(start_step, end_step) span into it. `asr_train.py` then cuts windows with real
left context.

Everything is lazy: utterances stream out of the corpus reader, streams stream
into a worker pool, and shards are written as results arrive. Nothing holds the
corpus in memory -- 16 kHz int16 is 115 MB per audio-hour, and the eager version
this replaced put a hard ceiling near six hours.

Decoded PCM is never cached. Corpora ship compressed (LibriSpeech FLAC is about
63 MB/h against 115 MB/h raw), decoding runs at hundreds of times realtime, and
a decoded cache would cost more disk than the features it produces.
"""

import argparse
import glob
import json
import os
import shutil
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from intref import frontend as FE  # noqa: E402
from tokenizer import wordpiece as WP  # noqa: E402
from train.asr_audio import resample_to_16k, to_int16  # noqa: E402
from train.asr_shards import ShardWriter  # noqa: E402
from train.asr_augment import NoiseBank, augment_stream  # noqa: E402

CACHE = os.path.expanduser("~/.cache/microzip_data/asr")
STEP_FRAMES = 8  # 100 Hz features -> 12.5 Hz encoder steps
BYTES_PER_FRAME = FE.MEL_BINS  # int8


# ------------------------------------------------------------------ corpus --


def download(root, split):
    """torchaudio fetches and extracts the tarball; it does not decode here.

    Decoding goes through soundfile: torchaudio 2.11 routes `load()` at
    TorchCodec, which is not a dependency worth adding to get FLAC.
    """
    import torchaudio

    torchaudio.datasets.LIBRISPEECH(root, url=split, download=True)
    return os.path.join(root, "LibriSpeech", split)


def iter_transcripts(base):
    """(utt_id, text) for a LibriSpeech tree, in speaker/chapter order."""
    for trans in sorted(glob.glob(os.path.join(base, "*", "*", "*.trans.txt"))):
        folder = os.path.dirname(trans)
        with open(trans) as f:
            for line in f:
                line = line.strip()
                if line:
                    utt_id, text = line.split(" ", 1)
                    yield folder, utt_id, text


def iter_utterances(root, split, limit_hours=0.0):
    """Lazily yield (pcm16k, text, utt_id). Never holds the corpus.

    Speaker/chapter order is deliberate, not incidental: consecutive utterances
    share a speaker and a room, which is what makes a concatenated stream
    resemble one person dictating rather than a shuffled corpus.
    """
    import soundfile as sf

    base = download(root, split)
    seconds = 0.0
    for folder, utt_id, text in iter_transcripts(base):
        pcm, sr = sf.read(os.path.join(folder, utt_id + ".flac"), dtype="int16")
        pcm = resample_to_16k(pcm, sr)
        # Resample first, then assert. This is the last line of defence against
        # a 48 kHz file reaching a 16 kHz frontend, which yields plausible
        # features shifted about 1.6 octaves up the mel scale.
        assert FE.SAMPLE_RATE == 16000
        yield pcm, text, utt_id
        seconds += pcm.size / FE.SAMPLE_RATE
        if limit_hours and seconds >= limit_hours * 3600:
            return


def count_hours(root, split, limit_hours=0.0):
    """Transcript-only pass: how much audio, without decoding any of it."""
    return sum(1 for _ in iter_transcripts(download(root, split)))


# ----------------------------------------------------------------- streams --


def iter_streams(utterances, tok, rng, stream_seconds=60.0, gap_range=(0.15, 1.2)):
    """Concatenate utterances into streams, yielding each as it completes.

    Gaps are low-level noise rather than digital silence: a device between
    words hears room tone, and a model trained against exact zeros learns a
    silence class that does not exist outside the dataset. (Once §3 stream-level
    ambience lands, this sigma drops to near zero for augmented streams -- the
    ambience bed *is* the room tone, and keeping both is doubly loud.)
    """
    target = int(stream_seconds * FE.SAMPLE_RATE)
    cur, spans, pos = [], [], 0

    for pcm, text, _utt in utterances:
        gap = int(rng.uniform(*gap_range) * FE.SAMPLE_RATE)
        cur.append(to_int16(rng.normal(0, rng.uniform(20, 120), gap)))
        pos += gap
        tokens = tok.encode_text(text)
        if tokens:
            cur.append(pcm)
            spans.append((pos, pos + pcm.size, tokens))
            pos += pcm.size
        if pos >= target:
            yield np.concatenate(cur), spans
            cur, spans, pos = [], [], 0
    if spans:
        yield np.concatenate(cur), spans


def featurize(job):
    """One stream -> int8 features plus utterance spans in encoder steps."""
    pcm, spans = job
    feats = FE.Frontend().stream(pcm)
    out = []
    for start, end, tokens in spans:
        s = int(start // FE.FRAME_HOP) // STEP_FRAMES
        e = int(end // FE.FRAME_HOP) // STEP_FRAMES
        if e > s:
            out.append([s, e, tokens])
    return feats, out


# ------------------------------------------------------------- vocabulary --


def resolve_vocab(args):
    """Freeze the vocabulary, or explain why it is being retrained.

    A vocabulary and a checkpoint are only meaningful together. Retraining it
    as a side effect of preparing a different corpus mix leaves every existing
    checkpoint and the generated `src/decoder/tokenizer.c` silently wrong --
    they still load, they still run, and they decode to fluent nonsense.
    """
    existing = WP.load(args.vocab_from) if args.vocab_from else WP.load()
    if existing is not None and not args.retrain_vocab:
        pieces = existing["pieces"]
        print(f"[prep] vocabulary: reusing {len(pieces)} pieces "
              f"(hash {WP.vocab_hash(pieces)}) -- pass --retrain-vocab to rebuild")
        return WP.Tokenizer(pieces), WP.vocab_hash(pieces)

    print("[prep] vocabulary: training from transcripts (text only, no decode)")
    texts = [text for _f, _u, text in iter_transcripts(download(args.root, args.split))]
    pieces = WP.train_vocab(texts, args.vocab)
    tok = WP.Tokenizer(pieces)
    idx, score = WP.build_bigram_counts(tok, texts)
    WP.save(pieces, idx, score)
    learned = [p for p in pieces if len(p.strip()) > 1 and not p.startswith("<")]
    print(f"[prep] vocabulary: {len(pieces)} pieces, {len(learned)} merged, "
          f"hash {WP.vocab_hash(pieces)}, e.g. {learned[:8]}")
    return tok, WP.vocab_hash(pieces)


# ---------------------------------------------------------------- driver ---


def prepare_split(args, name, split, tok, vocab_hash, limit_hours):
    rng = np.random.default_rng(args.seed)
    utterances = iter_utterances(args.root, split, limit_hours)
    streams = iter_streams(utterances, tok, rng, args.stream_seconds, tuple(args.gap))

    meta = {"corpus": split, "vocab_hash": vocab_hash, "seed": args.seed,
            "stream_seconds": args.stream_seconds, "gap_range": list(args.gap),
            "frontend": {"cmn_shift": FE.CMN_SHIFT, "pcen_alpha": FE.PCEN_ALPHA_Q8,
                         "pcen_knee": FE.PCEN_KNEE, "pcen_compress": FE.PCEN_COMPRESS_SHIFT}}

    # Augmentation.
    noise_bank = None
    augment_meta = None
    if args.augment:
        noise_bank = NoiseBank()
        aug_cfg = {"snr_range": list(args.augment_snr),
                   "level_drift": args.augment_level,
                   "clipping": args.augment_clip}
        meta["augment"] = aug_cfg
        augment_meta = f"augment snr={args.augment_snr}"

    def _maybe_augment(job):
        pcm, spans = job
        if noise_bank is not None:
            pcm = augment_stream(pcm, spans, rng, noise_bank,
                                 snr_range=args.augment_snr,
                                 level_drift=args.augment_level,
                                 clipping=args.augment_clip)
        return pcm, spans

    writer = ShardWriter(args.out, name, meta)

    n_utt = 0
    if args.workers > 1:
        import multiprocessing as mp

        # imap, not imap_unordered: ordered results cost a little throughput
        # when one stream is slow, and buy a shard layout that is identical on
        # every re-run. A dataset you cannot regenerate byte-for-byte is one
        # you cannot bisect when a training run goes wrong.
        with mp.Pool(args.workers) as pool:
            for feats, spans in pool.imap(featurize,
                                          map(_maybe_augment, streams),
                                          chunksize=1):
                writer.add(feats, spans)
                n_utt += len(spans)
                if writer.total_frames % 500_000 < 6000:
                    print(f"[prep] {name}: {writer.total_frames/100/3600:.2f} h", flush=True)
    else:
        for job in streams:
            feats, spans = featurize(_maybe_augment(job))
            writer.add(feats, spans)
            n_utt += len(spans)

    path = writer.close()
    steps = writer.total_frames // STEP_FRAMES
    print(f"[prep] {name}: {n_utt} utterances, {steps} encoder steps "
          f"({steps/12.5/3600:.2f} h) -> {path}")
    return writer.total_frames


def write_calibration(out, frames_per_window=800, count=64):
    """Calibration windows for post-training quantization.

    Streaming context, not isolated clips, so the activation ranges match
    deployment. §9.3 also wants these stratified across conditions -- once
    augmentation lands, sample by the condition id rather than taking a prefix.
    """
    from train.asr_shards import load_shards

    feats, _spans, _meta = load_shards(os.path.join(out, "train_manifest.json"))
    picked = [np.asarray(f[:frames_per_window]) for f in feats
              if f.shape[0] >= frames_per_window][:count]
    cal = np.array(picked, dtype=np.int8)
    np.save(os.path.join(out, "cal_feats.npy"), cal)
    print(f"[prep] calibration windows {cal.shape} -> cal_feats.npy")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--split", default="dev-clean",
                    help="LibriSpeech split: dev-clean, test-clean, train-clean-100")
    ap.add_argument("--val-split", default="test-clean")
    ap.add_argument("--hours", type=float, default=0.0, help="0 = whole split")
    ap.add_argument("--val-hours", type=float, default=0.4)
    ap.add_argument("--vocab", type=int, default=384)
    ap.add_argument("--vocab-from", default=None, help="path to a frozen vocab.json")
    ap.add_argument("--retrain-vocab", action="store_true",
                    help="rebuild the vocabulary; invalidates every existing checkpoint")
    ap.add_argument("--stream-seconds", type=float, default=60.0)
    ap.add_argument("--gap", type=float, nargs=2, default=(0.15, 1.2))
    ap.add_argument("--seed", type=int, default=17)
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--root", default=os.path.expanduser("~/.cache/microzip_data"))
    ap.add_argument("--out", default=CACHE)

    # Augmentation (default: off).
    ap.add_argument("--augment", action="store_true",
                    help="Apply PCM augmentation (MUSAN noise, level drift, clipping)")
    ap.add_argument("--augment-snr", type=float, nargs=2, default=(0, 20),
                    help="SNR range (low high) for noise mixing (default: 0 20)")
    ap.add_argument("--augment-level", action="store_true", default=True,
                    help="Apply level drift (default: on when --augment)")
    ap.add_argument("--augment-clip", action="store_true", default=True,
                    help="Apply clipping (default: on when --augment)")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    free_gb = shutil.disk_usage(args.out).free / 1e9
    if args.hours:
        want_gb = args.hours * 3600 * 100 * BYTES_PER_FRAME / 1e9
        print(f"[prep] disk: {free_gb:.1f} GB free, features will need ~{want_gb:.1f} GB")
        if want_gb > free_gb * 0.8:
            raise SystemExit("[prep] refusing to start: not enough free disk")
    else:
        print(f"[prep] disk: {free_gb:.1f} GB free (features cost ~23 MB per audio-hour)")

    tok, vocab_hash = resolve_vocab(args)
    prepare_split(args, "train", args.split, tok, vocab_hash, args.hours)
    prepare_split(args, "val", args.val_split, tok, vocab_hash, args.val_hours)
    write_calibration(args.out)
    print(f"[prep] done: {args.out}")


if __name__ == "__main__":
    main()
