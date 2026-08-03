# Models

Checked-in model fixtures for the firmware's on-device AI path.

| File | Purpose |
|---|---|
| `audio_cmd_int8.tflite` | Tiny int8 audio-feature command classifier (8 features -> 2 FC layers -> softmax, 4 classes). Exercises the heliaAOT pipeline end to end. |
| `audio_cmd_golden.npz` | Fixed stimulus (`input_0`) + reference-interpreter outputs (`output_0`) for the model. Passed to heliaAOT via `--test.golden-data` so the generated test case is deterministic. |
| `generate_audio_cmd_model.py` | Reproducible builder for both files (flatbuffer schema API + heliaAOT's LiteRT interpreter; no TensorFlow). |

## What this model is for

`audio_cmd_int8.tflite` is not a production model. It is a deterministic
fixture that proves the whole AOT deployment chain on this template:

1. `.tflite` (int8, fully-quantized) -> `helia-aot convert` -> static C module
   (`modules/audio_cmd_aot/`)
2. The generated module is compiled into the firmware with the vendored
   ns-cmsis-nn kernels (`nsx::cmsis_nn`) and smoke-tested at boot.
3. The same generated module runs on the host test suite, where the
   embedded golden-data test case (`aot_test_case_run`) verifies outputs.

The features are plain integers (0-255, int8-biased by zero point -128) so
the network's arithmetic is reviewable by hand and immune to training-data
provenance questions.

## Regenerating the model

`make model-aot` runs the full deterministic pipeline: rebuild the fixture
and golden data from `generate_audio_cmd_model.py`, then compile to
`modules/audio_cmd_aot/` with heliaAOT pinned at v0.18.0. Output is
byte-identical across runs (the golden-data npz replaces heliaAOT's per-run
random stimulus). Requires network on first run (uv fetches the tool).

## Adding a real model

Drop any int8 `.tflite` in this directory and run

```sh
make model-aot AOT_MODEL=models/<your-model>.tflite AOT_MODULE_NAME=<name>
```

then link `nsx::<name>` in `CMakeLists.txt` the same way `nsx::audio_cmd_aot`
is wired. Keep the generated module checked in — the firmware build must not
depend on the Python toolchain.
