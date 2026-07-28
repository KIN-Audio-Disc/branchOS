"""Post-training quantization of the trained student into exporter tensors.

    python -m train.quantize [--checkpoint ~/.cache/.../student.pt]

Calibrates every activation boundary on real features, converts weights to the
dtypes each kernel actually takes (int8 for convolution and SVDF feature/time,
packed int4 for dense projections, §6.2), and derives the integer
multiplier/shift for every requantization point from the calibrated scales.

The output is a `WeightBag`-shaped object, so `export/build.py` emits it with
exactly the same code path that emitted the placeholder weights -- the C side
cannot tell the difference, which is the point.

§9.3 rules honoured here:
  * symmetric activations, zero point 0 everywhere
  * per-output-channel scales for convolution, per-tensor for s4 and SVDF
  * residual branches share scale and zero point exactly
  * no runtime division: every scale becomes an integer multiplier + shift
"""

import argparse
import os

import numpy as np
import torch

from export.weights import WeightBag
from intref.kernels import quantize_multiplier
from model.config import CONFIGS
from train.prepare import CACHE
from train.student import Student

ADD_LEFT_SHIFT = 20


class Calibrator:
    """Records max-abs of every named activation over calibration batches."""

    def __init__(self):
        self.max_abs = {}

    def observe(self, name, tensor):
        v = float(tensor.detach().abs().max().item())
        if not np.isfinite(v):
            v = 1.0
        self.max_abs[name] = max(self.max_abs.get(name, 0.0), v)
        return tensor

    def scale(self, name, bits=8, floor=1e-6):
        """Symmetric scale: max_abs maps to the top of the signed range."""
        top = (1 << (bits - 1)) - 1
        return max(self.max_abs.get(name, 1.0), floor) / top


def q_weight_per_tensor(w, bits=8):
    top = (1 << (bits - 1)) - 1
    scale = max(float(np.abs(w).max()), 1e-8) / top
    q = np.clip(np.round(w / scale), -top - 1 if bits == 8 else -top, top)
    return q, scale


def q_weight_per_channel(w, axis=0):
    """Per-output-channel int8, §9.3."""
    reduce_axes = tuple(i for i in range(w.ndim) if i != axis)
    amax = np.maximum(np.abs(w).max(axis=reduce_axes), 1e-8)
    scale = amax / 127.0
    shape = [1] * w.ndim
    shape[axis] = -1
    q = np.clip(np.round(w / scale.reshape(shape)), -128, 127)
    return q.astype(np.int8), scale


def q_bias(b, in_scale, w_scale):
    """int32 bias in units of the accumulator, per §9.3."""
    denom = np.maximum(in_scale * np.asarray(w_scale), 1e-12)
    return np.clip(np.round(np.asarray(b) / denom), -(2**31), 2**31 - 1).astype(np.int32)


def mult_shift(real):
    m, s = quantize_multiplier(float(max(real, 1e-12)))
    return int(m), int(s)


class TrainedBag(WeightBag):
    """WeightBag populated from a trained model instead of an RNG."""

    def __init__(self):
        super().__init__()
        self.rng = None  # nothing here is random

    def put_int8(self, name, arr):
        self.tensors[name] = np.asarray(arr, dtype=np.int8)

    def put_int16(self, name, arr):
        self.tensors[name] = np.asarray(arr, dtype=np.int16)

    def put_int32(self, name, arr):
        self.tensors[name] = np.asarray(arr, dtype=np.int32)

    def put_s4(self, name, logical):
        from intref.kernels import pack_s4

        logical = np.asarray(logical, dtype=np.int8)
        self.tensors[name] = pack_s4(logical).view(np.int8)
        self.unpacked[name] = logical


