"""Deterministic weight and quantization-parameter generation.

Until training exists (§9), the system needs *some* weights in order to
validate the frontend, executor, scheduler, decoder, memory accounting and
bit-exactness harness. These are generated from a fixed seed, so the Python
reference and the C build see byte-identical tensors.

Scales are derived analytically from each tensor's fan-in and standard
deviation rather than calibrated on audio -- with untrained weights there is
nothing meaningful to calibrate against. The derivation lives in one place
(`derive_multiplier`) so swapping in QAT-calibrated scales later is a
single-function change.

All activations are symmetric with zero point 0 (§9.3), so every `*_offset`
below is 0 and residual branches share scale exactly.
"""

import numpy as np

from intref.kernels import pack_s4, quantize_multiplier
from model.config import ModelConfig

SEED = 0x4D5A5644  # "MZVD"
ACT_STD = 40.0  # assumed int8 activation spread, used for scale derivation
TARGET_STD = 48.0  # desired post-requantize spread, leaves headroom to +/-127


def derive_multiplier(fan_in, w_std, x_std=ACT_STD, target=TARGET_STD):
    """Pick (multiplier, shift) so an accumulator of `fan_in` int8 products
    lands near `target` standard deviations of int8 range."""
    acc_std = max(np.sqrt(fan_in) * max(w_std, 1e-6) * x_std, 1e-6)
    return quantize_multiplier(float(target / acc_std))


class WeightBag:
    """Named tensors plus the scalar quant params that go with them."""

    def __init__(self, seed=SEED):
        self.rng = np.random.default_rng(seed)
        self.tensors = {}  # name -> np.ndarray (already in storage dtype)
        self.params = {}  # name -> dict of ints
        self.unpacked = {}  # name -> logical int8 view of packed s4 tensors

    # ---- generators -------------------------------------------------------

    def int8(self, name, shape, lo=-40, hi=40):
        w = self.rng.integers(lo, hi + 1, size=shape).astype(np.int8)
        self.tensors[name] = w
        return w

    def int16(self, name, shape, lo=-2000, hi=2000):
        w = self.rng.integers(lo, hi + 1, size=shape).astype(np.int16)
        self.tensors[name] = w
        return w

    def s4(self, name, shape):
        """Packed int4: returns the logical [-7,7] view; stores the packed bytes."""
        w = self.rng.integers(-7, 8, size=shape).astype(np.int8)
        self.tensors[name] = pack_s4(w).view(np.int8)
        self.unpacked[name] = w
        return w

    def bias(self, name, n, scale=64):
        b = self.rng.integers(-scale, scale + 1, size=n).astype(np.int32)
        self.tensors[name] = b
        return b

    def per_channel(self, name, fan_in, w_std, channels):
        """Per-output-channel multiplier/shift pair arrays (§9.3)."""
        m, s = derive_multiplier(fan_in, w_std)
        mult = np.full(channels, m, dtype=np.int32)
        shift = np.full(channels, s, dtype=np.int32)
        self.tensors[name + "_mult"] = mult
        self.tensors[name + "_shift"] = shift
        return mult, shift

    def per_tensor(self, name, fan_in, w_std, **extra):
        m, s = derive_multiplier(fan_in, w_std)
        self.params[name] = dict(multiplier=int(m), shift=int(s), **extra)
        return m, s

    def weight_sums(self, name, w, bias, axis, input_offset=0):
        """The per-channel int32 buffer the Helium conv kernels add *instead
        of* the bias (§4.1) -- NVM, not runtime.

        Under `ARM_MATH_MVEI`, `arm_convolve_s8` and `arm_depthwise_conv_s8_opt`
        do `(void)bias` and add `weight_sum_ctx->buf` to the accumulator; the
        plain-C and DSP paths do the exact opposite. The two agree only when
        the buffer holds `bias + input_offset * sum(w)`, which is what the
        vendored `arm_convolve_weight_sum()` and
        `arm_depthwise_convolve_weight_sum()` compute. A bare `sum(w)` here
        compiles, passes every host test (they build the C path) and drops the
        bias out of every convolution on target.
        """
        s = np.asarray(w).astype(np.int32).sum(axis=axis)
        buf = (np.asarray(bias, dtype=np.int32) + input_offset * s).astype(np.int32)
        self.tensors[name] = buf
        return buf

    def kernel_sums(self, name, w, input_offset=0):
        """`arm_svdf_s8`'s `ctx->buf`: the feature matmul's kernel sums.

        The same divergence one level down. `arm_svdf_s8` hands `ctx->buf` to
        `arm_nn_vec_mat_mult_t_s8` as `kernel_sum` with `bias = NULL`; the
        Helium path adds it per output row, the C path ignores it. With
        symmetric activations (§9.3) every entry is zero -- but it must be a
        real zeroed buffer in NVM, not the shared scratch arena, which by then
        holds the depthwise im2col of the same step.
        """
        s = np.asarray(w).astype(np.int32).sum(axis=1)
        buf = (input_offset * s).astype(np.int32)
        self.tensors[name] = buf
        return buf


