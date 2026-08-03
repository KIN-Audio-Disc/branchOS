#!/usr/bin/env python3
"""Build models/audio_cmd_int8.tflite — a tiny int8 audio-feature classifier.

Two fully-connected layers + softmax over 8 integer audio features
(feature_mean, feature_std, zero-crossing rate, spectral centroid, energy,
spectral rolloff, spectral flatness, crest factor), 4 command classes.

Built with ai_edge_litert's flatbuffer schema builders — no TensorFlow needed.
The network is intentionally tiny and deterministic: it exists to exercise the
heliaAOT pipeline (convert -> static C -> CMSIS-NN kernels -> host test ->
firmware smoke test), not to be a production model.

Run from the repo root via `make model-aot` (see models/README.md) or:

    uv run --with 'helia-aot==0.18.0' python models/generate_audio_cmd_model.py
"""

import struct

from ai_edge_litert.schema_py_generated import (
    ActivationFunctionType,
    BufferT,
    BuiltinOperator,
    BuiltinOptions,
    FullyConnectedOptionsT,
    ModelT,
    OperatorCodeT,
    OperatorT,
    QuantizationParametersT,
    SoftmaxOptionsT,
    SubGraphT,
    TensorT,
    TensorType,
)


def _q8(scale, zero_point):
    q = QuantizationParametersT()
    q.scale = [scale]
    q.zeroPoint = [zero_point]
    q.numBits = 8
    return q


def _quantize(values, scale, zero_point):
    return [max(-128, min(127, int(round(v / scale)) + zero_point)) for v in values]