@torch.no_grad()
def calibrate(model: Student, feats, device, batches=8, batch=64):
    """Forward calibration data, recording activation ranges at every point
    the deployed graph requantizes."""
    cal = Calibrator()
    cfg = model.cfg
    rng = np.random.default_rng(1)

    for bi in range(batches):
        idx = rng.choice(len(feats), batch, replace=False)
        x = torch.from_numpy(feats[idx].astype(np.float32)).to(device)
        cal.observe("features", x)

        spec = cfg.stem
        h = x.transpose(1, 2).unsqueeze(1)
        h = model.stem.s0(torch.nn.functional.pad(h, (spec.s0_kernel[1] - 1, 0)))
        cal.observe("stem_s0", h)
        h = model.stem.s1(torch.nn.functional.pad(h, (spec.s1_kernel[1] - 1, 0)))
        cal.observe("stem_s1", h)
        b, c, f, t = h.shape
        flat = h.permute(0, 3, 2, 1).reshape(b, t, f * c)
        cal.observe("stem_s2_in", flat)
        cur = model.stem.s2(flat)
        cal.observe("stage_a_in", cur)

        def run_block(bi_index, blk, x_in, tag):
            hh = x_in
            if blk.spec.dw_kernel:
                hh = blk.dw(torch.nn.functional.pad(
                    x_in.transpose(1, 2), (blk.spec.dw_kernel - 1, 0))).transpose(1, 2)
                cal.observe(f"{tag}_dw", hh)
                hh = torch.nn.functional.hardswish(hh)
                cal.observe(f"{tag}_hswish", hh)
            u = blk.svdf(hh)
            cal.observe(f"{tag}_svdf", u)
            # the SVDF internal state: feature projection before the time filter
            proj = blk.svdf.feature(hh)
            cal.observe(f"{tag}_svdf_state", proj)
            g_pre = blk.gate(hh)
            cal.observe(f"{tag}_gate_pre", g_pre)
            g = torch.clamp(g_pre * 0.25 + 0.5, 0.0, 1.0)
            prod = u * g
            cal.observe(f"{tag}_gate_mul", prod)
            y = blk.proj(prod)
            cal.observe(f"{tag}_proj", y)
            out = y + x_in
            cal.observe(f"{tag}_out", out)
            return out

        names = [bb.name for bb in cfg.blocks]
        for i in model.stage_a:
            cur = run_block(i, model.blocks[i], cur, names[i])
        d0 = model.down[0]
        hh = d0.dw(torch.nn.functional.pad(
            cur.transpose(1, 2), (d0.spec.kernel - 1, 0))).transpose(1, 2)
        cal.observe("ds_ab_dw", hh)
        cur = torch.nn.functional.hardswish(d0.pw(hh))
        cal.observe("ds_ab_out", cur)
        for i in model.stage_b:
            cur = run_block(i, model.blocks[i], cur, names[i])
        d1 = model.down[1]
        hh = d1.dw(torch.nn.functional.pad(
            cur.transpose(1, 2), (d1.spec.kernel - 1, 0))).transpose(1, 2)
        cal.observe("ds_bc_dw", hh)
        cur = torch.nn.functional.hardswish(d1.pw(hh))
        cal.observe("ds_bc_out", cur)
        for i in model.stage_c:
            cur = run_block(i, model.blocks[i], cur, names[i])
        for i in model.bridge:
            cur = run_block(i, model.blocks[i], cur, names[i])
        cal.observe("head_in", cur)
        cal.observe("head_out", model.head(cur))
    return cal


def hswish_params(s_in, s_out):
    """arm_hard_swish_precise_s8 constants for measured scales.

    y = x*clamp(x+3,0,6)/6. In the quantized domain the clamp bounds are the
    real bounds divided by the input scale, `prescale` is a right shift that
    keeps x_q * xr_q inside int32, and the multiplier carries s_in^2 * 2^p / (6 * s_out).
    """
    relu_q3 = int(round(3.0 / s_in))
    relu_q6 = int(round(6.0 / s_in))
    prescale = 0
    while (relu_q6 >> prescale) * 127 > (1 << 22):
        prescale += 1
    real = (s_in * s_in * (1 << prescale)) / (6.0 * s_out)
    m, s = mult_shift(real)
    return dict(multiplier=m, shift=s, relu_q3=min(relu_q3, 32767),
                relu_q6=min(relu_q6, 32767), prescale=prescale)


def residual_params(s_in1, s_in2, s_out):
    """arm_elementwise_add_s8 constants; both branches meet at a common scale."""
    twice = 2.0 * max(s_in1, s_in2)
    m1, sh1 = mult_shift(s_in1 / twice)
    m2, sh2 = mult_shift(s_in2 / twice)
    mo, sho = mult_shift(twice / ((1 << ADD_LEFT_SHIFT) * s_out))
    return dict(left_shift=ADD_LEFT_SHIFT, in1_multiplier=m1, in1_shift=sh1,
                in2_multiplier=m2, in2_shift=sh2,
                out_multiplier=mo, out_shift=sho)