def build(cfg: ModelConfig) -> WeightBag:
    bag = WeightBag()
    st = cfg.stem

    # ---- stem (§6.3) ------------------------------------------------------
    s0 = bag.int8("stem_s0_w", (st.s0_out_ch, st.s0_kernel[0], st.s0_kernel[1], 1))
    s0_bias = bag.bias("stem_s0_bias", st.s0_out_ch)
    bag.per_channel("stem_s0", st.s0_kernel[0] * st.s0_kernel[1], s0.std(), st.s0_out_ch)
    bag.weight_sums("stem_s0_weight_sums", s0, s0_bias, axis=(1, 2, 3))

    s1 = bag.int8("stem_s1_w", (st.s1_kernel[0], st.s1_kernel[1], st.s0_out_ch))
    s1_bias = bag.bias("stem_s1_bias", st.s0_out_ch)
    bag.per_channel("stem_s1", st.s1_kernel[0] * st.s1_kernel[1], s1.std(), st.s0_out_ch)
    bag.weight_sums("stem_s1_weight_sums", s1, s1_bias, axis=(0, 1))

    s2 = bag.s4("stem_s2_w", (st.d_out, st.s2_in))
    bag.bias("stem_s2_bias", st.d_out)
    bag.per_tensor("stem_s2", st.s2_in, s2.std())

    # ---- blocks (§6.2) ----------------------------------------------------
    for b in cfg.blocks:
        p = b.name
        if b.dw_kernel:
            dw = bag.int8(f"{p}_dw_w", (b.dw_kernel, b.d_model))
            dw_bias = bag.bias(f"{p}_dw_bias", b.d_model)
            bag.per_channel(f"{p}_dw", b.dw_kernel, dw.std(), b.d_model)
            bag.weight_sums(f"{p}_dw_weight_sums", dw, dw_bias, axis=0)
            # Hard-Swish immediately after the depthwise (§6.2).
            bag.params[f"{p}_hswish"] = _hard_swish_params()

        feat = bag.int8(f"{p}_svdf_feature_w", (b.units * b.rank, b.d_model))
        if b.state_dtype == "int8":
            # arm_svdf_state_s16_s8 has no kernel-sum context; only the int8
            # state variant needs one.
            bag.kernel_sums(f"{p}_svdf_kernel_sums", feat)
        if b.state_dtype == "int16":
            time = bag.int16(f"{p}_svdf_time_w", (b.units * b.rank, b.memory))
        else:
            time = bag.int8(f"{p}_svdf_time_w", (b.units * b.rank, b.memory))
        bag.bias(f"{p}_svdf_bias", b.units)
        # Input path: d_model-wide dot products into the state.
        bag.per_tensor(f"{p}_svdf_in", b.d_model, feat.std())
        # Output path: memory-wide dot products, summed over rank.
        state_std = 48.0 if b.state_dtype == "int8" else 12000.0
        m, s = quantize_multiplier(
            float(TARGET_STD / max(np.sqrt(b.memory * b.rank) * time.std() * state_std, 1e-6))
        )
        bag.params[f"{p}_svdf_out"] = dict(multiplier=int(m), shift=int(s))

        gate = bag.s4(f"{p}_gate_w", (b.units, b.d_model))
        bag.bias(f"{p}_gate_bias", b.units)
        bag.per_tensor(f"{p}_gate", b.d_model, gate.std())
        # Hard sigmoid as fused affine + clamp (§4.4): y = x/4 + 64, clamped.
        bag.params[f"{p}_hsigmoid"] = dict(
            multiplier=int(quantize_multiplier(0.25)[0]),
            shift=int(quantize_multiplier(0.25)[1]),
            output_offset=64,
            act_min=0,
            act_max=127,
        )
        # Gate multiply back to the block's activation scale.
        bag.params[f"{p}_gate_mul"] = dict(
            multiplier=int(quantize_multiplier(1.0 / 128.0)[0]),
            shift=int(quantize_multiplier(1.0 / 128.0)[1]),
        )

        out = bag.s4(f"{p}_proj_w", (b.d_model, b.units))
        bag.bias(f"{p}_proj_bias", b.d_model)
        bag.per_tensor(f"{p}_proj", b.units, out.std())
        # Residual add: both branches share scale and zero point exactly (§9.3).
        bag.params[f"{p}_residual"] = _residual_params()

    # ---- downsamplers (§6.4) ---------------------------------------------
    for d in cfg.downsamplers:
        dw = bag.int8(f"{d.name}_dw_w", (d.kernel, d.in_ch))
        dw_bias = bag.bias(f"{d.name}_dw_bias", d.in_ch)
        bag.per_channel(f"{d.name}_dw", d.kernel, dw.std(), d.in_ch)
        bag.weight_sums(f"{d.name}_dw_weight_sums", dw, dw_bias, axis=0)
        pw = bag.s4(f"{d.name}_pw_w", (d.out_ch, d.in_ch))
        bag.bias(f"{d.name}_pw_bias", d.out_ch)
        bag.per_tensor(f"{d.name}_pw", d.in_ch, pw.std())
        bag.params[f"{d.name}_hswish"] = _hard_swish_params()

    # ---- heads (§7.2, §7.4) ----------------------------------------------
    ctc = bag.s4("ctc_w", (cfg.vocab_size, cfg.d_out))
    bag.bias("ctc_bias", cfg.vocab_size)
    bag.per_tensor("ctc", cfg.d_out, ctc.std())

    ep = bag.s4("endpoint_w", (cfg.endpoint_classes, cfg.d_out))
    bag.bias("endpoint_bias", cfg.endpoint_classes)
    bag.per_tensor("endpoint", cfg.d_out, ep.std())

    return bag


def _hard_swish_params():
    """arm_hard_swish_precise_s8 parameters for y = x*clamp(x+3,0,6)/6 (§4.4).

    `prescale` is a right-shift count applied to the clamped term (see the
    kernel source, not the header). relu_q3/relu_q6 are +3 and 6 expressed in
    the input's own quantization scale.
    """
    m, s = quantize_multiplier(1.0 / 24.0)
    return dict(
        multiplier=int(m),
        shift=int(s),
        relu_q3=48,
        relu_q6=96,
        prescale=2,
    )


def _residual_params():
    """arm_elementwise_add_s8 with both branches at identical scale."""
    m, s = quantize_multiplier(0.5)
    unit_m, unit_s = quantize_multiplier(0.5)
    return dict(
        left_shift=15,
        in1_multiplier=int(unit_m),
        in1_shift=int(unit_s),
        in2_multiplier=int(unit_m),
        in2_shift=int(unit_s),
        out_multiplier=int(m),
        out_shift=int(s) - 15,
    )
