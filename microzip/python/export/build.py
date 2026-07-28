"""Export driver (§10).

    python -m export.build [--config MicroZip-SVDF-600K]

Emits into ../src/model, ../src/frontend, ../src/decoder, ../test_vectors and
../reports. Everything downstream of this file is generated; nothing generated
is hand-edited.
"""

import argparse
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from export import emit  # noqa: E402
from export.weights import build as build_weights  # noqa: E402
from intref import kernels as K  # noqa: E402
from intref import frontend as FE  # noqa: E402
from intref.model import ReferenceModel  # noqa: E402
from model.config import CONFIGS, MEL_BINS, ModelConfig  # noqa: E402
from tokenizer.build import build_tokenizer  # noqa: E402

PY = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # microzip/python
ROOT = os.path.dirname(PY)  # microzip/
SRC = os.path.join(ROOT, "src")
REPORTS = os.path.join(ROOT, "reports")
VECTORS = os.path.join(ROOT, "test_vectors")


def _w(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)
    return len(text)


# ------------------------------------------------------------- weights -----


def emit_weights(cfg, bag):
    c = [emit.HEADER, '#include "model_weights.h"\n\n']
    h = [emit.HEADER, "#pragma once\n#include <stdalign.h>\n#include <stdint.h>\n\n"]
    for name, arr in bag.tensors.items():
        c.append(emit.array_def(name, arr))
        h.append(emit.array_decl(name, arr))
    # Persistent state buffers (§8.2). Not const; placed in DTCM by the linker.
    h.append("\n/* Persistent streaming state -- place in DTCM. */\n")
    for b in cfg.blocks:
        ctype = "int16_t" if b.state_dtype == "int16" else "int8_t"
        n = b.state_elems
        c.append(f"alignas(16) {ctype} {b.name}_state[{n}] = {{0}};\n")
        h.append(f"extern {ctype} {b.name}_state[{n}];\n")
        if b.dw_kernel:
            n2 = b.dw_kernel * b.d_model
            c.append(f"alignas(16) int8_t {b.name}_hist[{n2}] = {{0}};\n")
            h.append(f"extern int8_t {b.name}_hist[{n2}];\n")
    for d in cfg.downsamplers:
        n = d.kernel * d.in_ch
        c.append(f"alignas(16) int8_t {d.name}_hist[{n}] = {{0}};\n")
        h.append(f"extern int8_t {d.name}_hist[{n}];\n")
    st = cfg.stem
    for nm, n in (
        ("stem_feat_hist", st.s0_kernel[1] * MEL_BINS),
        ("stem_s0_hist", st.s1_kernel[1] * 32 * st.s0_out_ch),
    ):
        c.append(f"alignas(16) int8_t {nm}[{n}] = {{0}};\n")
        h.append(f"extern int8_t {nm}[{n}];\n")
    _w(os.path.join(SRC, "model", "model_weights.c"), "".join(c))
    _w(os.path.join(SRC, "model", "model_weights.h"), "".join(h))


# --------------------------------------------------------------- graph -----


def _q(p):
    return f"{{ {p['multiplier']}, {p['shift']} }}"


def _hswish(p):
    return (
        f"{{ {p['multiplier']}, {p['shift']}, {p['relu_q3']}, "
        f"{p['relu_q6']}, {p['prescale']} }}"
    )


def _hsig(p):
    return (
        f"{{ {p['multiplier']}, {p['shift']}, {p['output_offset']}, "
        f"{p['act_min']}, {p['act_max']} }}"
    )


def _res(p):
    return (
        f"{{ {p['left_shift']}, {p['in1_multiplier']}, {p['in1_shift']}, "
        f"{p['in2_multiplier']}, {p['in2_shift']}, {p['out_multiplier']}, {p['out_shift']} }}"
    )