def build_bag(model: Student, cal: Calibrator):
    cfg = model.cfg
    bag = TrainedBag()
    sd = {k: v.detach().cpu().numpy() for k, v in model.state_dict().items()}

    s_feat = 1.0  # features are already on the int8 grid the device produces

    # ---- stem -------------------------------------------------------------
    st = cfg.stem
    w = sd["stem.s0.weight"]                       # [ch,1,kh,kw]
    q, sw = q_weight_per_channel(w, axis=0)
    bag.put_int8("stem_s0_w", q.transpose(0, 2, 3, 1))  # -> [ch,kh,kw,1]
    s_s0 = cal.scale("stem_s0")
    bag.put_int32("stem_s0_bias", q_bias(sd["stem.s0.bias"], s_feat, sw))
    ms = [mult_shift(s_feat * x / s_s0) for x in sw]
    bag.put_int32("stem_s0_mult", [m for m, _ in ms])
    bag.put_int32("stem_s0_shift", [s for _, s in ms])
    bag.weight_sums("stem_s0_weight_sums", bag.tensors["stem_s0_w"],
                    bag.tensors["stem_s0_bias"], axis=(1, 2, 3))

    w = sd["stem.s1.weight"]                       # [ch,1,kh,kw]
    q, sw = q_weight_per_channel(w, axis=0)
    q = q[:, 0].transpose(1, 2, 0)                 # -> [kh,kw,ch]
    bag.put_int8("stem_s1_w", q)
    s_s1 = cal.scale("stem_s1")
    bag.put_int32("stem_s1_bias", q_bias(sd["stem.s1.bias"], s_s0, sw))
    ms = [mult_shift(s_s0 * x / s_s1) for x in sw]
    bag.put_int32("stem_s1_mult", [m for m, _ in ms])
    bag.put_int32("stem_s1_shift", [s for _, s in ms])
    bag.weight_sums("stem_s1_weight_sums", q, bag.tensors["stem_s1_bias"], axis=(0, 1))

    w = sd["stem.s2.weight"]                       # [d_out, s2_in]
    q, sw = q_weight_per_tensor(w, bits=4)
    bag.put_s4("stem_s2_w", q)
    s_a_in = cal.scale("stage_a_in")
    bag.put_int32("stem_s2_bias", q_bias(sd["stem.s2.bias"], s_s1, sw))
    m, s = mult_shift(s_s1 * sw / s_a_in)
    bag.params["stem_s2"] = dict(multiplier=m, shift=s)

    # ---- blocks -----------------------------------------------------------
    stage_in = {"a": s_a_in}
    names = [b.name for b in cfg.blocks]
    for i, spec in enumerate(cfg.blocks):
        n = spec.name
        s_x = cal.scale(f"{n}_out") if i > 0 else s_a_in
        s_in = cal.scale("stage_a_in") if n == names[0] else cal.scale(f"{n}_in_unused")
        # the block input scale is the previous block's output (or the stage input)
        s_block_in = _block_input_scale(cfg, cal, model, i, s_a_in)

        if spec.dw_kernel:
            w = sd[f"blocks.{i}.dw.weight"]        # [d,1,k]
            q, sw = q_weight_per_channel(w, axis=0)
            bag.put_int8(f"{n}_dw_w", q[:, 0].transpose(1, 0))   # -> [k,d]
            s_dw = cal.scale(f"{n}_dw")
            bag.put_int32(f"{n}_dw_bias", q_bias(sd[f"blocks.{i}.dw.bias"], s_block_in, sw))
            ms = [mult_shift(s_block_in * x / s_dw) for x in sw]
            bag.put_int32(f"{n}_dw_mult", [m for m, _ in ms])
            bag.put_int32(f"{n}_dw_shift", [s for _, s in ms])
            bag.weight_sums(f"{n}_dw_weight_sums", bag.tensors[f"{n}_dw_w"],
                            bag.tensors[f"{n}_dw_bias"], axis=0)
            s_h = cal.scale(f"{n}_hswish")
            bag.params[f"{n}_hswish"] = hswish_params(s_dw, s_h)
        else:
            s_h = s_block_in

        # SVDF: feature int8 per-tensor, time int8/int16, state per dtype
        wf = sd[f"blocks.{i}.svdf.feature.weight"]              # [units*rank, d]
        qf, swf = q_weight_per_tensor(wf, bits=8)
        bag.put_int8(f"{n}_svdf_feature_w", qf)
        if spec.state_dtype == "int8":
            # arm_svdf_state_s16_s8 has no kernel-sum context; only the int8
            # state variant needs one.
            bag.kernel_sums(f"{n}_svdf_kernel_sums", bag.tensors[f"{n}_svdf_feature_w"])
        state_bits = 16 if spec.state_dtype == "int16" else 8
        s_state = cal.scale(f"{n}_svdf_state", bits=state_bits)

        wt = sd[f"blocks.{i}.svdf.time.weight"][:, 0]           # [units*rank, memory]
        qt, swt = q_weight_per_tensor(wt, bits=8)
        if spec.state_dtype == "int16":
            bag.put_int16(f"{n}_svdf_time_w", qt)
        else:
            bag.put_int8(f"{n}_svdf_time_w", qt)

        s_svdf = cal.scale(f"{n}_svdf")
        bag.put_int32(f"{n}_svdf_bias", q_bias(sd[f"blocks.{i}.svdf.bias"], s_state, swt))
        m, s = mult_shift(s_h * swf / s_state)
        bag.params[f"{n}_svdf_in"] = dict(multiplier=m, shift=s)
        m, s = mult_shift(s_state * swt / s_svdf)
        bag.params[f"{n}_svdf_out"] = dict(multiplier=m, shift=s)

        # gate FC (s4) -> hard sigmoid (affine + clamp)
        wg = sd[f"blocks.{i}.gate.weight"]
        qg, swg = q_weight_per_tensor(wg, bits=4)
        bag.put_s4(f"{n}_gate_w", qg)
        s_gpre = cal.scale(f"{n}_gate_pre")
        bag.put_int32(f"{n}_gate_bias", q_bias(sd[f"blocks.{i}.gate.bias"], s_h, swg))
        m, s = mult_shift(s_h * swg / s_gpre)
        bag.params[f"{n}_gate"] = dict(multiplier=m, shift=s)

        s_gate = 1.0 / 127.0  # hard sigmoid output lives in [0,1]
        m, s = mult_shift(s_gpre * 0.25 / s_gate)
        bag.params[f"{n}_hsigmoid"] = dict(multiplier=m, shift=s,
                                           output_offset=int(round(0.5 / s_gate)),
                                           act_min=0, act_max=127)

        s_mul = cal.scale(f"{n}_gate_mul")
        m, s = mult_shift(s_svdf * s_gate / s_mul)
        bag.params[f"{n}_gate_mul"] = dict(multiplier=m, shift=s)

        wp = sd[f"blocks.{i}.proj.weight"]
        qp, swp = q_weight_per_tensor(wp, bits=4)
        bag.put_s4(f"{n}_proj_w", qp)
        s_proj = cal.scale(f"{n}_proj")
        bag.put_int32(f"{n}_proj_bias", q_bias(sd[f"blocks.{i}.proj.bias"], s_mul, swp))
        m, s = mult_shift(s_mul * swp / s_proj)
        bag.params[f"{n}_proj"] = dict(multiplier=m, shift=s)

        bag.params[f"{n}_residual"] = residual_params(s_proj, s_block_in, cal.scale(f"{n}_out"))

    # ---- downsamplers -----------------------------------------------------
    for di, spec in enumerate(cfg.downsamplers):
        n = spec.name
        s_in = _downsampler_input_scale(cfg, cal, di, s_a_in)
        w = sd[f"down.{di}.dw.weight"]
        q, sw = q_weight_per_channel(w, axis=0)
        bag.put_int8(f"{n}_dw_w", q[:, 0].transpose(1, 0))
        s_dw = cal.scale(f"{n}_dw")
        bag.put_int32(f"{n}_dw_bias", q_bias(sd[f"down.{di}.dw.bias"], s_in, sw))
        ms = [mult_shift(s_in * x / s_dw) for x in sw]
        bag.put_int32(f"{n}_dw_mult", [m for m, _ in ms])
        bag.put_int32(f"{n}_dw_shift", [s for _, s in ms])
        bag.weight_sums(f"{n}_dw_weight_sums", bag.tensors[f"{n}_dw_w"],
                        bag.tensors[f"{n}_dw_bias"], axis=0)

        wp = sd[f"down.{di}.pw.weight"]
        qp, swp = q_weight_per_tensor(wp, bits=4)
        bag.put_s4(f"{n}_pw_w", qp)
        s_pw = cal.scale(f"{n}_out")
        bag.put_int32(f"{n}_pw_bias", q_bias(sd[f"down.{di}.pw.bias"], s_dw, swp))
        m, s = mult_shift(s_dw * swp / s_pw)
        bag.params[f"{n}_pw"] = dict(multiplier=m, shift=s)
        bag.params[f"{n}_hswish"] = hswish_params(s_pw, s_pw)

    # ---- heads ------------------------------------------------------------
    s_head_in = cal.scale("head_in")
    wh = sd["head.weight"]
    qh, swh = q_weight_per_tensor(wh, bits=4)
    bag.put_s4("ctc_w", qh)
    s_out = cal.scale("head_out")
    bag.put_int32("ctc_bias", q_bias(sd["head.bias"], s_head_in, swh))
    m, s = mult_shift(s_head_in * swh / s_out)
    bag.params["ctc"] = dict(multiplier=m, shift=s)

    # The KWS model has no prosody head; emit a zeroed one so the generated
    # graph keeps the same shape as the dictation build.
    bag.put_s4("endpoint_w", np.zeros((cfg.endpoint_classes, cfg.d_out), dtype=np.int8))
    bag.put_int32("endpoint_bias", np.zeros(cfg.endpoint_classes, dtype=np.int32))
    bag.params["endpoint"] = dict(multiplier=1073741824, shift=-1)

    return bag, {"head_out_scale": s_out, "head_in_scale": s_head_in}


