# MicroZip-SVDF-600K

Standalone, offline, note-style English speech-to-text for the Ambiq
Apollo510D Lite, built on the vendored `AmbiqAI/ns-cmsis-nn` (heliaCORE) tree
at `../modules/ns-cmsis-nn`.

This is the §12 first milestone of `MicroZip-SVDF-v1.1-BUILD-SPEC.md`: the
600K configuration, built to validate the *system* — frontend, static
scheduler, s4 packing, SVDF state management, CTC decoder, memory accounting
and bit-exact export — before any accuracy work.

```bash
cd python && python3 -m export.build   # regenerate weights, graph, tables, reports
make -C tests/host check               # bit-exactness, decoder, stream, 30-min soak
../microzip/tools/ci_no_alloc.sh       # §0 rule 2 gate
```

## On target

```bash
# build the ASR bridge image (boots straight into the mic test, no creative runtime)
nsx configure --app-dir . --build-dir build/mzasr --frozen
cmake -B build/mzasr -DAP510_ENABLE_MICROZIP_BRIDGE=ON
nsx build --app-dir . --build-dir build/mzasr --frozen

# flash (~4 min for a full 1 MB image; add --full to force every sector)
.venv/bin/python tools/ap510l_flash.py build/mzasr/ap510dl_template.bin

# talk to it
microzip/tools/mic_bridge.py --list-mics
microzip/tools/mic_bridge.py --mic 1 --seconds 15
microzip/tools/mic_bridge.py --wav note.wav        # deterministic replay
microzip/tools/mic_bridge.py --self-test           # host checks, no probe needed
```

Add `-DAP510_RUN_PHASE0=ON` to re-run the ~13-minute feasibility suite; read it
with `make view`.

## State

| | |
|---|---|
| Neural weights | 549.2 KiB (§12 target 500–600 KiB) |
| Biases, scales, weight sums | 43.1 KiB |
| SVDF streaming state | 74.0 KiB |
| Bit-exact vs Python reference | 9/9 kernels, 6/6 end-to-end steps |
| 30-minute soak | 22 500 encoder steps, no state at the rails |
| Phase 0 gate | **358.3 MMAC/s sustained @ 96 MHz** — full model in scope |
| Low-rate interval (§8.3, < 64 ms) | **47.4 ms** on target |
| Live-microphone real-time factor | **0.597**, 0 dropped hops |
| Training | not started; weights are deterministic placeholders |

Read `reports/build_status.md` before trusting any of the above — it lists
exactly which criteria are measured, which are not, and the three deviations
from the spec that are recorded rather than quietly absorbed.

## Architecture, in one paragraph

64-bin fixed-point log-mel + PCEN at 100 Hz → a Conv2D/DepthwiseConv2D/FC stem
that halves both axes to 50 Hz × 80 channels → two Stage-A blocks → a causal
downsampler to 25 Hz × 128 → four Stage-B blocks with staggered SVDF memory
spans → a downsampler to 12.5 Hz × 160 → three Stage-C blocks with int16 SVDF
state → a rank-2 context bridge covering 3.2 s → int4 CTC head over 384
wordpieces and a 3-class endpoint head → CTC prefix beam search with a token
bigram. Each block is depthwise Conv1D → Hard-Swish → **SVDF as the projection**
→ int4 gate → multiply → int4 output projection → residual. The SVDF's
`weights_feature` tensor *is* the dense projection; adding a separate expansion
FC in front of it (as v1.0 did) double-counts the one tensor that cannot be
stored at 4 bits.
