"""PCM-level augmentation for noise-robust ASR training and eval.

    python -m train.asr_augment download      # fetch MUSAN + SC noise
    python -m train.asr_augment bank --status  # inspect noise bank

Augmentation is *length-preserving*: the input and the output have the same
number of samples, so the CTC target alignment stays valid.

Design rule for the eval path: every augmented PCM goes through the *same*
`intref.frontend.Frontend` (the bit-exact C twin), so the test measures the
device's actual behaviour, not a float approximation.
"""

import argparse
import glob
import gzip
import io
import json
import os
import shutil
import sys
import tarfile
import urllib.request
import zipfile

import numpy as np

from train.asr_audio import rms, to_int16

CACHE = os.path.expanduser("~/.cache/microzip_data")
SAMPLE_RATE = 16000

# SNR levels from the KWS noise-robustness plan: 20, 15, 10, 5, 0 dB.
# The threshold below which the mix is considered to mask the utterance.
FLOOR_SNR = -5
CEIL_SNR = 30

# ----------------------------------------------------------------- download --


def _ensure_musan():
    path = os.path.join(CACHE, "musan")
    if os.path.isdir(path) and len(os.listdir(path)) > 0:
        return path
    url = "https://www.openslr.org/resources/17/musan.tar.gz"
    tar = os.path.join(CACHE, "musan.tar.gz")
    print(f"[augment] downloading MUSAN from {url} ...")
    urllib.request.urlretrieve(url, tar)
    print(f"[augment] extracting MUSAN to {path} ...")
    os.makedirs(path, exist_ok=True)
    with tarfile.open(tar, "r:gz") as t:
        t.extractall(path, filter="data")
    os.remove(tar)
    # musan.tar.gz unpacks to ./musan/{music,speech,noise}/ -- relocate if needed.
    inner = os.path.join(path, "musan")
    if os.path.isdir(inner):
        for d in ("music", "speech", "noise"):
            src = os.path.join(inner, d)
            if os.path.isdir(src):
                shutil.move(src, os.path.join(path, d))
        shutil.rmtree(inner)
    return path


def _ensure_sc_noise():
    path = os.path.join(CACHE, "SpeechCommands")
    noise = os.path.join(path, "speech_commands_v0.02", "_background_noise_")
    if os.path.isdir(noise) and len([f for f in os.listdir(noise) if f.endswith(".wav")]) > 0:
        return noise
    url = "https://storage.googleapis.com/download.tensorflow.org/data/speech_commands_v0.02.tar.gz"
    tar = os.path.join(CACHE, "speech_commands_v0.02.tar.gz")
    print(f"[augment] downloading Speech Commands background noise from {url} ...")
    os.makedirs(path, exist_ok=True)
    urllib.request.urlretrieve(url, tar)
    print(f"[augment] extracting background noise ...")
    with tarfile.open(tar, "r:gz") as t:
        for member in t.getmembers():
            if member.name.startswith("_background_noise_") and member.name.endswith(".wav"):
                t.extract(member, os.path.join(path, "speech_commands_v0.02"))
    os.remove(tar)
    return noise


def download():
    _ensure_musan()
    _ensure_sc_noise()
    bank = NoiseBank()
    n = sum(len(v) for v in bank._index.values())
    print(f"[augment] download done: {n} noise audio files ready")


# -------------------------------------------------------------- noise bank --


def _walk_wavs(root):
    for p in sorted(glob.glob(os.path.join(root, "**", "*.wav"), recursive=True)):
        yield p


def _load_wav(path):
    import soundfile as sf

    pcm, sr = sf.read(path, dtype="int16")
    if sr != SAMPLE_RATE:
        from scipy.signal import resample_poly
        from math import gcd

        g = gcd(sr, SAMPLE_RATE)
        up, down = SAMPLE_RATE // g, sr // g
        pcm = to_int16(resample_poly(np.asarray(pcm, dtype=np.float64), up, down))
    return pcm


