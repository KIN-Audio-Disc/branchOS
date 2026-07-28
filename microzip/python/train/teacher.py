"""Cache teacher logits for distillation (§9.1).

Teacher: `MIT/ast-finetuned-speech-commands-v2`, an Audio Spectrogram
Transformer fine-tuned on the same 35 keywords. It is a training-time tool and
ships nothing -- exactly the role §9.1 gives the teacher.

Distilling from it rather than training on hard labels alone is what lets a
358 K-parameter student learn a task an 87 M-parameter model solves: the soft
posteriors carry which words are confusable ("no"/"go", "three"/"tree"), which
one-hot targets throw away.

The teacher runs on its own feature extractor over raw audio -- it has nothing
to do with the device frontend, and must not be made to share it.

    python -m train.teacher [--split train] [--batch 16]
"""

import argparse
import json
import os

import numpy as np
import torch

from train.prepare import CACHE, WORDS

MODEL_ID = "MIT/ast-finetuned-speech-commands-v2"


def device_for_torch():
    if torch.backends.mps.is_available():
        return "mps"
    return "cuda" if torch.cuda.is_available() else "cpu"


def load_teacher(device):
    from transformers import ASTForAudioClassification, AutoFeatureExtractor

    extractor = AutoFeatureExtractor.from_pretrained(MODEL_ID)
    model = ASTForAudioClassification.from_pretrained(MODEL_ID).to(device).eval()
    labels = [model.config.id2label[i] for i in range(model.config.num_labels)]
    # Teacher order -> our order. Getting this wrong trains the student to
    # confidently predict the wrong word, and nothing downstream would notice.
    perm = np.array([labels.index(w) for w in WORDS], dtype=np.int64)
    return model, extractor, perm


@torch.no_grad()
def logits_for_paths(paths, model, extractor, perm, device, batch=16, progress_every=500):
    import soundfile as sf

    out = np.zeros((len(paths), len(WORDS)), dtype=np.float32)
    valid = np.zeros(len(paths), dtype=bool)

    pending, index_of = [], []
    def flush():
        if not pending:
            return
        inputs = extractor(pending, sampling_rate=16000, return_tensors="pt")
        values = inputs.input_values.to(device)
        logits = model(input_values=values).logits.float().cpu().numpy()
        for slot, row in zip(index_of, logits):
            out[slot] = row[perm]
            valid[slot] = True
        pending.clear()
        index_of.clear()

    for i, path in enumerate(paths):
        if path:  # silence clips carry no path and get no teacher target
            audio, _ = sf.read(path, dtype="float32")
            if audio.size < 16000:
                audio = np.pad(audio, (0, 16000 - audio.size))
            pending.append(audio[:16000])
            index_of.append(i)
        if len(pending) >= batch:
            flush()
        if progress_every and (i + 1) % progress_every == 0:
            print(f"  teacher {i + 1}/{len(paths)}", flush=True)
    flush()
    return out, valid


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--splits", nargs="+", default=["train", "val", "test"])
    ap.add_argument("--batch", type=int, default=16)
    args = ap.parse_args()

    device = device_for_torch()
    print(f"[teacher] {MODEL_ID} on {device}", flush=True)
    model, extractor, perm = load_teacher(device)

    for split in args.splits:
        with open(os.path.join(CACHE, f"{split}_paths.json")) as f:
            paths = json.load(f)
        print(f"[teacher] {split}: {len(paths)} clips", flush=True)
        logits, valid = logits_for_paths(paths, model, extractor, perm, device, args.batch)
        np.save(os.path.join(CACHE, f"{split}_teacher.npy"), logits)
        np.save(os.path.join(CACHE, f"{split}_teacher_valid.npy"), valid)

        labels = np.load(os.path.join(CACHE, f"{split}_labels.npy"))
        m = valid & (labels < len(WORDS))
        acc = (logits[m].argmax(1) == labels[m]).mean() if m.any() else float("nan")
        print(f"[teacher] {split}: teacher accuracy {acc * 100:.2f}% over {m.sum()} clips",
              flush=True)


if __name__ == "__main__":
    main()