def build_model():
    input_scale, input_zp = 1.0, -128  # uint8-biased int8 inputs: raw features
    weight_scale = 0.1
    output_scale = 1.0 / 256.0

    # Layer 1: 8 -> 16, relu. Weights/activations crafted so quantization
    # errors stay small; values are not "trained".
    fc1_weights = [
        [-4, 3, -2, 5, -1, 2, -3, 1],
        [2, -1, 4, -3, 2, -5, 1, -2],
        [1, 2, -1, 3, -2, 1, 2, -3],
        [-3, 1, 2, -1, 3, -2, 1, 2],
        [2, -2, 3, 1, -1, 4, -2, 1],
        [-1, 3, -2, 2, 1, -3, 2, -1],
        [3, 1, -3, 2, -1, 2, 1, -2],
        [-2, 2, 1, -3, 2, 1, -2, 3],
        [1, -3, 2, -1, 3, -2, 1, 2],
        [-2, 1, -1, 2, -3, 2, 1, -1],
        [2, -1, 3, -2, 1, -1, 2, 1],
        [-1, 2, -2, 1, -3, 1, -2, 2],
        [3, -2, 1, -1, 2, -3, 1, -1],
        [-2, 3, -1, 2, -1, 2, -2, 1],
        [1, -1, 2, -3, 1, -2, 3, -1],
        [-1, 1, -2, 2, -1, 1, -2, 2],
    ]
    fc1_flat = [w for row in fc1_weights for w in row]
    fc1_bias = [1, -1, 2, -2, 1, -1, 2, -2, 1, -1, 2, -2, 1, -1, 2, -2]
    fc1_q_w = _quantize(fc1_flat, weight_scale, 0)
    fc1_q_b = [b for b in fc1_bias]  # bias is int32; values are already integers

    # Layer 2: 16 -> 4, no activation (softmax follows).
    fc2_weights = [
        [1, -2, 1, -1, 2, -1, 1, -2, 1, -1, 2, -1, 1, -2, 1, -1],
        [-1, 1, -2, 2, -1, 1, -2, 1, -1, 2, -1, 1, -2, 1, -1, 1],
        [2, -1, 1, -2, 1, -1, 2, -1, 1, -2, 1, -1, 2, -1, 1, -1],
        [-2, 2, -1, 1, -2, 2, -1, 1, -2, 2, -1, 1, -2, 2, -1, 1],
    ]
    fc2_flat = [w for row in fc2_weights for w in row]
    fc2_q_w = _quantize(fc2_flat, weight_scale, 0)
    fc2_q_b = [0, 0, 0, 0]

    buffers = [BufferT()]  # buffer 0: empty (null buffer)

    def add_buffer(data, dtype=TensorType.INT8):
        buf = BufferT()
        if dtype == TensorType.INT32:
            buf.data = list(struct.pack(f"<{len(data)}i", *data))
        else:
            buf.data = [v & 0xFF for v in data]
        buffers.append(buf)
        return len(buffers) - 1

    def tensor(name, shape, dtype, q, data=None):
        t = TensorT()
        t.name = name
        t.shape = list(shape)
        t.type = dtype
        t.quantization = q
        if data is not None:
            t.buffer = add_buffer(data, dtype)
        else:
            t.buffer = 0
        t.isVariable = False
        return t

    input_t = tensor("input_features", [1, 8], TensorType.INT8, _q8(input_scale, input_zp))
    fc1_w_t = tensor("fc1_weights", [16, 8], TensorType.INT8, _q8(weight_scale, 0), fc1_q_w)
    fc1_b_t = tensor(
        "fc1_bias", [16], TensorType.INT32, _q8(weight_scale * input_scale, 0), fc1_q_b
    )
    fc1_out_t = tensor("fc1_out", [1, 16], TensorType.INT8, _q8(weight_scale * input_scale, 0))
    fc2_w_t = tensor("fc2_weights", [4, 16], TensorType.INT8, _q8(weight_scale, 0), fc2_q_w)
    fc2_b_t = tensor(
        "fc2_bias",
        [4],
        TensorType.INT32,
        _q8(weight_scale * weight_scale * input_scale, 0),
        fc2_q_b,
    )
    fc2_out_t = tensor(
        "fc2_out", [1, 4], TensorType.INT8, _q8(weight_scale * weight_scale * input_scale, 0)
    )
    softmax_out_t = tensor("command_scores", [1, 4], TensorType.INT8, _q8(output_scale, -128))

    def op(code, inputs, outputs, builtin_options):
        o = OperatorT()
        o.opcodeIndex = code
        o.inputs = inputs
        o.outputs = outputs
        o.builtinOptionsType = builtin_options[0]
        o.builtinOptions = builtin_options[1]
        o.mutatingVariableInputs = [False] * len(inputs)
        return o

    operator_codes = []
    operators = []

    # --- Op 0: FC layer 1 (relu) ---
    operator_codes.append(OperatorCodeT())
    operator_codes[-1].deprecatedBuiltinCode = BuiltinOperator.FULLY_CONNECTED
    fc1_opts = FullyConnectedOptionsT()
    fc1_opts.fusedActivationFunction = ActivationFunctionType.RELU
    fc1_opts.weightsFormat = 0
    fc1_opts.keepNumDims = False
    fc1_opts.asymmetricQuantizeInputs = True
    operators.append(op(0, [0, 1, 2], [3], (BuiltinOptions.FullyConnectedOptions, fc1_opts)))

    # --- Op 1: FC layer 2 (linear) ---
    operator_codes.append(OperatorCodeT())
    operator_codes[-1].deprecatedBuiltinCode = BuiltinOperator.FULLY_CONNECTED
    fc2_opts = FullyConnectedOptionsT()
    fc2_opts.fusedActivationFunction = ActivationFunctionType.NONE
    fc2_opts.weightsFormat = 0
    fc2_opts.keepNumDims = False
    fc2_opts.asymmetricQuantizeInputs = True
    operators.append(op(1, [3, 4, 5], [6], (BuiltinOptions.FullyConnectedOptions, fc2_opts)))

    # --- Op 2: Softmax ---
    operator_codes.append(OperatorCodeT())
    operator_codes[-1].deprecatedBuiltinCode = BuiltinOperator.SOFTMAX
    sm_opts = SoftmaxOptionsT()
    sm_opts.beta = 1.0
    operators.append(op(2, [6], [7], (BuiltinOptions.SoftmaxOptions, sm_opts)))

    subgraph = SubGraphT()
    subgraph.name = "audio_cmd"
    subgraph.tensors = [
        input_t,
        fc1_w_t,
        fc1_b_t,
        fc1_out_t,
        fc2_w_t,
        fc2_b_t,
        fc2_out_t,
        softmax_out_t,
    ]
    subgraph.inputs = [0]
    subgraph.outputs = [7]
    subgraph.operators = operators

    model = ModelT()
    model.version = 3
    model.operatorCodes = operator_codes
    model.subgraphs = [subgraph]
    model.buffers = buffers
    model.description = "Tiny int8 audio-feature command classifier (heliaAOT fixture)"
    model.metadata = []

    # Serialize with a stable (deterministic) order: fields in schema order.
    from flatbuffers.builder import Builder

    builder = Builder(4096)
    model_offset = model.Pack(builder)
    builder.Finish(model_offset, file_identifier=b"TFL3")
    return bytes(builder.Output())


def compute_golden(model_path, input_values):
    """Run the fixed stimulus through the TFLite reference interpreter.

    heliaAOT embeds this stimulus + expected outputs in the generated test
    case when --test.golden-data points at the npz this function writes.
    Using a fixed stimulus (instead of heliaAOT's per-run random one) keeps
    `make model-aot` byte-reproducible.
    """
    from pathlib import Path

    import numpy as np
    from helia_aot.interpreters import create_interpreter

    stimulus = np.array([input_values], dtype=np.int8)
    interpreter = create_interpreter(Path(model_path))
    interpreter.set_input(stimulus, key=0)
    interpreter.invoke()
    output_index = interpreter.output_indices[0]["index"]
    outputs = interpreter.get_output(key=output_index)

    print(f"stimulus:  {stimulus.tolist()}")
    print(f"golden:    {outputs.tolist()}")
    np.savez("audio_cmd_golden.npz", input_0=stimulus, output_0=outputs)


def main():
    data = build_model()
    with open("audio_cmd_int8.tflite", "wb") as f:
        f.write(data)
    print(f"wrote audio_cmd_int8.tflite ({len(data)} bytes)")
    compute_golden("audio_cmd_int8.tflite", [v - 128 for v in (10, 200, 50, 150, 100, 60, 30, 90)])


if __name__ == "__main__":
    main()