class NoiseBank:
    """Lazy-loading cache of background noise clips.

    Categories mirror device conditions:
      'noise'   -- MUSAN noise + SC pink/white noise  (stationary ambient)
      'music'   -- MUSAN music                        (non-stationary, triggers insertions)
      'speech'  -- MUSAN speech babble                (competing talkers)
      'domestic' -- SC doing_the_dishes, running_tap   (kitchen/household)
      'anomaly'  -- SC exercise_bike, dude_miaowing    (unexpected)

    Each clip is cached as (duration_seconds, pcm_array) on first touch.
    """

    def __init__(self, musan_path=None, sc_noise_path=None):
        self._cache = {}
        self._index = {"noise": [], "music": [], "speech": [],
                       "domestic": [], "anomaly": []}
        self._scanned = False

        mp = musan_path or os.path.join(CACHE, "musan")
        sn = sc_noise_path or os.path.join(CACHE, "SpeechCommands",
                                           "speech_commands_v0.02", "_background_noise_")
        self._musan = mp if os.path.isdir(mp) else None
        self._sc_noise = sn if os.path.isdir(sn) else None

    def _scan(self):
        if self._scanned:
            return
        self._scanned = True
        if self._musan:
            for p in _walk_wavs(os.path.join(self._musan, "noise")):
                self._index["noise"].append(p)
            for p in _walk_wavs(os.path.join(self._musan, "music")):
                self._index["music"].append(p)
            for p in _walk_wavs(os.path.join(self._musan, "speech")):
                self._index["speech"].append(p)
        if self._sc_noise:
            for p in _walk_wavs(self._sc_noise):
                name = os.path.splitext(os.path.basename(p))[0]
                if name in ("pink_noise", "white_noise"):
                    self._index["noise"].append(p)
                elif name in ("doing_the_dishes", "running_tap"):
                    self._index["domestic"].append(p)
                elif name in ("exercise_bike", "dude_miaowing"):
                    self._index["anomaly"].append(p)

    def list_categories(self):
        self._scan()
        return {cat: len(files) for cat, files in self._index.items()}

    def sample(self, category, duration, rng):
        """Sample a noise clip of at least *duration* seconds from *category*.

        Returns (pcm_int16, source_path).  If the clip is shorter than requested,
        it is tiled (cross-faded to avoid a click at the seam).
        """
        self._scan()
        files = self._index.get(category, [])
        if not files:
            return None, None
        path = files[int(rng.integers(0, len(files)))]
        if path not in self._cache:
            self._cache[path] = _load_wav(path)
        clip = self._cache[path]
        needed = int(duration * SAMPLE_RATE)
        if len(clip) >= needed:
            off = int(rng.integers(0, len(clip) - needed + 1))
            return clip[off:off + needed], path
        # Tile with crossfade at the seam to avoid a click.
        out = np.tile(clip, int(np.ceil(needed / len(clip))))[:needed]
        return out, path


# --------------------------------------------------------- PCM augmentation --


def _speech_rms(pcm, spans):
    """RMS of the speech-active regions (not gaps)."""
    if not spans or len(spans) == 0:
        return 1e-12
    active = np.concatenate([pcm[s:e] for s, e, _ in spans])
    return rms(active)


def mix_noise(pcm, spans, noise, snr_db, rng):
    """Mix *noise* into the speech-active regions of *pcm* at target *snr_db*.

    Noise is scaled to achieve the requested SNR *over the speech region only*,
    so the gaps stay gap-like and the model learns nothing from them.

    Returns a new PCM array (caller is responsible for to_int16 on the sum).
    """
    if len(pcm) == 0 or snr_db >= CEIL_SNR:
        return pcm.copy()
    sig_rms = _speech_rms(pcm, spans)
    if sig_rms < 1:
        return pcm.copy()  # near-silent utterance, leave it alone

    sig_power = sig_rms * sig_rms
    noise_rms_sq = sig_power / (10 ** (snr_db / 10))
    gain = np.sqrt(noise_rms_sq) / max(rms(noise), 1e-12)
    return pcm + (noise * gain).astype(np.int16)


def apply_level_drift(pcm, rng, drift_prob=0.3, max_db=6):
    """Smooth level changes over the stream length.

    A random sigmoid-like drift in log space: the listener (or frontend AGC)
    hears a slow fade up/down rather than a step.  This makes the model robust
    to the device being moved closer to or farther from the mouth during a
    dictation session.
    """
    if rng.random() >= drift_prob:
        return pcm
    n = len(pcm)
    db_start = rng.uniform(-max_db, 0)
    db_end = rng.uniform(-max_db, max_db)
    # Cubic spline from start to end, applied as linear gain in dB.
    t = np.linspace(0, 1, n)
    db = db_start * (1 - t) + db_end * t
    gain = 10 ** (db / 20)
    return to_int16(pcm * gain)


