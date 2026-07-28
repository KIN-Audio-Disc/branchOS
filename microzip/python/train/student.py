"""PyTorch student: the MicroZip-SVDF architecture in float.

Every module here corresponds to exactly one generated tensor group in
`export/weights.py`, and every activation is one the deployed kernels
implement (Hard-Swish, hard sigmoid as affine+clamp, elementwise mul/add).
Nothing is used that `ns-cmsis-nn` cannot execute -- otherwise training
succeeds and export fails.

Shapes come from `model/config.py`, the same file the exporter and the C
headers read, so the student cannot drift from the device.
"""

import torch
import torch.nn as nn
import torch.nn.functional as F

from model.config import MEL_BINS, ModelConfig


def causal_pad(x, k):
    """Left-pad time so step t never sees t+1 -- the device is streaming."""
    return F.pad(x, (k - 1, 0))


class SVDF(nn.Module):
    """Rank-r SVDF over time.

    `weights_feature` projects d_model -> units*rank per frame; `weights_time`
    is a depthwise convolution of length `memory` over that projection, summed
    across rank. That is precisely what arm_svdf_s8 computes, so the float
    model and the int8 kernel describe the same function.
    """

    def __init__(self, d_model, units, rank, memory):
        super().__init__()
        self.units, self.rank, self.memory = units, rank, memory
        self.feature = nn.Linear(d_model, units * rank, bias=False)
        self.time = nn.Conv1d(units * rank, units * rank, memory,
                              groups=units * rank, bias=False)
        self.bias = nn.Parameter(torch.zeros(units))

    def forward(self, x):  # x: [B, T, d_model]
        u = self.feature(x).transpose(1, 2)          # [B, units*rank, T]
        y = self.time(causal_pad(u, self.memory))     # [B, units*rank, T]
        y = y.transpose(1, 2)                         # [B, T, units*rank]
        b, t, _ = y.shape
        y = y.view(b, t, self.units, self.rank).sum(-1)
        return y + self.bias


class Block(nn.Module):
    """§6.2 core block."""

    def __init__(self, spec):
        super().__init__()
        self.spec = spec
        d, u, k = spec.d_model, spec.units, spec.dw_kernel
        if k:
            self.dw = nn.Conv1d(d, d, k, groups=d)
        self.svdf = SVDF(d, u, spec.rank, spec.memory)
        self.gate = nn.Linear(d, u)
        self.proj = nn.Linear(u, d)

    def forward(self, x):  # [B, T, d]
        h = x
        if self.spec.dw_kernel:
            h = self.dw(causal_pad(x.transpose(1, 2), self.spec.dw_kernel)).transpose(1, 2)
            h = F.hardswish(h)
        u = self.svdf(h)
        # Hard sigmoid: the device implements this as arm_relu_generic_s8, a
        # fused affine + clamp, so use the matching float form.
        g = torch.clamp(self.gate(h) * 0.25 + 0.5, 0.0, 1.0)
        y = self.proj(u * g)
        return y + x  # residual at identical scale (§9.3)


class Downsampler(nn.Module):
    """Causal dw Conv1D k5 stride 2 -> pointwise -> Hard-Swish (§6.4)."""

    def __init__(self, spec):
        super().__init__()
        self.spec = spec
        self.dw = nn.Conv1d(spec.in_ch, spec.in_ch, spec.kernel, stride=2, groups=spec.in_ch)
        self.pw = nn.Linear(spec.in_ch, spec.out_ch)

    def forward(self, x):
        h = self.dw(causal_pad(x.transpose(1, 2), self.spec.kernel)).transpose(1, 2)
        return F.hardswish(self.pw(h))


class Stem(nn.Module):
    """§6.3: Conv2D 5x5 s(2,2) -> DepthwiseConv2D 5x3 s(2,1) -> FC."""

    def __init__(self, spec):
        super().__init__()
        self.spec = spec
        ch = spec.s0_out_ch
        self.s0 = nn.Conv2d(1, ch, spec.s0_kernel, stride=(2, 2), padding=(2, 0))
        self.s1 = nn.Conv2d(ch, ch, spec.s1_kernel, stride=(2, 1), padding=(2, 0), groups=ch)
        self.s2 = nn.Linear(spec.s2_in, spec.d_out)

    def forward(self, feats):  # [B, T, MEL_BINS]
        x = feats.transpose(1, 2).unsqueeze(1)        # [B, 1, freq, T]
        x = self.s0(F.pad(x, (self.spec.s0_kernel[1] - 1, 0)))
        x = self.s1(F.pad(x, (self.spec.s1_kernel[1] - 1, 0)))
        b, c, f, t = x.shape                          # [B, ch, 16, T/2]
        x = x.permute(0, 3, 2, 1).reshape(b, t, f * c)
        return self.s2(x)


class Student(nn.Module):
    def __init__(self, cfg: ModelConfig):
        super().__init__()
        self.cfg = cfg
        self.stem = Stem(cfg.stem)
        self.blocks = nn.ModuleList([Block(b) for b in cfg.blocks])
        self.down = nn.ModuleList([Downsampler(d) for d in cfg.downsamplers])
        self.head = nn.Linear(cfg.d_out, cfg.vocab_size)

        names = [b.name for b in cfg.blocks]
        self.stage_a = [i for i, n in enumerate(names) if n.startswith("a")]
        self.stage_b = [i for i, n in enumerate(names) if n[0] == "b" and n != "bridge"]
        self.stage_c = [i for i, n in enumerate(names) if n.startswith("c")]
        self.bridge = [i for i, n in enumerate(names) if n == "bridge"]

    def encode(self, feats):
        """[B, T, MEL_BINS] int8-scaled features -> [B, T/8, d_out]."""
        x = self.stem(feats)
        for i in self.stage_a:
            x = self.blocks[i](x)
        x = self.down[0](x)
        for i in self.stage_b:
            x = self.blocks[i](x)
        x = self.down[1](x)
        for i in self.stage_c:
            x = self.blocks[i](x)
        for i in self.bridge:
            x = self.blocks[i](x)
        return x

    def forward(self, feats):
        """Per-step logits. Clip-level training pools over time; the device
        argmaxes per 12.5 Hz step and smooths."""
        return self.head(self.encode(feats))

    def clip_logits(self, feats):
        return self.forward(feats).mean(dim=1)


def build(cfg, device="cpu"):
    model = Student(cfg).to(device)
    n = sum(p.numel() for p in model.parameters())
    return model, n
