"""Sharded, memory-mapped storage for continuous feature streams.

The original single `np.savez_compressed` of one giant object array cost 17.9
MB per audio-hour and had to be fully resident to read one window from it. At
500 h that is 9 GB of RAM before training starts; at 2000 h it is not a plan.

Format, deliberately boring so it can be inspected with `ls` and `jq`:

    {split}_shard_0000.npy    [total_frames, 64] int8, streams concatenated
    {split}_shard_0000.json   {"streams": [{"off":, "n":, "spans":[...]}]}
    {split}_manifest.json     {"shards": [...], "meta": {...}}

Features are memory-mapped, so a 46 GB dataset never enters RAM -- the OS pages
in the windows actually touched. Compression is dropped on purpose: it buys 22%
on int8 features and costs random access, which is a bad trade at any size.

`meta` carries the vocabulary hash, the augmentation config and the RNG seed,
so a dataset is self-describing and a mismatched checkpoint is caught rather
than silently decoded.
"""

import json
import os

import numpy as np

MEL_BINS = 64


class ShardWriter:
    """Streams in, shards out. Never holds more than one shard in memory."""

    def __init__(self, out_dir, split, meta, max_frames=20_000_000):
        # 20M frames = 1.28 GB per shard at 64 int8 bins, ~55 h of audio.
        self.dir = out_dir
        self.split = split
        self.meta = dict(meta)
        self.max_frames = max_frames
        self.shards = []
        self._reset()
        os.makedirs(out_dir, exist_ok=True)

    def _reset(self):
        self._chunks = []
        self._streams = []
        self._frames = 0

    def add(self, feats, spans):
        """One stream: [T, 64] int8 features and its utterance spans."""
        if feats.shape[0] == 0:
            return
        self._streams.append({"off": self._frames, "n": int(feats.shape[0]), "spans": spans})
        self._chunks.append(np.ascontiguousarray(feats, dtype=np.int8))
        self._frames += int(feats.shape[0])
        if self._frames >= self.max_frames:
            self.flush()

    def flush(self):
        if not self._chunks:
            return
        index = len(self.shards)
        base = f"{self.split}_shard_{index:04d}"
        np.save(os.path.join(self.dir, base + ".npy"), np.concatenate(self._chunks))
        with open(os.path.join(self.dir, base + ".json"), "w") as f:
            json.dump({"streams": self._streams}, f)
        self.shards.append({"base": base, "frames": self._frames,
                            "streams": len(self._streams)})
        self._reset()

    def close(self):
        self.flush()
        path = os.path.join(self.dir, f"{self.split}_manifest.json")
        with open(path, "w") as f:
            json.dump({"shards": self.shards, "meta": self.meta}, f, indent=2)
        return path

    @property
    def total_frames(self):
        return sum(s["frames"] for s in self.shards) + self._frames


def load_shards(path):
    """Manifest path or directory -> (feats, spans, meta).

    `feats` entries are memmap *views*, not copies: slicing a window pages in
    only the frames it touches. Anything that needs a real array must say so
    (`np.asarray(...)`), which `batchify` already does when it casts to float32.
    """
    if os.path.isdir(path):
        candidates = sorted(f for f in os.listdir(path) if f.endswith("_manifest.json"))
        if not candidates:
            raise SystemExit(f"no manifest in {path}")
        path = os.path.join(path, candidates[0])
    root = os.path.dirname(path)
    with open(path) as f:
        manifest = json.load(f)

    feats, spans = [], []
    for shard in manifest["shards"]:
        block = np.load(os.path.join(root, shard["base"] + ".npy"), mmap_mode="r")
        with open(os.path.join(root, shard["base"] + ".json")) as f:
            index = json.load(f)
        for s in index["streams"]:
            feats.append(block[s["off"]: s["off"] + s["n"]])
            spans.append(s["spans"])
    return feats, spans, manifest.get("meta", {})