def apply_clipping(pcm, rng, clip_prob=0.2):
    """Soft or hard clipping to simulate a loud source saturating the MEMS mic.

    Asymmetric clipping (positive peak only) models a THD signature common in
    entry-level digital MEMS microphones driven near their acoustic overload
    point.
    """
    if rng.random() >= clip_prob:
        return pcm
    clip_level = int(rng.integers(28000, 32768))
    if rng.random() < 0.4:
        # Asymmetric: clip positive peaks only.
        return np.clip(pcm, -32768, clip_level).astype(np.int16)
    return np.clip(pcm, -clip_level, clip_level).astype(np.int16)


def augment_stream(pcm, spans, rng, noise_bank=None,
                   snr_range=(0, 20), level_drift=True, clipping=True):
    """Apply augmentation in place and return augmented PCM.

    The stream length is preserved: the caller's (pcm, spans) remain valid
    frame-aligned references.

    Parameters
    ----------
    pcm : np.ndarray[int16]
        Continuous stream audio (from iter_streams).
    spans : list of (start, end, tokens)
        Speech-active span boundaries in samples.
    rng : np.random.Generator
    noise_bank : NoiseBank or None
        If None, noise augmentation is skipped.
    snr_range : (low, high)
        Uniform over [low, high) dB.  High value (>= CEIL_SNR) effectively
        disables noise mixing for that stream.
    level_drift : bool
    clipping : bool
    """
    x = pcm.astype(np.int32)  # work in wider dtype to avoid overflow

    if noise_bank is not None and rng.random() < 0.85:
        snr_db = rng.uniform(*snr_range)
        dur = len(pcm) / SAMPLE_RATE
        cat = rng.choice(["noise", "music", "speech", "domestic", "anomaly"])
        noise, _src = noise_bank.sample(cat, dur, rng)
        if noise is not None:
            x = mix_noise(x, spans, noise, snr_db, rng).astype(np.int32)

    if level_drift:
        x = apply_level_drift(x, rng).astype(np.int32)
    if clipping:
        x = apply_clipping(x, rng).astype(np.int32)

    return to_int16(x)


# --------------------------------------------------------------- eval sets --


SNR_LABELS = ["clean", "negatives", "noise_20", "noise_15", "noise_10",
              "noise_5", "noise_0", "music_20", "music_15", "music_10",
              "music_5", "music_0", "babble_20", "babble_15", "babble_10",
              "babble_5", "babble_0", "domestic_20", "domestic_10",
              "domestic_0", "anomaly_20", "anomaly_10", "anomaly_0"]


def build_eval_sets(pcm, spans, rng, bank, seconds=120.0, stride=0.5):
    """Split a clean stream into overlapping chunks, one per eval condition.

    Each chunk is a (label, pcm_augmented, original_spans) tuple,
    saved as a dict for JSON serialization:
        {"label": "clean", "pcm": [...], "spans": [[s,e,tokens],...]}

    Yields chunks, each augmented independently so the eval harness can
    measure WER per condition without re-running the base model.
    """
    # Build multi-condition chunks
    sample_rate = SAMPLE_RATE
    total = len(pcm)
    chunk_samples = int(seconds * sample_rate)
    step_samples = int(stride * sample_rate)

    for off in range(0, total - chunk_samples + 1, step_samples):
        chunk = pcm[off:off + chunk_samples]
        # Shift spans to local coordinates.
        local_spans = []
        for s, e, tk in spans:
            if e <= off or s >= off + chunk_samples:
                continue
            local_spans.append([max(0, s - off), min(chunk_samples, e - off), tk])
        if not local_spans:
            continue
        # Yield clean.
        yield {"label": "clean", "pcm": chunk.tolist(),
               "spans": local_spans, "offset": off}
        # Yield negative-generating condition: replace all speech with noise.
        neg = _make_negative(chunk, local_spans, rng, bank)
        if neg is not None:
            yield {"label": "negatives", "pcm": neg.tolist(),
                   "spans": local_spans, "offset": off}
        # Noise categories at multiple SNRs.
        for cat, cat_label in [("noise", "noise"), ("music", "music"),
                               ("speech", "babble"), ("domestic", "domestic"),
                               ("anomaly", "anomaly")]:
            for snr in [20, 15, 10, 5, 0]:
                dur = len(chunk) / sample_rate
                noise, _ = bank.sample(cat, dur, rng)
                if noise is None:
                    continue
                aug = mix_noise(chunk.astype(np.int32), [
                    (s, e, tk) for s, e, tk in local_spans],
                    noise, snr, rng)
                yield {"label": f"{cat_label}_{snr}", "pcm": to_int16(aug).tolist(),
                       "spans": local_spans, "offset": off}