def emit_graph(cfg, bag):
    p = bag.params
    lines = [emit.HEADER, '#include "model_graph.h"\n#include "model_weights.h"\n\n']

    lines.append(f"const mz_block_t mz_blocks[{len(cfg.blocks)}] = {{\n")
    for b in cfg.blocks:
        n = b.name
        dw = (
            f'{n}_dw_w, {n}_dw_bias, {n}_dw_mult, {n}_dw_shift, {n}_dw_weight_sums, '
            f'{_hswish(p[n + "_hswish"])}, {n}_hist'
            if b.dw_kernel
            else "NULL, NULL, NULL, NULL, NULL, {0,0,0,0,0}, NULL"
        )
        lines.append(
            f'  {{ "{n}", {b.d_model}, {b.units}, {b.rank}, {b.memory}, {b.dw_kernel}, '
            f'{1 if b.state_dtype == "int16" else 0},\n'
            f"    {dw},\n"
            f"    {n}_svdf_feature_w, (const void *){n}_svdf_time_w, {n}_svdf_bias,\n"
            f'    {n + "_svdf_kernel_sums" if b.state_dtype == "int8" else "NULL"},\n'
            f'    {_q(p[n + "_svdf_in"])}, {_q(p[n + "_svdf_out"])},\n'
            f'    {n}_gate_w, {n}_gate_bias, {_q(p[n + "_gate"])}, {_hsig(p[n + "_hsigmoid"])},'
            f' {_q(p[n + "_gate_mul"])},\n'
            f'    {n}_proj_w, {n}_proj_bias, {_q(p[n + "_proj"])}, {_res(p[n + "_residual"])},\n'
            f"    (void *){n}_state }},\n"
        )
    lines.append("};\n\n")

    lines.append(f"const mz_downsampler_t mz_downsamplers[{len(cfg.downsamplers)}] = {{\n")
    for d in cfg.downsamplers:
        n = d.name
        lines.append(
            f'  {{ "{n}", {d.in_ch}, {d.out_ch}, {d.kernel},\n'
            f"    {n}_dw_w, {n}_dw_bias, {n}_dw_mult, {n}_dw_shift, {n}_dw_weight_sums, {n}_hist,\n"
            f'    {n}_pw_w, {n}_pw_bias, {_q(p[n + "_pw"])}, {_hswish(p[n + "_hswish"])} }},\n'
        )
    lines.append("};\n\n")

    st = cfg.stem
    lines.append(
        "const mz_stem_t mz_stem = {\n"
        f"  {st.s0_out_ch}, {st.s0_kernel[0]}, {st.s0_kernel[1]}, "
        f"{st.s1_kernel[0]}, {st.s1_kernel[1]}, {st.s2_in}, {st.d_out},\n"
        "  stem_s0_w, stem_s0_bias, stem_s0_mult, stem_s0_shift, stem_s0_weight_sums,\n"
        "  stem_s1_w, stem_s1_bias, stem_s1_mult, stem_s1_shift, stem_s1_weight_sums,\n"
        f'  stem_s2_w, stem_s2_bias, {_q(p["stem_s2"])},\n'
        "  stem_feat_hist, stem_s0_hist\n};\n\n"
    )
    lines.append(
        "const mz_head_t mz_ctc_head = { ctc_w, ctc_bias, "
        f'{cfg.vocab_size}, {_q(p["ctc"])} }};\n'
        "const mz_head_t mz_endpoint_head = { endpoint_w, endpoint_bias, "
        f'{cfg.endpoint_classes}, {_q(p["endpoint"])} }};\n'
    )
    _w(os.path.join(SRC, "model", "model_graph.c"), "".join(lines))

    h = [
        emit.HEADER,
        "#pragma once\n#include <stdint.h>\n#include <stddef.h>\n\n",
        emit.define("MZ_MODEL_NAME", f'"{cfg.name}"'),
        emit.define("MZ_NUM_BLOCKS", len(cfg.blocks)),
        emit.define("MZ_NUM_DOWNSAMPLERS", len(cfg.downsamplers)),
        emit.define("MZ_D_MODEL_MAX", max(b.d_model for b in cfg.blocks)),
        emit.define("MZ_D_OUT", cfg.d_out),
        emit.define("MZ_VOCAB_SIZE", cfg.vocab_size),
        emit.define("MZ_BEAM_WIDTH", cfg.beam_width),
        emit.define("MZ_TOP_TOKENS", cfg.top_tokens),
        emit.define("MZ_ENDPOINT_CLASSES", cfg.endpoint_classes),
        emit.define("MZ_MEL_BINS", MEL_BINS),
        emit.define("MZ_STEM_D_OUT", cfg.stem.d_out),
        emit.define("MZ_STEM_S2_IN", cfg.stem.s2_in),
        emit.define("MZ_IS_KWS", 1 if "KWS" in cfg.name else 0),
        "\n",
        """
typedef struct { int32_t multiplier; int32_t shift; } mz_qparam_t;
typedef struct { int32_t multiplier, shift, relu_q3, relu_q6, prescale; } mz_hswish_t;
typedef struct { int32_t multiplier, shift, output_offset, act_min, act_max; } mz_hsigmoid_t;
typedef struct {
    int32_t left_shift, in1_multiplier, in1_shift, in2_multiplier, in2_shift;
    int32_t out_multiplier, out_shift;
} mz_residual_t;

typedef struct {
    const char *name;
    int32_t d_model, units, rank, memory, dw_kernel;
    uint8_t state_is_s16;

    const int8_t  *dw_w;
    const int32_t *dw_bias, *dw_mult, *dw_shift, *dw_weight_sums;
    mz_hswish_t    hswish;
    int8_t        *dw_hist;

    const int8_t  *svdf_feature;
    const void    *svdf_time;      /* int8_t* or int16_t*, per state_is_s16 */
    const int32_t *svdf_bias;
    /* arm_svdf_s8's ctx->buf (§4.2). The Helium vec_mat_mult adds it per
     * output row and the C path ignores it, so it must be real data in NVM,
     * never shared scratch. NULL for int16-state blocks, which use
     * arm_svdf_state_s16_s8 and have no kernel-sum context. */
    const int32_t *svdf_kernel_sums;
    mz_qparam_t    svdf_in, svdf_out;

    const int8_t  *gate_w;
    const int32_t *gate_bias;
    mz_qparam_t    gate;
    mz_hsigmoid_t  hsigmoid;
    mz_qparam_t    gate_mul;

    const int8_t  *proj_w;
    const int32_t *proj_bias;
    mz_qparam_t    proj;
    mz_residual_t  residual;

    void          *state;
} mz_block_t;

typedef struct {
    const char *name;
    int32_t in_ch, out_ch, kernel;
    const int8_t  *dw_w;
    const int32_t *dw_bias, *dw_mult, *dw_shift, *dw_weight_sums;
    int8_t        *dw_hist;
    const int8_t  *pw_w;
    const int32_t *pw_bias;
    mz_qparam_t    pw;
    mz_hswish_t    hswish;
} mz_downsampler_t;

typedef struct {
    int32_t s0_out_ch, s0_kh, s0_kw, s1_kh, s1_kw, s2_in, d_out;
    const int8_t  *s0_w;
    const int32_t *s0_bias, *s0_mult, *s0_shift, *s0_weight_sums;
    const int8_t  *s1_w;
    const int32_t *s1_bias, *s1_mult, *s1_shift, *s1_weight_sums;
    const int8_t  *s2_w;
    const int32_t *s2_bias;
    mz_qparam_t    s2;
    int8_t        *feat_hist;
    int8_t        *s0_hist;
} mz_stem_t;

typedef struct {
    const int8_t  *w;
    const int32_t *bias;
    int32_t        classes;
    mz_qparam_t    q;
} mz_head_t;

extern const mz_block_t       mz_blocks[MZ_NUM_BLOCKS];
extern const mz_downsampler_t mz_downsamplers[MZ_NUM_DOWNSAMPLERS];
extern const mz_stem_t        mz_stem;
extern const mz_head_t        mz_ctc_head;
extern const mz_head_t        mz_endpoint_head;

/* Index ranges into mz_blocks, in schedule order (§8.3). */
""",
    ]
    idx = {"a": [], "b": [], "c": [], "bridge": []}
    for i, b in enumerate(cfg.blocks):
        idx["bridge" if b.name == "bridge" else b.name[0]].append(i)
    for k, v in idx.items():
        h.append(emit.define(f"MZ_STAGE_{k.upper()}_BEGIN", v[0]))
        h.append(emit.define(f"MZ_STAGE_{k.upper()}_END", v[-1] + 1))
    _w(os.path.join(SRC, "model", "model_graph.h"), "".join(h))


