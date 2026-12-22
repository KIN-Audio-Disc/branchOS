---
kind: contract
---

# DSP engine and backends

Owner decision recorded in this change: **one DSP engine, swappable backends,
RTIC as the only scheduler.** This supersedes the current pattern where
CMSIS-DSP calls and noctilio primitives coexist without a shared contract.
No code, pin or gate is changed by this document.

## Implemented (phase 2)

- **Facade**: `src/dsp_engine.h` / `src/dsp_engine.c` expose one primitive,
  `dsp_engine_gain_stereo_f32(float *interleaved, uint32_t frames, float gain)`.
  `src/audio_player.c` calls it with `s_f32, out_frames, gain`; no direct
  `arm_scale_f32` call remains there.
- **Default backend**: CMSIS (`BRANCHOS_DSP_BACKEND=cmsis`, define
  `BRANCHOS_DSP_BACKEND_CMSIS=1`); the optional noctilio backend is
  `BRANCHOS_DSP_BACKEND=noctilio` (define `BRANCHOS_DSP_BACKEND_NOCTILIO=1`).
  Build-time only: no dispatch, no runtime trial, no state.
- **Golden**: `tests/test_dsp_parity.c` now folds the facade stream into
  FNV-1a alongside CMSIS, noctilio and the scalar reference, over the same 88
  cases; the measured value is `DSP_GAIN_GOLDEN 0x182967fa` with
  `DSP_GAIN_ULP_BOUND 0` and bitwise comparison unchanged.

## Authority

- **Engine**: noctilio's public primitive semantics in
  `kin-engines/noctilio/include/noctilio/noctilio_dsp.h:29-498` (gain, ramp,
  pan, balance, mix, format conversion, FFT/RFFT, windows, biquad, resample,
  pitch, tape) plus named refusals, fixed-instance assertions and goldens.
- **Backend**: the execution of one primitive. Today's backends are
  compile-time C islands: `noctilio/CMakeLists.txt:18-24,159` compiles exactly
  one of `scalar|sse|neon|mve`, all including the same kernel body
  (`src/platform/dsp_kernels.c`), declared as seven `extern` symbols in
  `src/dsp/gain.c:16-33`.
- **Scheduler**: the RTIC hardware tasks (`docs/RTIC_ADR.md`), which call the
  engine facade; they do not own DSP semantics.
- **CMSIS-DSP / CMSIS-NN**: `arm_scale_f32` now sits behind the facade as the
  default backend. The remaining direct vendor calls are not audio-path
  duplicates: `arm_fir_f32` is a **host-only** smoke (`src/cmsis_dsp_smoke.c:36-37`,
  not an image source), `arm_clamp_s8` is a **boot smoke** called at
  `src/main.c:252` from `src/cmsis_nn_smoke.c:18`, and `src/beat_sync.c:89`
  is a hand-rolled autocorrelation, not a CMSIS call.

Noctilio is not compiled in the default image; the optional
`BRANCHOS_DSP_BACKEND=noctilio` build compiles only its gain primitive and
scalar backend verbatim. Noctilio's own architecture forbids CMSIS inside
that library (`noctilio/docs/NOCTILIO_ARCHITECTURE.md:10`); branchOS keeps
CMSIS behind the facade, never inside noctilio. The audio path now has one
entry point and one golden, so it is no longer two uncoordinated calls.

## Primitive consolidation

| Primitive in use | Current call | Engine owner | Backend decision |
|---|---|---|---|
| Volume gain | `dsp_engine_gain_stereo_f32` → `arm_scale_f32` behind the facade | `noctilio_gain_stereo_f32` (`noctilio_dsp.h:29`) | **Admitted**: bitwise parity, golden `0x182967fa`, ULP bound 0 |
| FIR smoke | `arm_fir_f32` (`cmsis_dsp_smoke.c:36-37`) | No identical primitive: noctilio has biquad (`noctilio_dsp.h:240-257`) | **Admitted as distinct CMSIS host smoke**, not an engine primitive; do not call FIR "biquad" |
| INT8 clamp | `arm_clamp_s8` (`cmsis_nn_smoke.c:18`, called at `main.c:252`) | No noctilio equivalent | **Admitted as distinct CMSIS-NN boot smoke**, not an engine primitive; boot check stays |
| Beat correlation | hand-rolled (`beat_sync.c:89`) | FFT/window primitives exist (`noctilio_dsp.h:94-211`) | Not a CMSIS call; re-place on the engine only with a differential golden |
| Decode / pitch / resample | lib-mp3 + CMSIS gain | noctilio owns the primitives; lib-mp3 is the owned MP3 codec C ABI (ADR 0005) | Engine owns semantics; backend choice follows the device profile |

A backend is admitted **per primitive**: golden byte identity, or a named and
reviewed bounded tolerance, otherwise a named refusal. `noctilio` already
demonstrates the honest version of this: `tests/test_simd_parity.c:217-228`
permits a bounded 1e-6 NEON/MVE `mix` difference from fused multiply-add, and
the two decoded hashes are recorded rather than hidden
(`noctilio/CMakeLists.txt:102-110`).

## Gates that must survive a swap

- differential scalar-reference test and golden hash
  (`noctilio/tests/CMakeLists.txt:53-88`, `tests/test_arena.c:85,461`);
- `-ffp-contract=off` determinism (`noctilio/CMakeLists.txt:120`,
  `test_fp_determinism` at `:309-318`);
- fixed-instance `_Static_assert`s (`src/codec/codec.c:74-77`,
  `src/core/arena.c:35-42`) and no-heap/no-stdio device paths;
- RTIC task gating: `make ci`, `make symbols`, `cargo test --locked`;
- leafOS admission rule: byte-identical output before a backend is accepted
  (`leafos/docs/ADR/0001-the-wire-is-the-interface.md:37-38`).

## Sequence

1. **Parity harness first — DONE.** `test_dsp_parity.c` compares CMSIS output,
   the noctilio scalar backend and a scalar reference, primitive by primitive.
2. **Facade second — DONE.** `src/dsp_engine.h` / `.c` expose the admitted
   primitive; the RTIC audio task reaches it through the C audio owner.
   CMSIS survives behind the adapter where it passes parity.
3. **Delete duplicates third.** Remove direct `arm_*` calls and the smoke
   duplicates once their primitives are admitted or explicitly retired.
4. **Rust kernels last, by evidence.** Rust may implement primitives behind
   the same ABI only when the parity gate is green. Expanding Rust is the
   direction; rewriting proven C kernels before the harness exists is not.

No primitive is re-meaning, no op number changes, and no CMSIS source is
edited or repinned by this document.
