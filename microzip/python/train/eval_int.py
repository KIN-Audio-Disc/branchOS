"""Accuracy of the quantized integer model, before anything is flashed.

    python -m train.eval_int [--clips 300]

Runs the NumPy integer reference -- the same arithmetic the device executes,
kernel for kernel -- over held-out test features and reports accuracy next to
the float student's. The gap between the two is the cost of quantization, and
it is the number worth knowing before spending four minutes on a flash cycle.
"""

import argparse
import json
import os

import numpy as np
import torch

from intref.model import ReferenceModel
from model.config import CONFIGS
from train.prepare import CACHE
from train.quantize import build_bag, calibrate
from train.student import Student


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--checkpoint", default=os.path.join(CACHE, "student.pt"))
    ap.add_argument("--config", default="MicroZip-SVDF-KWS")
    ap.add_argument("--clips", type=int, default=300)
    args = ap.parse_args()

    cfg = CONFIGS[args.config]
    model = Student(cfg)
    ckpt = torch.load(args.checkpoint, map_location="cpu", weights_only=False)
    model.load_state_dict(ckpt["model"])
    model.eval()

    val = np.load(os.path.join(CACHE, "val_feats.npy"))
    cal = calibrate(model, val, "cpu")
    bag, _ = build_bag(model, cal)

    feats = np.load(os.path.join(CACHE, "test_feats.npy"))
    labels = np.load(os.path.join(CACHE, "test_labels.npy"))
    rng = np.random.default_rng(0)
    idx = rng.choice(len(labels), min(args.clips, len(labels)), replace=False)

    with torch.no_grad():
        fl = model.clip_logits(torch.from_numpy(feats[idx].astype(np.float32))).argmax(1).numpy()
    float_acc = (fl == labels[idx]).mean()

    correct = 0
    for k, i in enumerate(idx):
        ref = ReferenceModel(cfg, bag)
        outs = ref.run(feats[i])
        if not outs:
            continue
        # Clip decision: sum the per-step logits, matching the device's
        # smoothing over the 12.5 Hz grid.
        acc = np.sum([o["logits"].astype(np.int32) for o in outs], axis=0)
        correct += int(np.argmax(acc) == labels[i])
        if (k + 1) % 50 == 0:
            print(f"  int reference {k+1}/{len(idx)}", flush=True)
    int_acc = correct / len(idx)

    print(f"\nfloat student : {float_acc*100:.2f}%  ({len(idx)} clips)")
    print(f"int8/int4     : {int_acc*100:.2f}%")
    print(f"quantization cost: {(float_acc-int_acc)*100:+.2f} points")

    with open(os.path.join(CACHE, "int_eval.json"), "w") as f:
        json.dump({"clips": len(idx), "float_acc": float(float_acc),
                   "int_acc": float(int_acc)}, f, indent=2)


if __name__ == "__main__":
    main()