# ------------------------------------------------------- frontend tables ---


def emit_frontend_tables():
    fe = FE.Frontend()
    bands = fe.bands
    starts = np.array([b[0] for b in bands], dtype=np.int32)
    lens = np.array([b[1].size for b in bands], dtype=np.int32)
    flat = np.concatenate([b[1] for b in bands]).astype(np.int32)
    offsets = np.concatenate([[0], np.cumsum(lens)[:-1]]).astype(np.int32)
    # PCEN's pow LUTs are gone with PCEN itself (reports/frontend_decision.md);
    # the log-mel path needs one 65-entry Q8 log2 mantissa table.
    log_lut = FE.log2_lut()
    tw_cos, tw_sin = FE.twiddles_q15()
    c = [emit.HEADER, '#include "frontend_tables.h"\n\n']
    for n, a in (
        ("mz_hann_q15", fe.window.astype(np.int32)),
        ("mz_mel_start", starts),
        ("mz_mel_len", lens),
        ("mz_mel_offset", offsets),
        ("mz_mel_weight_q15", flat),
        ("mz_log2_q8_lut", log_lut),
        ("mz_tw_cos_q15", tw_cos.astype(np.int32)),
        ("mz_tw_sin_q15", tw_sin.astype(np.int32)),
    ):
        c.append(emit.array_def(n, a))
    _w(os.path.join(SRC, "frontend", "frontend_tables.c"), "".join(c))

    h = [
        emit.HEADER,
        "#pragma once\n#include <stdalign.h>\n#include <stdint.h>\n\n",
        emit.define("MZ_SAMPLE_RATE", FE.SAMPLE_RATE),
        emit.define("MZ_FRAME_LEN", FE.FRAME_LEN),
        emit.define("MZ_FRAME_HOP", FE.FRAME_HOP),
        emit.define("MZ_FFT_SIZE", FE.FFT_SIZE),
        emit.define("MZ_MEL_BINS", FE.MEL_BINS),
        emit.define("MZ_LOG_LUT_BITS", FE.LOG_LUT_BITS),
        emit.define("MZ_FFT_PRESCALE", FE.FFT_PRESCALE),
        emit.define("MZ_CMN_SHIFT", FE.CMN_SHIFT),
        emit.define("MZ_PCEN_ALPHA_Q8", FE.PCEN_ALPHA_Q8),
        emit.define("MZ_PCEN_KNEE", FE.PCEN_KNEE),
        emit.define("MZ_PCEN_COMPRESS_SHIFT", FE.PCEN_COMPRESS_SHIFT),
        emit.define("MZ_FEATURE_GAIN", FE.FEATURE_GAIN),
        emit.define("MZ_FEATURE_SHIFT", FE.FEATURE_SHIFT),
        emit.define("MZ_MEL_WEIGHT_COUNT", int(flat.size)),
        "\n",
    ]
    for n, a in (
        ("mz_hann_q15", fe.window.astype(np.int32)),
        ("mz_mel_start", starts),
        ("mz_mel_len", lens),
        ("mz_mel_offset", offsets),
        ("mz_mel_weight_q15", flat),
        ("mz_log2_q8_lut", log_lut),
        ("mz_tw_cos_q15", tw_cos.astype(np.int32)),
        ("mz_tw_sin_q15", tw_sin.astype(np.int32)),
    ):
        h.append(emit.array_decl(n, a))
    _w(os.path.join(SRC, "frontend", "frontend_tables.h"), "".join(h))


