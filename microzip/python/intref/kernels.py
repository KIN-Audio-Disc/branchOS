"""NumPy integer reference for the ns-cmsis-nn kernels we call (§1 rule 5).

Each function here reproduces the *exact* arithmetic of the corresponding
`arm_*` kernel, including requantization rounding, so the C build can be
checked layer by layer. Semantics were read from
`modules/ns-cmsis-nn/Source/**`, not from memory.

Everything is int64 internally and clamped explicitly; nothing relies on
NumPy's overflow behaviour.
"""

import numpy as np

INT8_MIN, INT8_MAX = -128, 127
INT16_MIN, INT16_MAX = -32768, 32767


# ------------------------------------------------------------ requantize ----


def sat_doubling_high_mul(a, b):
    """arm_nn_doubling_high_mult_no_sat / SQRDMULH."""
    a = np.asarray(a, dtype=np.int64)
    b = np.int64(b)
    result = (a * b + (1 << 30)) >> 31
    # The saturating case only occurs for a == b == INT32_MIN, which our
    # exporter never emits; assert rather than silently differ.
    assert np.all(result <= 0x7FFFFFFF) and np.all(result >= -0x80000000)
    return result


def divide_by_power_of_two(dividend, exponent):
    """arm_nn_divide_by_power_of_two (the non-assembly path).

    Note the two details that a from-memory implementation gets wrong: the
    threshold is `remainder_mask >> 1`, not `1 << (exponent-1)`, and the
    negative-number correction keys off the *result*, not the dividend.
    """
    dividend = np.asarray(dividend, dtype=np.int64)
    if exponent == 0:
        return dividend
    remainder_mask = (1 << exponent) - 1
    remainder = dividend & remainder_mask
    result = dividend >> exponent
    threshold = (remainder_mask >> 1) + (result < 0).astype(np.int64)
    return result + (remainder > threshold).astype(np.int64)


def nonneg_divide_by_pot(dividend, exponent):
    """arm_nn_nonneg_divide_by_pot_s32: round to nearest, ties up."""
    dividend = np.asarray(dividend, dtype=np.int64)
    if exponent == 0:
        return dividend
    return (dividend + (1 << (exponent - 1))) >> exponent


def requantize(val, multiplier, shift):
    """arm_nn_requantize(val, multiplier, shift)."""
    left = max(shift, 0)
    right = max(-shift, 0)
    return divide_by_power_of_two(
        sat_doubling_high_mul(np.asarray(val, dtype=np.int64) * (1 << left), multiplier),
        right,
    )


def clamp(x, lo, hi):
    return np.clip(x, lo, hi)


# ------------------------------------------------------------------ SVDF ----


def svdf_s8(
    inp,
    state,
    w_feature,
    w_time,
    bias,
    rank,
    in_offset,
    out_offset,
    in_mult,
    in_shift,
    out_mult,
    out_shift,
    in_act=None,
    out_act=(INT8_MIN, INT8_MAX),
    state_dtype=np.int8,
):
    """arm_svdf_s8 / arm_svdf_state_s16_s8, batch 1.

    `state` is modified in place and has layout [feature_batches * memory],
    time innermost -- matching the kernel's single flat left-shift.
    `w_feature` is [feature_batches, input_size], `w_time` [feature_batches,
    memory].
    """
    feature_batches, input_size = w_feature.shape
    memory = w_time.shape[1]
    unit_count = feature_batches // rank
    state_min, state_max = (
        (INT16_MIN, INT16_MAX) if state_dtype == np.int16 else (INT8_MIN, INT8_MAX)
    )
    # `input_activation` bounds the value written into the state, so it
    # defaults to the state's own range -- the executor sets exactly this.
    # Defaulting it to the int8 range instead clips an int16 state to +/-127
    # while the output multiplier still assumes a full int16 swing, which
    # collapses the block's output by more than an order of magnitude.
    if in_act is None:
        in_act = (state_min, state_max)
    in_act = (max(in_act[0], state_min), min(in_act[1], state_max))

    # Left-shift the whole state buffer by one element (kernel does a single
    # memmove over feature_batches*memory - 1 elements).
    flat = state.reshape(-1)
    flat[:-1] = flat[1:]

    # weights_feature * input, requantized into the newest state slot.
    acc = (
        w_feature.astype(np.int64) @ (inp.astype(np.int64) + in_offset)
    )  # [feature_batches]
    newest = clamp(requantize(acc, in_mult, in_shift), in_act[0], in_act[1])
    view = flat.reshape(feature_batches, memory)
    view[:, memory - 1] = newest

    # weights_time * state, then rank reduction and bias.
    prod = (view.astype(np.int64) * w_time.astype(np.int64)).sum(axis=1)
    summed = prod.reshape(unit_count, rank).sum(axis=1) + bias.astype(np.int64)

    out = requantize(summed, out_mult, out_shift) + out_offset
    return clamp(out, out_act[0], out_act[1]).astype(np.int8)