def _block_input_scale(cfg, cal, model, index, s_a_in):
    """A block's input is the previous block's output, or the stage entry."""
    names = [b.name for b in cfg.blocks]
    n = names[index]
    if index == 0:
        return s_a_in
    prev = names[index - 1]
    if n.startswith("b") and n != "bridge" and not prev.startswith("b"):
        return cal.scale("ds_ab_out")
    if n.startswith("c") and not prev.startswith("c"):
        return cal.scale("ds_bc_out")
    if n == "bridge":
        return cal.scale(f"{prev}_out")
    return cal.scale(f"{prev}_out")


def _downsampler_input_scale(cfg, cal, di, s_a_in):
    names = [b.name for b in cfg.blocks]
    if di == 0:
        last_a = [n for n in names if n.startswith("a")][-1]
        return cal.scale(f"{last_a}_out")
    last_b = [n for n in names if n[0] == "b" and n != "bridge"][-1]
    return cal.scale(f"{last_b}_out")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--checkpoint", default=os.path.join(CACHE, "student.pt"))
    ap.add_argument("--config", default="MicroZip-SVDF-KWS")
    ap.add_argument("--calib-batches", type=int, default=8)
    args = ap.parse_args()

    cfg = CONFIGS[args.config]
    device = "cpu"
    model = Student(cfg).to(device)
    ckpt = torch.load(args.checkpoint, map_location=device, weights_only=False)
    model.load_state_dict(ckpt["model"])
    model.eval()
    print(f"[quantize] loaded {args.checkpoint} (val {ckpt.get('val_acc', 0)*100:.2f}%)")

    feats = np.load(os.path.join(CACHE, "val_feats.npy"))
    cal = calibrate(model, feats, device, batches=args.calib_batches)
    print(f"[quantize] calibrated {len(cal.max_abs)} activation points")

    bag, info = build_bag(model, cal)
    print(f"[quantize] {len(bag.tensors)} tensors, {len(bag.params)} quant params")
    np.save(os.path.join(CACHE, "calibration.npy"), cal.max_abs, allow_pickle=True)
    return bag, info


if __name__ == "__main__":
    main()