# ------------------------------------------------------- golden vectors ----


def emit_test_vectors(cfg, bag):
    """Per-layer golden vectors (§2 Phase 1 acceptance).

    Each case pins one `arm_*` call: inputs, weights already in the model, and
    the exact int8 output the Python reference produces.
    """
    rng = np.random.default_rng(7)
    cases, arrays = [], []

    def add(kind, block_name, inp, expected, extra=""):
        i = len(cases)
        arrays.append(emit.array_def(f"case{i}_in", np.asarray(inp, dtype=np.int8)))
        arrays.append(emit.array_def(f"case{i}_exp", np.asarray(expected, dtype=np.int8)))
        cases.append(
            f'  {{ {kind}, "{block_name}", {_block_index(cfg, block_name)}, '
            f"case{i}_in, {np.asarray(inp).size}, case{i}_exp, "
            f"{np.asarray(expected).size}{extra} }},\n"
        )

    w, p, u = bag.tensors, bag.params, bag.unpacked

    for name in ("b0", "c0", "bridge"):
        b = [x for x in cfg.blocks if x.name == name][0]
        dtype = np.int16 if b.state_dtype == "int16" else np.int8
        state = rng.integers(-20, 20, b.state_elems).astype(dtype)
        inp = rng.integers(-100, 100, b.d_model).astype(np.int8)
        pin, pout = p[f"{name}_svdf_in"], p[f"{name}_svdf_out"]
        exp = K.svdf_s8(
            inp, state.copy(), w[f"{name}_svdf_feature_w"], w[f"{name}_svdf_time_w"],
            w[f"{name}_svdf_bias"], b.rank, 0, 0, pin["multiplier"], pin["shift"],
            pout["multiplier"], pout["shift"], state_dtype=dtype,
        )
        i = len(cases)
        arrays.append(
            emit.array_def(f"case{i}_state", state.astype(dtype))
        )
        add(
            "MZ_CASE_SVDF_S16" if b.state_dtype == "int16" else "MZ_CASE_SVDF_S8",
            name, inp, exp, extra=f", (void *)case{i}_state",
        )

    # Depthwise 1-D + Hard-Swish, and the s4 dense layers.
    b = cfg.blocks[2]
    hist = rng.integers(-100, 100, (b.dw_kernel, b.d_model)).astype(np.int8)
    exp = K.depthwise_conv1d_causal(
        hist, w[f"{b.name}_dw_w"], w[f"{b.name}_dw_bias"], 0, 0,
        w[f"{b.name}_dw_mult"], w[f"{b.name}_dw_shift"],
    )
    add("MZ_CASE_DW1D", b.name, hist.reshape(-1), exp, extra=", NULL")

    hs = p[f"{b.name}_hswish"]
    x = rng.integers(-128, 128, b.d_model).astype(np.int8)
    exp = K.hard_swish_s8(
        x, 0, 0, hs["multiplier"], hs["shift"], hs["relu_q3"], hs["relu_q6"], hs["prescale"]
    )
    add("MZ_CASE_HSWISH", b.name, x, exp, extra=", NULL")

    # Elementwise and activation kernels: two int8 operands packed back to back.
    b = cfg.blocks[2]
    a1 = rng.integers(-128, 128, b.units).astype(np.int8)
    a2 = rng.integers(0, 128, b.units).astype(np.int8)
    mp = p[f"{b.name}_gate_mul"]
    exp = K.elementwise_mul_s8(a1, a2, 0, 0, 0, mp["multiplier"], mp["shift"])
    add("MZ_CASE_MUL", b.name, np.concatenate([a1, a2]), exp, extra=", NULL")

    r = p[f"{b.name}_residual"]
    d1 = rng.integers(-128, 128, b.d_model).astype(np.int8)
    d2 = rng.integers(-128, 128, b.d_model).astype(np.int8)
    exp = K.elementwise_add_s8(d1, d2, 0, r["in1_multiplier"], r["in1_shift"], 0,
                               r["in2_multiplier"], r["in2_shift"], r["left_shift"], 0,
                               r["out_multiplier"], r["out_shift"])
    add("MZ_CASE_ADD", b.name, np.concatenate([d1, d2]), exp, extra=", NULL")

    hp = p[f"{b.name}_hsigmoid"]
    g = rng.integers(-128, 128, b.units).astype(np.int8)
    exp = K.relu_generic_s8(g, 0, hp["output_offset"], hp["multiplier"], hp["shift"],
                            hp["act_min"], hp["act_max"])
    add("MZ_CASE_RELU", b.name, g, exp, extra=", NULL")

    x = rng.integers(-128, 128, cfg.d_out).astype(np.int8)
    exp = K.fully_connected(
        x, u["ctc_w"], w["ctc_bias"], 0, 0, p["ctc"]["multiplier"], p["ctc"]["shift"]
    )
    add("MZ_CASE_FC_S4", "ctc", x, exp, extra=", NULL")

    hdr = [
        emit.HEADER,
        "#pragma once\n#include <stdalign.h>\n#include <stdint.h>\n\n",
        "typedef enum { MZ_CASE_SVDF_S8, MZ_CASE_SVDF_S16, MZ_CASE_DW1D,\n"
        "               MZ_CASE_HSWISH, MZ_CASE_FC_S4, MZ_CASE_MUL, MZ_CASE_ADD,\n"
        "               MZ_CASE_RELU } mz_case_kind_t;\n\n",
        "typedef struct {\n"
        "    mz_case_kind_t kind;\n    const char *name;\n    int32_t block_index;\n"
        "    const int8_t *input;  int32_t input_len;\n"
        "    const int8_t *expected; int32_t expected_len;\n"
        "    void *state;\n} mz_golden_case_t;\n\n",
        "".join(arrays),
        f"static const mz_golden_case_t mz_golden_cases[{len(cases)}] = {{\n",
        "".join(cases),
        "};\n",
        emit.define("MZ_GOLDEN_CASE_COUNT", len(cases)),
    ]
    _w(os.path.join(VECTORS, "golden.h"), "".join(hdr))
    return len(cases)