# ------------------------------------------------------- fully connected ----


def unpack_s4(packed, out_features, in_features):
    """int4 weights: two signed nibbles per byte, low nibble first (§4.3)."""
    b = np.asarray(packed, dtype=np.uint8)
    lo = (b & 0x0F).astype(np.int8)
    hi = (b >> 4).astype(np.int8)
    lo = np.where(lo > 7, lo - 16, lo)
    hi = np.where(hi > 7, hi - 16, hi)
    w = np.empty(b.size * 2, dtype=np.int8)
    w[0::2] = lo
    w[1::2] = hi
    return w[: out_features * in_features].reshape(out_features, in_features)


def pack_s4(w):
    """Inverse of unpack_s4. `w` values must lie in [-8, 7]."""
    w = np.asarray(w, dtype=np.int64).reshape(-1)
    assert w.min() >= -8 and w.max() <= 7
    n = w.size
    if n % 2:
        w = np.concatenate([w, [0]])
    nib = (w & 0x0F).astype(np.uint8)
    return (nib[0::2] | (nib[1::2] << 4)).astype(np.uint8)


def fully_connected(
    inp, w, bias, in_offset, out_offset, mult, shift, act=(INT8_MIN, INT8_MAX)
):
    """arm_fully_connected_s4 / _s8, per-tensor quantization, batch 1."""
    acc = w.astype(np.int64) @ (inp.astype(np.int64) + in_offset)
    if bias is not None:
        acc = acc + bias.astype(np.int64)
    out = requantize(acc, mult, shift) + out_offset
    return clamp(out, act[0], act[1]).astype(np.int8)


# ------------------------------------------------------------ convolution ----


def depthwise_conv1d_causal(
    hist, w, bias, in_offset, out_offset, mult, shift, act=(INT8_MIN, INT8_MAX)
):
    """arm_depthwise_conv_wrapper_s8 with input [1,1,k,C] -> output [1,1,1,C].

    `hist` is [k, C] (oldest first), `w` is [k, C], per-channel mult/shift.
    """
    acc = ((hist.astype(np.int64) + in_offset) * w.astype(np.int64)).sum(axis=0)
    if bias is not None:
        acc = acc + bias.astype(np.int64)
    out = np.array(
        [requantize(acc[c], int(mult[c]), int(shift[c])) for c in range(acc.size)],
        dtype=np.int64,
    )
    return clamp(out + out_offset, act[0], act[1]).astype(np.int8)


def conv2d_s8(
    inp, w, bias, in_offset, out_offset, mult, shift, stride, pad, act=(INT8_MIN, INT8_MAX)
):
    """arm_convolve_wrapper_s8, NHWC, per-channel quantization.

    inp [H, W, Cin], w [Cout, KH, KW, Cin], stride/pad (h, w).
    """
    kh, kw, cin = w.shape[1], w.shape[2], w.shape[3]
    h, wd = inp.shape[0], inp.shape[1]
    oh = (h + pad[0] * 2 - kh) // stride[0] + 1
    ow = (wd + pad[1] * 2 - kw) // stride[1] + 1
    padded = np.full((h + 2 * pad[0], wd + 2 * pad[1], cin), -in_offset, dtype=np.int64)
    padded[pad[0] : pad[0] + h, pad[1] : pad[1] + wd] = inp
    out = np.empty((oh, ow, w.shape[0]), dtype=np.int8)
    for i in range(oh):
        for j in range(ow):
            patch = padded[
                i * stride[0] : i * stride[0] + kh, j * stride[1] : j * stride[1] + kw
            ]
            acc = ((patch + in_offset) * w.astype(np.int64)).sum(axis=(1, 2, 3))
            if bias is not None:
                acc = acc + bias.astype(np.int64)
            vals = np.array(
                [requantize(acc[c], int(mult[c]), int(shift[c])) for c in range(acc.size)]
            )
            out[i, j] = clamp(vals + out_offset, act[0], act[1])
    return out


