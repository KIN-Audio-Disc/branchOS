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

- Requantization rounding and `hard_swish`'s `prescale` semantics differ from
  what the header suggests. See `reports/build_status.md`.
- Tensor layout for the stem is NHWC with **H = frequency, W = time**. A
  history buffer stored the other way round compiles, runs, and is wrong.
- `weights_feature` is int8 and cannot be packed to int4. It is the largest
  tensor in the model; the architecture is built around that constraint.