def _block_index(cfg, name):
    for i, b in enumerate(cfg.blocks):
        if b.name == name:
            return i
    return -1


def emit_frontend_vectors(frames=40):
    """PCM in, int8 features out, straight from the Python frontend.

    Without this the host suite only ever feeds *features* to the executor, so
    the frontend is the one stage with no parity coverage -- which is exactly
    how a C frontend still computing PCEN shipped against a model trained on
    log-mel + CMN. Everything downstream was bit-exact and the device still
    heard noise.
    """
    rng = np.random.default_rng(71)
    n = FE.FRAME_LEN + FE.FRAME_HOP * (frames - 1)
    t = np.arange(n) / FE.SAMPLE_RATE
    # A chirp plus noise: broadband enough to light up every mel band, and
    # non-stationary enough that the running mean actually has to track.
    pcm = (9000 * np.sin(2 * np.pi * (200 + 1400 * t) * t)
           + 1500 * rng.standard_normal(n))
    pcm = np.clip(pcm, -32768, 32767).astype(np.int16)
    feats = FE.Frontend().stream(pcm)

    h = [emit.HEADER, "#pragma once\n#include <stdalign.h>\n#include <stdint.h>\n\n",
         emit.define("MZ_FE_SAMPLES", int(pcm.size)),
         emit.define("MZ_FE_FRAMES", int(feats.shape[0])), "\n",
         emit.array_def("mz_fe_pcm", pcm.astype(np.int32)),
         emit.array_def("mz_fe_features", feats.reshape(-1))]
    _w(os.path.join(VECTORS, "golden_frontend.h"), "".join(h))
    return int(feats.shape[0])


