"""Streaming integer reference for the whole encoder (§6, §8.3).

This is the authority the C executor must match layer by layer. It is written
in exactly the order `src/executor/executor.c` runs, one call per `arm_*`
kernel, so a divergence localizes immediately.

Schedule (§8.3): features arrive at 100 Hz; the stem halves to 50 Hz; each
downsampler halves again to 25 Hz then 12.5 Hz; Stage C, the bridge and both
heads run at 12.5 Hz.
"""

import numpy as np

from intref import kernels as K
from model.config import MEL_BINS, ModelConfig


def _stage_key(name):
    return "bridge" if name == "bridge" else name[0]


class Ring:
    """Fixed-size history of int8 vectors, oldest first. No allocation after init."""

    def __init__(self, depth, width):
        self.buf = np.zeros((depth, width), dtype=np.int8)
        self.depth = depth

    def push(self, v):
        self.buf[:-1] = self.buf[1:]
        self.buf[-1] = v
        return self.buf


class BlockState:
    def __init__(self, block):
        self.svdf = np.zeros(
            block.units * block.rank * block.memory,
            dtype=np.int16 if block.state_dtype == "int16" else np.int8,
        )
        self.hist = Ring(block.dw_kernel, block.d_model) if block.dw_kernel else None


class ReferenceModel:
    def __init__(self, cfg: ModelConfig, bag):
        self.cfg = cfg
        # Stage membership by explicit match -- "bridge" also starts with 'b'.
        self.stage = {k: [b for b in cfg.blocks if _stage_key(b.name) == k]
                      for k in ("a", "b", "c", "bridge")}
        self.w = bag.tensors
        self.u = bag.unpacked
        self.p = bag.params
        self.reset()

    # ------------------------------------------------------------- state --

    def reset(self):
        cfg, st = self.cfg, self.cfg.stem
        self.feat_hist = Ring(st.s0_kernel[1] + 2, MEL_BINS)  # time history for S0
        self.s0_hist = Ring(st.s1_kernel[1], 32 * st.s0_out_ch)  # 3 steps for S1
        self.frame_idx = 0
        self.blocks = {b.name: BlockState(b) for b in cfg.blocks}
        self.ds_hist = {d.name: Ring(d.kernel, d.in_ch) for d in cfg.downsamplers}
        self.ds_phase = {d.name: 0 for d in cfg.downsamplers}

    # ------------------------------------------------------------- pieces --

    def _dw1d(self, prefix, hist, act=(-128, 127)):
        return K.depthwise_conv1d_causal(
            hist,
            self.w[f"{prefix}_w"],
            self.w[f"{prefix}_bias"],
            0,
            0,
            self.w[f"{prefix}_mult"],
            self.w[f"{prefix}_shift"],
            act,
        )

    def _fc_s4(self, prefix, x):
        p = self.p[prefix]
        return K.fully_connected(
            x, self.u[f"{prefix}_w"], self.w[f"{prefix}_bias"], 0, 0,
            p["multiplier"], p["shift"],
        )

    def _hswish(self, prefix, x):
        p = self.p[prefix]
        return K.hard_swish_s8(
            x, 0, 0, p["multiplier"], p["shift"], p["relu_q3"], p["relu_q6"], p["prescale"]
        )

    def _block(self, block, x):
        """§6.2 core block. Returns the block output at the same scale as `x`."""
        s = self.blocks[block.name]
        h = x
        if block.dw_kernel:
            h = self._hswish(f"{block.name}_hswish", self._dw1d(f"{block.name}_dw", s.hist.push(x)))

        pin = self.p[f"{block.name}_svdf_in"]
        pout = self.p[f"{block.name}_svdf_out"]
        u = K.svdf_s8(
            h,
            s.svdf,
            self.w[f"{block.name}_svdf_feature_w"],
            self.w[f"{block.name}_svdf_time_w"],
            self.w[f"{block.name}_svdf_bias"],
            block.rank,
            0,
            0,
            pin["multiplier"],
            pin["shift"],
            pout["multiplier"],
            pout["shift"],
            state_dtype=s.svdf.dtype.type,
        )

        g = self._fc_s4(f"{block.name}_gate", h)
        hp = self.p[f"{block.name}_hsigmoid"]
        g = K.relu_generic_s8(
            g, 0, hp["output_offset"], hp["multiplier"], hp["shift"], hp["act_min"], hp["act_max"]
        )
        mp = self.p[f"{block.name}_gate_mul"]
        u = K.elementwise_mul_s8(u, g, 0, 0, 0, mp["multiplier"], mp["shift"])

        y = self._fc_s4(f"{block.name}_proj", u)
        r = self.p[f"{block.name}_residual"]
        return K.elementwise_add_s8(
            y, x, 0, r["in1_multiplier"], r["in1_shift"], 0, r["in2_multiplier"],
            r["in2_shift"], r["left_shift"], 0, r["out_multiplier"], r["out_shift"],
        )

    def _downsample(self, ds, x):
        """Causal dw k5 s2 -> pointwise s4 -> Hard-Swish. Returns None on odd phase."""
        hist = self.ds_hist[ds.name].push(x)
        self.ds_phase[ds.name] ^= 1
        if self.ds_phase[ds.name] == 0:
            return None  # stride 2: emit on every second input
        h = self._dw1d(f"{ds.name}_dw", hist)
        return self._hswish(f"{ds.name}_hswish", self._fc_s4(f"{ds.name}_pw", h))

    def _stem(self, feats):
        """§6.3, one 50 Hz output from a 5-frame feature history."""
        st = self.cfg.stem
        # S0: Conv2D 5x5, stride (freq 2, time 2), SAME in frequency and
        # VALID in time. The history is exactly the 5 frames the kernel needs,
        # so a single output column falls out and every tap lands on a real
        # frame. Padding time as well would put two zeros under the newest
        # column and throw away the two oldest taps -- the kernel would train
        # on five frames of context and run on three.
        x = feats.T[:, :, None]  # [freq=64, time=5, 1]
        s0 = K.conv2d_s8(
            x,
            self.w["stem_s0_w"],
            self.w["stem_s0_bias"],
            0, 0,
            self.w["stem_s0_mult"], self.w["stem_s0_shift"],
            stride=(2, 2), pad=(2, 0),
        )  # [32, 1, 32]
        s0 = s0[:, 0, :]  # -> [32 freq, 32 ch]
        flat = self.s0_hist.push(s0.reshape(-1))  # 3 time steps
        # S1: DepthwiseConv2D 5x3, stride (freq 2, time 1).
        s1_in = flat.reshape(self.s0_hist.depth, 32, self.cfg.stem.s0_out_ch).transpose(1, 0, 2)
        s1 = K.depthwise_conv2d_s8(
            s1_in,
            self.w["stem_s1_w"],
            self.w["stem_s1_bias"],
            0, 0,
            self.w["stem_s1_mult"], self.w["stem_s1_shift"],
            stride=(2, 1), pad=(2, 0),
        )  # [16, 1, 32]
        # S2: FC over flattened freq x ch -> d_model.
        return self._fc_s4("stem_s2", s1.reshape(-1)[: st.s2_in])

    # -------------------------------------------------------------- public --

    def step(self, feature_frame):
        """Consume one 100 Hz feature frame. Returns None, or a dict with
        `logits` and `endpoint` on the 12.5 Hz grid."""
        cfg = self.cfg
        hist = self.feat_hist.push(feature_frame)
        self.frame_idx += 1
        # Emit when the newest frame sits on an even index, so the 50 Hz grid
        # is 0, 2, 4, ... -- the phase the strided training graph produces.
        if self.frame_idx % 2 == 0:
            return None  # stem stride 2 in time -> 50 Hz

        x = self._stem(hist[-5:])

        for b in self.stage["a"]:
            x = self._block(b, x)
        x = self._downsample(cfg.downsamplers[0], x)
        if x is None:
            return None  # 25 Hz gate

        for b in self.stage["b"]:
            x = self._block(b, x)
        x = self._downsample(cfg.downsamplers[1], x)
        if x is None:
            return None  # 12.5 Hz gate

        for b in self.stage["c"]:
            x = self._block(b, x)
        x = self._block(self.stage["bridge"][0], x)

        return {
            "encoder": x,
            "logits": self._fc_s4("ctc", x),
            "endpoint": self._fc_s4("endpoint", x),
        }

    def run(self, features):
        """features [T, MEL_BINS] int8 -> list of 12.5 Hz outputs."""
        out = []
        for t in range(features.shape[0]):
            r = self.step(features[t])
            if r is not None:
                out.append(r)
        return out