def depthwise_conv2d_s8(
    inp, w, bias, in_offset, out_offset, mult, shift, stride, pad, act=(INT8_MIN, INT8_MAX)
):
    """arm_depthwise_conv_wrapper_s8, NHWC, depth multiplier 1. w [KH, KW, C]."""
    kh, kw, c = w.shape
    h, wd = inp.shape[0], inp.shape[1]
    oh = (h + pad[0] * 2 - kh) // stride[0] + 1
    ow = (wd + pad[1] * 2 - kw) // stride[1] + 1
    padded = np.full((h + 2 * pad[0], wd + 2 * pad[1], c), -in_offset, dtype=np.int64)
    padded[pad[0] : pad[0] + h, pad[1] : pad[1] + wd] = inp
    out = np.empty((oh, ow, c), dtype=np.int8)
    for i in range(oh):
        for j in range(ow):
            patch = padded[
                i * stride[0] : i * stride[0] + kh, j * stride[1] : j * stride[1] + kw
            ]
            acc = ((patch + in_offset) * w.astype(np.int64)).sum(axis=(0, 1))
            if bias is not None:
                acc = acc + bias.astype(np.int64)
            vals = np.array(
                [requantize(acc[k], int(mult[k]), int(shift[k])) for k in range(c)]
            )
            out[i, j] = clamp(vals + out_offset, act[0], act[1])
    return out


# ------------------------------------------------ activations, elementwise ----


def hard_swish_s8(inp, in_offset, out_offset, mult, shift, relu_q3, relu_q6, prescale):
    """arm_hard_swish_precise_s8: y = x * clamp(x+3, 0, 6) / 6.

    Two things the header does not spell out and the kernel source does:
    the zero point is *subtracted* from the input, and `prescale` is a shift
    count applied to the clamped term, not a multiplier.
    """
    x = inp.astype(np.int64) - in_offset
    xr = clamp(x + relu_q3, 0, relu_q6)
    xr = nonneg_divide_by_pot(xr, prescale)
    out = requantize(x * xr, mult, shift) + out_offset
    return clamp(out, INT8_MIN, INT8_MAX).astype(np.int8)


def relu_generic_s8(inp, in_offset, out_offset, mult, shift, act_min, act_max):
    """arm_relu_generic_s8 -- also our fused affine+clamp hard sigmoid (§4.4)."""
    x = inp.astype(np.int64) + in_offset
    out = requantize(x, mult, shift) + out_offset
    return clamp(out, act_min, act_max).astype(np.int8)


def elementwise_mul_s8(a, b, a_off, b_off, out_off, mult, shift):
    """arm_elementwise_mul_s8."""
    prod = (a.astype(np.int64) + a_off) * (b.astype(np.int64) + b_off)
    out = requantize(prod, mult, shift) + out_off
    return clamp(out, INT8_MIN, INT8_MAX).astype(np.int8)


def elementwise_add_s8(
    a, b, a_off, a_mult, a_shift, b_off, b_mult, b_shift, left_shift, out_off, out_mult, out_shift
):
    """arm_elementwise_add_s8."""
    a_s = (a.astype(np.int64) + a_off) * (1 << left_shift)
    b_s = (b.astype(np.int64) + b_off) * (1 << left_shift)
    acc = requantize(a_s, a_mult, a_shift) + requantize(b_s, b_mult, b_shift)
    out = requantize(acc, out_mult, out_shift) + out_off
    return clamp(out, INT8_MIN, INT8_MAX).astype(np.int8)


def argmax_s8(x):
    """arm_argmax_s8."""
    return int(np.argmax(x))


# ------------------------------------------------------- quantization util ----


def quantize_multiplier(real_multiplier):
    """tflite QuantizeMultiplier -> (int32 multiplier, shift).

    The exporter uses this for every scale; the C side only ever sees the
    integer pair, so no runtime division is required (§9.3).
    """
    if real_multiplier == 0.0:
        return 0, 0
    shift = 0
    while real_multiplier < 0.5:
        real_multiplier *= 2.0
        shift -= 1
    while real_multiplier >= 1.0:
        real_multiplier /= 2.0
        shift += 1
    q = int(round(real_multiplier * (1 << 31)))
    if q == (1 << 31):
        q //= 2
        shift += 1
    assert q <= 0x7FFFFFFF
    return q, shift