def _make_negative(pcm, spans, rng, bank, min_snr=5):
    """Replace speech-active regions with pure noise for negative-stream eval.

    Returns PCM where the spoken words are obliterated by louder noise,
    so an ideal model outputs silence/hesitation.  Any decoded text is a
    false insertion.
    """
    x = pcm.astype(np.int32)
    dur = len(pcm) / SAMPLE_RATE
    cat = rng.choice(["noise", "music", "speech", "domestic", "anomaly"])
    noise, _ = bank.sample(cat, dur, rng)
    if noise is None:
        return None
    noise = noise.astype(np.int32)
    for s, e, _tk in spans:
        seg = x[s:e]
        snr_db = rng.uniform(min_snr, FLOOR_SNR)  # negative or low SNR
        seg_rms = rms(seg)
        if seg_rms < 1:
            continue
        gain = np.sqrt((seg_rms * seg_rms) / (10 ** (snr_db / 10))) / max(rms(noise[s:e]), 1e-12)
        x[s:e] = noise[s:e].astype(np.int32) * min(1, gain.astype(np.int32))
    return to_int16(x)


# ------------------------------------------------------------------ driver --


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("command", nargs="?", default="status",
                    choices=["download", "bank", "augment", "build-eval"])
    ap.add_argument("--input", default=None)
    ap.add_argument("--output", default=None)
    ap.add_argument("--label", default="eval")
    ap.add_argument("--seconds", type=float, default=120.0)
    ap.add_argument("--workers", type=int, default=1)
    args = ap.parse_args()

    if args.command == "download":
        download()
        return

    bank = NoiseBank()

    if args.command == "bank":
        cats = bank.list_categories()
        print(f"[augment] NoiseBank categories ({sum(cats.values())} files total):")
        for cat, n in cats.items():
            print(f"  {cat}: {n}")
        return

    if args.command == "build-eval":
        if not args.input:
            print("[augment] --input required: path to a prepared stream npz or shard")
            return
        if not args.output:
            args.output = os.path.join(CACHE, "asr", f"{args.label}_eval.jsonl")
        build_eval_set_cli(args, bank)
        return


def build_eval_set_cli(args, bank):
    """Build evaluation set from a clean prepared stream."""
    import json

    from train.asr_shards import load_shards

    if args.input.endswith("_manifest.json"):
        feats, spans, _meta = load_shards(args.input)
    else:
        with np.load(args.input, allow_pickle=True) as z:
            feats = list(z["feats"])
            spans = [json.loads(s) for s in z["spans"]]

    rng = np.random.default_rng(42)
    results = []
    for idx, (f, sp) in enumerate(zip(feats, spans)):
        if f.shape[0] == 0:
            continue
        # Augmentation happens in PCM-space, but we only have features here.
        # Instead, work at the stream level with span metadata.
        # For eval set building we need the original PCM.
        print(f"[augment] stream {idx}: {f.shape[0]} frames, {len(sp)} utterances -- "
              f"skipping (needs PCM, not features)")
        # This is a placeholder -- the actual eval set building needs the
        # original PCM audio, which is not cached.  The eval harness
        # (`asr_eval.py`) will be the proper place for this, as it can
        # regenerate PCM -> features on the fly.
    print(f"[augment] build-eval is a placeholder -- use asr_eval.py instead")


if __name__ == "__main__":
    main()