def emit_stream_vectors(cfg, bag, frames=384):
    """End-to-end golden stream: deterministic 100 Hz features in, 12.5 Hz CTC
    logits out, straight from the Python reference (§2 Phase 2 acceptance)."""
    rng = np.random.default_rng(23)
    feats = rng.integers(-100, 100, (frames, MEL_BINS)).astype(np.int8)
    outs = ReferenceModel(cfg, bag).run(feats)

    h = [emit.HEADER, "#pragma once\n#include <stdalign.h>\n#include <stdint.h>\n\n",
         emit.define("MZ_STREAM_FRAMES", frames),
         emit.define("MZ_STREAM_STEPS", len(outs)), "\n",
         emit.array_def("mz_stream_features", feats.reshape(-1))]
    if outs:
        h.append(emit.array_def("mz_stream_logits",
                                np.concatenate([o["logits"] for o in outs])))
        h.append(emit.array_def("mz_stream_encoder",
                                np.concatenate([o["encoder"] for o in outs])))
    _w(os.path.join(VECTORS, "golden_stream.h"), "".join(h))
    return len(outs)


# ------------------------------------------------------------- reports -----


def emit_reports(cfg, bag, extra_sizes):
    table = cfg.weight_table()
    neural, aux = cfg.neural_bytes(), cfg.aux_bytes()
    # §12 states a range for the 600K milestone; §6.1 a point estimate for the
    # full model. Compare against whichever the spec actually gives.
    if "600K" in cfg.name:
        spec_lo, spec_hi = 500 * 1024, 600 * 1024
    elif "KWS" in cfg.name:
        # The keyword variant has no §6 table to reconcile against; it is
        # sized by what the task needs, not by the dictation budget.
        spec_lo, spec_hi = 0, 900 * 1024
    else:
        spec_lo, spec_hi = 796 * 1024, 796 * 1024
    spec_estimate = (spec_lo + spec_hi) // 2
    mem = {
        "config": cfg.name,
        "generated_by": "microzip/python/export/build.py",
        "neural_weight_bytes": neural,
        "aux_bytes": aux,
        "sections_bytes": table,
        "svdf_state_bytes": cfg.state_bytes(),
        "spec_estimate_bytes": spec_estimate,
        "spec_range_bytes": [spec_lo, spec_hi],
        "within_spec_range": spec_lo <= neural <= spec_hi,
        "deviation_pct": round(100.0 * (neural - spec_estimate) / spec_estimate, 2),
        "nvm_budget": {
            "neural_weights_target": 800 * 1024,
            "neural_weights_hard_limit": 900 * 1024,
            "aux_hard_limit": 110 * 1024,
            "within_budget": neural <= 900 * 1024 and aux <= 110 * 1024,
        },
        "sram": dict(extra_sizes, svdf_state=cfg.state_bytes()),
    }
    _w(os.path.join(REPORTS, "memory_report.json"), json.dumps(mem, indent=2) + "\n")

    ops = []
    ops.append(_op("stem/S0", "arm_convolve_wrapper_s8", "per-channel int8",
                   [1, MEL_BINS, 5, 1], [cfg.stem.s0_out_ch, 5, 5, 1]))
    ops.append(_op("stem/S1", "arm_depthwise_conv_wrapper_s8", "per-channel int8",
                   [1, 32, 3, cfg.stem.s0_out_ch], [1, 5, 3, cfg.stem.s0_out_ch]))
    ops.append(_op("stem/S2", "arm_fully_connected_s4", "per-tensor int4",
                   [1, 1, 1, cfg.stem.s2_in], [cfg.stem.s2_in, 1, 1, cfg.stem.d_out]))
    for b in cfg.blocks:
        if b.dw_kernel:
            ops.append(_op(f"{b.name}/dw", "arm_depthwise_conv_wrapper_s8",
                           "per-channel int8", [1, 1, b.dw_kernel, b.d_model],
                           [1, 1, b.dw_kernel, b.d_model]))
            ops.append(_op(f"{b.name}/hswish", "arm_hard_swish_precise_s8",
                           "per-tensor int8", [1, 1, 1, b.d_model], []))
        sym = "arm_svdf_state_s16_s8" if b.state_dtype == "int16" else "arm_svdf_s8"
        ops.append(_op(f"{b.name}/svdf", sym, "per-tensor int8",
                       [1, 1, 1, b.d_model], [b.units * b.rank, 1, 1, b.d_model],
                       state=[1, 1, 1, b.units * b.rank * b.memory]))
        ops.append(_op(f"{b.name}/gate", "arm_fully_connected_s4", "per-tensor int4",
                       [1, 1, 1, b.d_model], [b.d_model, 1, 1, b.units]))
        ops.append(_op(f"{b.name}/hsigmoid", "arm_relu_generic_s8", "per-tensor int8",
                       [1, 1, 1, b.units], []))
        ops.append(_op(f"{b.name}/gate_mul", "arm_elementwise_mul_s8", "per-tensor int8",
                       [1, 1, 1, b.units], []))
        ops.append(_op(f"{b.name}/proj", "arm_fully_connected_s4", "per-tensor int4",
                       [1, 1, 1, b.units], [b.units, 1, 1, b.d_model]))
        ops.append(_op(f"{b.name}/residual", "arm_elementwise_add_s8", "per-tensor int8",
                       [1, 1, 1, b.d_model], []))
    for d in cfg.downsamplers:
        ops.append(_op(f"{d.name}/dw", "arm_depthwise_conv_wrapper_s8", "per-channel int8",
                       [1, 1, d.kernel, d.in_ch], [1, 1, d.kernel, d.in_ch]))
        ops.append(_op(f"{d.name}/pw", "arm_fully_connected_s4", "per-tensor int4",
                       [1, 1, 1, d.in_ch], [d.in_ch, 1, 1, d.out_ch]))
        ops.append(_op(f"{d.name}/hswish", "arm_hard_swish_precise_s8", "per-tensor int8",
                       [1, 1, 1, d.out_ch], []))
    ops.append(_op("head/ctc", "arm_fully_connected_s4", "per-tensor int4",
                   [1, 1, 1, cfg.d_out], [cfg.d_out, 1, 1, cfg.vocab_size]))
    ops.append(_op("head/endpoint", "arm_fully_connected_s4", "per-tensor int4",
                   [1, 1, 1, cfg.d_out], [cfg.d_out, 1, 1, cfg.endpoint_classes]))

    _w(
        os.path.join(REPORTS, "operator_report.json"),
        json.dumps(
            {
                "config": cfg.name,
                "ns_cmsis_nn_version": 7026000,
                "backend_column": "populated by tools/check_disasm.sh after a target build",
                "operators": ops,
            },
            indent=2,
        )
        + "\n",
    )
    return mem


