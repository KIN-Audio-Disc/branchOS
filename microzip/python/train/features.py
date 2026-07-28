"""Feature extraction for training, using the device's own frontend.

Earlier this file held a fast float mirror of the fixed-point frontend. That
was the wrong trade: a mirror has to be verified, and when it drifts the
student silently trains on features the device will never produce.

Instead this calls `intref.frontend.Frontend` directly -- the bit-exact twin of
`src/frontend/frontend.c` -- and parallelises across processes. Extraction of
the full Speech Commands training set takes a few minutes, which is a one-time
cost paid once and cached, in exchange for zero train/deploy feature mismatch.
"""

import os

import numpy as np
import soundfile as sf

from intref.frontend import Frontend
from model.config import MEL_BINS

CLIP_FRAMES = 98  # 1 s at 10 ms hop, minus the analysis window


def features_for_file(path, frames=CLIP_FRAMES):
    """One wav -> [frames, MEL_BINS] int8, padded or truncated to a fixed length."""
    pcm, _ = sf.read(path, dtype="int16")
    feats = Frontend().stream(pcm)
    out = np.zeros((frames, MEL_BINS), dtype=np.int8)
    n = min(frames, feats.shape[0])
    out[:n] = feats[:n]
    return out


def features_for_pcm(pcm, frames=CLIP_FRAMES):
    """Same as features_for_file but for in-memory PCM (silence crops)."""
    feats = Frontend().stream(np.asarray(pcm, dtype=np.int16))
    out = np.zeros((frames, MEL_BINS), dtype=np.int8)
    n = min(frames, feats.shape[0])
    out[:n] = feats[:n]
    return out


def _worker(args):
    index, path = args
    try:
        return index, features_for_file(path)
    except Exception:
        return index, np.zeros((CLIP_FRAMES, MEL_BINS), dtype=np.int8)


def _pcm_worker(args):
    index, pcm = args
    return index, features_for_pcm(pcm)


def _extract(worker, items, workers=None, progress_every=5000):
    from multiprocessing import Pool

    workers = workers or max(1, (os.cpu_count() or 4) - 1)
    out = np.zeros((len(items), CLIP_FRAMES, MEL_BINS), dtype=np.int8)
    with Pool(workers) as pool:
        for done, (index, feats) in enumerate(
            pool.imap_unordered(worker, list(enumerate(items)), chunksize=64), 1
        ):
            out[index] = feats
            if progress_every and done % progress_every == 0:
                print(f"  features {done}/{len(items)}", flush=True)
    return out


def extract_many(paths, workers=None, progress_every=5000):
    """Parallel extraction preserving input order."""
    return _extract(_worker, paths, workers, progress_every)


def extract_many_pcm(clips, workers=None, progress_every=5000):
    """Same, for in-memory PCM. The silence class is thousands of crops now,
    which is minutes of wall clock if it runs on one core."""
    return _extract(_pcm_worker, clips, workers, progress_every)
