# MicroZip-SVDF — project conventions

The specification is `MicroZip-SVDF-v1.1-BUILD-SPEC.md`. Read it before
changing anything here; the section references scattered through the code
(§4.2, §6.3, …) point into it.

## Non-negotiables

1. **Never invent a kernel name or signature.** Check
   `modules/ns-cmsis-nn/Include/arm_nnfunctions.h` in this repo before every
   new `arm_*` call. The Ambiq wrappers take two contexts and `arm_svdf_s8`
   takes three — upstream CMSIS-NN and LLM memory both get this wrong.
2. **No dynamic allocation in `src/`.** Enforced by `tools/ci_no_alloc.sh`.
3. **The Python integer reference is the authority.** When C and Python
   disagree, Python is right until proven otherwise. Prove it with a golden
   vector, not an argument.
4. **Nothing in `src/model/`, `src/frontend/frontend_tables.*` or
   `src/decoder/tokenizer.*` is hand-edited** — it is generated. Change
   `python/` and re-run the exporter.

## Layout

```
python/model/      architecture (the single source of truth for shapes)
python/intref/     NumPy integer reference — bit-exact twin of src/
python/export/     weight generation, C emission, report generation
python/tokenizer/  vocabulary and token bigram
src/frontend/      DC block, integer FFT, mel, PCEN
src/executor/      static schedule, buffers, kernel glue
src/model/         GENERATED weights, quant params, graph
src/decoder/       CTC prefix beam, bigram, endpointer, formatting
src/app/           audio ring and the service loop
tests/host/        bit-exactness, decoder, stream and soak — no target needed
tools/             CI grep, disassembly backend check
reports/           phase 0 status, memory and operator reports
```

## Workflow

```bash
cd microzip/python && python3 -m export.build     # regenerate model + reports
make -C microzip/tests/host check                 # all host tests
microzip/tools/ci_no_alloc.sh                     # allocation gate
microzip/tools/check_disasm.sh <elf>              # MVE backend check, on target
```

Changing a shape means editing `python/model/config.py` and re-running the
exporter — never editing a generated header to match.

## Where the sharp edges are

- **The host tests build the C kernels; the target builds Helium.** Where the
  two paths disagree, no amount of host bit-exactness proves anything. The
  known case is the weight-sum / kernel-sum buffers: under `ARM_MATH_MVEI`,
  `arm_convolve_s8`, `arm_depthwise_conv_s8_opt` and `arm_svdf_s8` add a
  caller-supplied int32 buffer *instead of* the bias, while the C path adds the
  bias and ignores the buffer. Those buffers are generated, live in NVM, and
  must never be scratch — `tests/host/test_weight_sums.c` checks the convention
  and `mz_executor_init()` refuses to start without them. Before adding any
  kernel call, grep its source for `ARM_MATH_MVEI` and check what the two paths
  do differently.
- Requantization rounding and `hard_swish`'s `prescale` semantics differ from
  what the header suggests. See `reports/build_status.md`.
- Tensor layout for the stem is NHWC with **H = frequency, W = time**. A
  history buffer stored the other way round compiles, runs, and is wrong.
- `weights_feature` is int8 and cannot be packed to int4. It is the largest
  tensor in the model; the architecture is built around that constraint.