def _op(layer, symbol, quant, in_dims, filt_dims, state=None):
    d = {
        "layer": layer,
        "symbol": symbol,
        "quantization": quant,
        "input_dims": in_dims,
        "filter_dims": filt_dims,
        "backend": "unknown",
    }
    if state:
        d["state_dims"] = state
    return d


# ---------------------------------------------------------------- main -----


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="MicroZip-SVDF-600K", choices=list(CONFIGS))
    ap.add_argument("--from-checkpoint", default=None,
                    help="quantize a trained student instead of emitting placeholder weights")
    args = ap.parse_args()
    cfg: ModelConfig = CONFIGS[args.config]

    if args.from_checkpoint:
        # Trained path: the bag comes from post-training quantization of a
        # distilled student. Everything downstream is identical -- same emit
        # code, same golden vectors, same bit-exactness harness.
        import torch

        from train.quantize import build_bag, calibrate
        from train.student import Student

        model = Student(cfg)
        ckpt = torch.load(args.from_checkpoint, map_location="cpu", weights_only=False)
        model.load_state_dict(ckpt["model"])
        model.eval()
        # Calibrate on the same regime the model runs in: the CTC models use
        # streaming windows with real context, the KWS model isolated clips.
        candidates = [
            os.path.expanduser("~/.cache/microzip_data/asr/cal_feats.npy"),
            os.path.expanduser("~/.cache/microzip_data/cache/val_feats.npy"),
        ]
        if "KWS" in cfg.name:
            candidates.reverse()
        cal_path = next((p for p in candidates if os.path.exists(p)), None)
        if cal_path is None:
            raise SystemExit("no calibration features found -- run train.asr_prepare")
        print(f"[export] calibrating on {cal_path}")
        feats = np.load(cal_path)
        cal = calibrate(model, feats, "cpu")
        bag, _ = build_bag(model, cal)
        print(f"[export] quantized {args.from_checkpoint} "
              f"(float val {ckpt.get('val_acc', 0)*100:.2f}%)")
    else:
        bag = build_weights(cfg)
    emit_weights(cfg, bag)
    emit_graph(cfg, bag)
    emit_frontend_tables()
    n_cases = emit_test_vectors(cfg, bag)
    n_steps = emit_stream_vectors(cfg, bag)
    n_fe = emit_frontend_vectors()
    build_tokenizer(cfg, SRC)

    # Activation arena: two ping-pong buffers wide enough for any layer (§8.2).
    act = max(
        max(b.d_model for b in cfg.blocks),
        cfg.vocab_size,
        cfg.stem.s2_in,
        32 * cfg.stem.s0_out_ch * 3,
    )
    sizes = {
        "activation_buffer_bytes": act,
        "conv_history_bytes": sum(
            b.dw_kernel * b.d_model for b in cfg.blocks
        )
        + sum(d.kernel * d.in_ch for d in cfg.downsamplers),
    }
    mem = emit_reports(cfg, bag, sizes)

    dims = [
        emit.HEADER,
        "#pragma once\n",
        emit.define("MZ_ACT_BYTES", act),
        # Worst case scratch is asserted against arm_*_get_buffer_size() at init.
        emit.define("MZ_MAX_NN_SCRATCH_BYTES", 32 * 1024),
        # No weight-sum scratch: those buffers are real per-channel data the
        # Helium kernels add in place of the bias (§4.1), generated into NVM
        # alongside the weights. A scratch constant here is an invitation to
        # hand a kernel an arena instead.
    ]
    _w(os.path.join(SRC, "model", "model_dims.h"), "".join(dims))

    # End-to-end reference smoke: 1 s of synthetic audio through the reference.
    rng = np.random.default_rng(3)
    feats = rng.integers(-100, 100, (60, MEL_BINS)).astype(np.int8)
    outs = ReferenceModel(cfg, bag).run(feats)
    print(
        f"[export] {cfg.name}: neural {mem['neural_weight_bytes']/1024:.1f} KiB "
        f"(spec estimate {mem['spec_estimate_bytes']/1024:.0f} KiB, "
        f"{mem['deviation_pct']:+.1f}%), aux {mem['aux_bytes']/1024:.1f} KiB, "
        f"state {mem['svdf_state_bytes']/1024:.1f} KiB"
    )
    print(f"[export] golden cases: {n_cases}; frontend vectors: {n_fe} frames; "
          f"stream vectors: {n_steps} 12.5 Hz steps; "
          f"reference smoke emitted {len(outs)} steps")
    if not mem["within_spec_range"]:
        print(
            f"[export] WARNING (§6.1): computed weights deviate {mem['deviation_pct']:+.1f}% "
            "from the spec table -- reconcile before scaling up."
        )


if __name__ == "__main__":
    main()
