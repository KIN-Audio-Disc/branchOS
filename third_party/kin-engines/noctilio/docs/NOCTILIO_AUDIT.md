# Noctilio — architectural audit & refactor roadmap

Date: 2026-08-16. Five independent reviewers (god-file decomposition, duplication,
API surface, DSP content, build/tests/tooling) read the whole library. This file is
the **contract of record** for the refactor: every finding below was verified with a
`file:line` citation or a grep census. Read `NOCTILIO_ARCHITECTURE.md` for the design
decisions this audit preserves — nothing here changes a settled ADR decision.

Baseline at audit start: **9,362 LOC** C (src+include+tests+tools), **5,452 LOC** Swift,
22 CTest executables, all green (scalar) + SSE parity green.

> **Post-audit change, 2026-10-23:** worklist P1.2 deleted the voice subsystem
> (I2, and the voice part of D5) rather than wiring it — see the `I2-R` / `D5-R`
> resolution rows below. The audit-start figures above are history, not current
> state: the suite has grown a great deal since 2026-08-16 (it is 31 CTest
> entries in the `host-debug` lane today, and two of those are the voice tests
> this change removes, 31 ← 33). Findings below are left exactly as recorded at
> audit time.

---

## 1. Integrity defects — feature advertised but absent, or actively wrong

| # | Finding | Evidence |
|---|---------|----------|
| I1 | **Tape speed/pitch/rate knobs are inert.** `track.rate`, `track.pitch_semitones`, `bus.speed`, `bus.pitch_semitones`, `speed_pitch_linked` are settable, stored, and never read by the render path. `noctilio_process` never resamples. `set_rate(0.5)` returns OK and plays 1.0×. The Swift `SpeedKnobView` fronts a dead control. No test asserts any audible effect. | `mixer.c:295-314`, `mixer.c:400-428`; render path `mixer.c:432-541` reads only volume/pan; `src/dsp/resample.c` referenced only by `pitch.c` + tests |
| I2 | **Voice subsystem cannot reach the output.** `noctilio_process` never touches `g_voice`; the file docstring claiming it "combines tracks, voices, and bus" is false. Inside the unwired module: envelope is linear despite "exponential" comments, `decay_s` never used, 48 kHz hardcoded against a configurable rate, `set_filter` zeroes a live envelope coefficient as a side effect, and no filter is applied. | `mixer.c:3` vs `mixer.c:432-541`; `voice.c:25,58` (`__attribute__((unused))`), `voice.c:38,48,71-76,247-253` |
| I2-R | *Resolution 2026-10-23 (recorded, not a rewrite of the finding above):* **the subsystem was deleted, not wired** (worklist P1.2). There was no synthesis code to reach the output with — no oscillator, phase accumulator, wavetable, sample read or per-sample envelope advance existed. `src/core/voice.{c,h}` and the two voice tests are gone; the `voice.c` line references above cite a file that no longer exists and are kept as the audit-time evidence. | `git log` worklist P1.2; `docs/NOCTILIO_ARCHITECTURE.md` → *Still open* |
| I3 | **`noctilio_meta_read` is declared and never defined** — a latent unresolved-symbol trap for any consumer. | `noctilio.h:523`; zero other hits repo-wide |
| I4 | **rfft trio is a false contract.** Header promises packed `N+2` floats; implementation writes a full complex `2N` spectrum; `rfft_shift` operates on a layout nothing produces; `rfft_inverse` mallocs per call. No caller, no test. | `noctilio.h:321-352` vs `fft.c:135-178` |
| I5 | **Kaiser window is mathematically wrong** — the `I0(β)` denominator is a sum of the truncated series evaluated at unrelated points. Reachable through `noctilio_spectro_init`, and excluded from `test_window.c`'s type array. | `window.c:48-67`; `test_window.c:56-63` |
| I6 | **`codec_ctx` pointer leaks** through the copyable `noctilio_track_t` returned by `track_get_state`. | `noctilio_types.h:82` |
| I7 | **`pan` fields are semantically balance** — the exact naming trap that produced the −6.02 dB incident behind ADR decision 11. | `noctilio_types.h:173`, `bus.c:246-250` |
| I8 | **Three gain unit systems**: track dB, bus linear (`gain_linear`), voice unitless; `bus_set_volume` takes dB while `bus_get` returns linear. | `noctilio_types.h:78,172`, `mixer.c:430-436` |
| I9 | **`ERR_PARAM` does quadruple duty**: bad argument / engine-not-initialised / track-has-no-source / wrong-state. `ERR_UNDERFLOW` has zero uses. `note_on` returns a `-1` sentinel in an `err_t` library. | `noctilio_types.h:224-232`, `mixer.c:190-234`, `decode.c:155`, `voice.c:167` |
| I10 | **WAV decode hardwires 48 kHz/stereo** and zeroes metadata, so a 44.1 kHz file gets a wrong length and wrong pacing through the track layer. | `decode.c:111-118`, `mixer.c:180-182` |
| I11 | **No denormal defence** anywhere (no FTZ, no state saturation). TDF2 tails and ring sums can decay into denormal range and stall on SSE/M55. NaN magnitudes reach a UB `float→uint8` cast in the tile encoder. | grep: zero `FTZ`/`FLT_MIN` hits; `spectro.c:111-117` |

## 2. Structural duplication — LOC that buys nothing

| # | Duplication | Collapse |
|---|-------------|----------|
| D1 | **Four SIMD backends restate one algorithm** (815 LOC). The scalar tail is duplicated verbatim inside each vector backend (~180 LOC); pan/balance loops are byte-identical to the gain loop modulo the gain vector; `gain_ramp` is scalar in all four by design; NEON↔MVE are ~80% the same text. Only ~10 intrinsics differ per backend. Scalar uses `M_PI/4`, vector backends hardcode `3.14159265f`. | One `dsp_kernels.c` + ~40-line intrinsic shim per backend → **~425 LOC** |
| D2 | **The STFT column kernel exists twice** — `run_level_push` vs `noc_refine_run` differ only in PCM source (fed ring vs callback) and tile sink (cache vs callback). Same dB→u8 encode, same window reference, same tail-row zeroing, all written twice. The ADR's headline invariant ("identical u8 values at every tier") is enforced **only by two comments agreeing**. | One column producer + shared encode → **−110** |
| D3 | **mixer.c is a god-file with a split-brain bus**: bus *state* lives in mixer, bus *processing* in bus.c, kept in sync by two comment-only protocols (`audio_reinit` on limiter change, lazy `g_eq.valid`). | `engine.c` / `track.c` / `crossfade.c` / bus setters→`bus.c` / render-only `mixer.c` (541 → five ≤180-line files) |
| D4 | **Codec defines two different `struct noctilio_codec_ctx` layouts**, one per TU, behind one public opaque type; `detect_codec` is a 37-line goto ladder. | one `codec.c` + table-driven detection → **−45** |
| D5 | **Dead scaffolding, self-marked or provably unread**: mixer double buffer (`mix_buf_b`, `write_to_a` — allocated/freed, never read, phantom NOMEM branch), `noc_ring_has` (zero callers), voice `env_tick`/`env_reset` (`__attribute__((unused))`). | **−75 LOC, −1 malloc, −½ scratch RAM** |
| D5-R | *Resolution 2026-10-23:* the voice half of this finding is moot — `src/core/voice.c` and its `env_tick`/`env_reset` are deleted with the whole subsystem (worklist P1.2, −689 LOC). The mixer/ring halves were closed in Phase 1. | `docs/NOCTILIO_WORKLIST.md` P1.2 |
| D6 | **Micro-helpers restated**: 12 clamp ladders, `db_to_linear` twice, `M_PI` fallback in five files, `bins_used` tail idiom four times. | `noc_clampf` / `noc_db_to_linear` / one `M_PI` in `noctilio_internal.h` → **−70…−90** |
| D7 | **Public headers carry a second copy of the architecture essay** (tiles header repeats the ADR strategy, and already disagrees with it on hop direction). | essay → ADR only → **−90** header LOC |
| D8 | **Swift app carries a second tile engine**: `StandInTileProvider.swift` (372 LOC: hand-rolled FFT, mirrored pyramid geometry, LRU cache) whose own header says "DELETE WHEN NoctilioTileProvider LANDS"; plus `SelfTest.swift` (1,154 LOC) re-testing the C library through it. | **−1,526 Swift LOC**, ends dual maintenance |

## 3. Missing gates — why none of the above was caught

| # | Gate | Why it matters |
|---|------|----------------|
| G1 | **`host-neon` preset** — none exists. The backend that shipped the entire interleaved-layout bug class is built only when someone hand-writes the define. | The ADR lesson arose from a neon build "that had never been compiled before" |
| G2 | **MVE compile gate + truthful flags** — `CMakeLists.txt:67-68` claims `-mfpu=auto` arms MVE; the toolchain never sets it. Verified 2026-08-16: `-mcpu=cortex-m55 -mfloat-abi=hard` alone *does* emit MVE (`vmul.f32 q0`), so the build is fine and the comment is wrong. Zero runtime coverage remains (no QEMU, tests skip when cross-compiling). | A false explanation is how the next contributor breaks it |
| G3 | **Refine-vs-pyramid differential test** — refine tiles are never compared byte-for-byte with pyramid tiles at identical fft/hop. | The invariant D2 depends on is currently unasserted |
| G4 | **Golden spectro tiles** — all spectro tests are analytic (expectations recomputed against the current implementation), so generator + test can drift together and stay green. Gyrfalcon already has golden frames; noctilio has none. | Pins window/encoding history |
| G5 | **`test_mix` is the last 1-frame-class test** (1–2 frame buffers: the vector loop never executes). `test_codec` asserts only frame 0 of a one-second decode. `spectro_bench` prints "DOES NOT MATCH" for its own 4/3-prediction check and still exits 0. | The documented "green means the assertions were true, not that the code is right" failure mode |

## 4. Power-ups that ride machinery already present

| # | Opportunity | Cost |
|---|-------------|------|
| P1 | **Packed real FFT** — `rfft_forward` zero-pads a real signal into a complex FFT, doing 2× the butterflies and 2× the scratch for the answer the tile engine re-derives millions of times. | ~35 LOC; halves the dominant compute of the whole engine and discounts the phase vocoder |
| P2 | **Waveform peaks/RMS accumulators** on the existing per-level mono rings — retires the planned multi-resolution waveform mip (the pyramid *is* that mip; it just doesn't record amplitude). | ~30 LOC |
| P3 | **Stereo correlation / mono-compatibility** in the bus pass. | ~25 LOC |
| P4 | **Loudness / true-peak metering** from the same running sums. | ~40 LOC |
| P5 | **Streaming phase vocoder** — the spectro engine already solved the hard parts (plans, per-level rings, hop gating). Needs periodic windows, an OLA accumulator, per-bin phase state. | ~250–350 LOC; makes independent pitch real |

---

## 5. Roadmap — execution order

Serialized: one writer owns `noctilio/` at a time; each phase ends with the host gates
green (`cmake --preset host-debug` + build + `ctest`, plus `host-sse`, plus `host-neon`
once it exists) and an orchestrator commit.

| Phase | Content | Exit gate |
|-------|---------|-----------|
| **0 Armor** | G1 `host-neon` presets; G2 truthful MVE comment + compile gate; G3 differential refine≡pyramid test; G4 golden tile; G5 `test_mix` frames, `test_codec` full decode, bench exit code; build residue (dead `host.cmake`, dup defines, unrestored `CMAKE_REQUIRED_FLAGS`) | new gates fail if the invariant breaks |
| **1 Scrape** | I3, I4 (delete/privatize), I5 fix, D5, D6, dead enum/config fields, CMake residue | suite green, ~250 LOC gone |
| **2 Consolidate tests** | 22 → 15 executables, zero assertions lost | same coverage, fewer binaries |
| **3 API** | Domain headers (`types`/`dsp`/`playback`/`codec`/`tiles` + umbrella), I6–I9, I2 voice privatization, D7 | headers 1111 → ~815, public fns 88 → ~70 |
| **4 Internals** | D3 mixer split + bus ownership, D4 codec merge, D1 SIMD kernels+shims | 815 → ~425 backend LOC; parity green ×4 backends |
| **5 Wire + power** | I1 track rate via persistent resampler, P1 packed rFFT, D2 STFT column merge, P2–P4 accumulators, I11 denormal/NaN, I10 codec header parse | new features gated by new tests |
| **6 Swift** | D8 StandInTileProvider deletion, SelfTest trim, WaveformEnvelope push-down (P2 consumer) | app builds, tile path unchanged |

Non-goals this pass: independent pitch shift (P5 lands after P1), device tile-geometry
change, Pro-tier 192 kHz work.

---

## 6. Execution status

Phases 0–6 and 8 are landed. Phase 7 (phase vocoder) and Phase 9 (device
profile) are covered in their own sections below as they land.

| Phase | Commit subject | Result |
|-------|----------------|--------|
| 0 Armor | "Phase 0 armor" | `host-neon` presets, host-runnable MVE compile gate, committed golden tile, refine-vs-pyramid differential test, `spectro_bench --gate`. Found the tier invariant to be genuinely false (±1 LSB). |
| 1 Scrape | "Phase 1 scrape" | −116 LOC. Kaiser window was mathematically wrong; `rfft_*` was a false contract; `meta_read` was declared and never defined; phantom double-buffer removed. |
| 2 Tests | "Phase 2" | 25 → 19 executables, 42 → 58 assertions in the primitives merge; the last 1-frame test widened to reach the vector path. |
| 3a Headers | "Phase 3a" | `noctilio.h` 502 → 19 lines; 82 → 72 public symbols (exactly the voice group, which cannot reach the output). *(Follow-up 2026-10-23: the voice group was then deleted outright — worklist P1.2, −689 LOC — so the public surface lost those 10 permanently rather than merely privatising them.)* |
| 3b Semantics | "Phase 3b" | `pan`→`balance`, `gain_dB`, `ERR_STATE`, track state is a copyable value. |
| 4a Split | "Phase 4a" | `mixer.c` 509 → 124; bus state and processing in one file; two `codec_ctx` layouts merged. |
| 4b SIMD | "Phase 4b" | 819 → 504 LOC, one kernel source + shims; parity green, eps untouched. |
| 5a Wire | "Phase 5a" | **Tape controls are real** (measured: 2048 outputs consume 1024/2048/4096 input at 0.5/1.0/2.0×); WAV metadata truthful; denormals and non-finite magnitudes handled. |
| 5b Column | "Phase 5b" | STFT column kernel single-sourced; the tier invariant is now gated by strict `memcmp`. |
| 6 Swift | "Phase 6" | `StandInTileProvider` deleted (372 LOC); `SelfTest` 1,154 → 133 LOC against live C values. |
| 8 Waveform | "Phase 8" | Waveform lane pages `noctilio_spectro_peaks`; NOT_FOUND renders unknown, never silence. **Did not reduce LOC** (+41) — the gain is one implementation instead of two and 646 KB of load-time RAM gone. |
| 7 Vocoder | "Phase 7" | Streaming OLA phase vocoder: independent pitch shift, 0.46% accurate at +7 (the render-path figure) and 0.23% at -7, but 1.45% at -12 — the worst case, and the reason the old "within 0.5% at ±7/±12" line was corrected; bit-exact chunking, documented 1536-sample latency. `test_pitch_integrity` rewritten from a stub contract into 13 behaviour tests. |
| 7b Wire | "Phase 7b" | Pitch reaches the render path; `track_set_pitch` / unlinked `bus_set_pitch` return OK. Pre-latency cursor contract written into the header and pinned by a test. |
| 9 Device | "Phase 9" | Footprint measured, `noctilio_spectro_footprint()` + `sram_budget_bytes` enforcement. **P5 closed with a finding**: the ADR's staging model was exactly right but its totals understated by ~20%, no 3-tier config fits ~190 KiB (D1024 needs 353.5 KB), so 64×128 tile geometry is **required**. |

### Known losses, recorded deliberately

- Phase 6 deleted ~60% of the Swift `SelfTest`, which was **app-logic** coverage
  (WAV decode/upmix/reject, envelope mip, TimelineModel math, offscreen render),
  not C re-testing. Nothing replaces it yet.
- Phase 8 left a raw-PCM direct path for visible spans under 16,384 frames,
  because `noctilio_spectro_peaks` exposes one (min,max) per whole tile. Per-column
  peaks would retire the last PCM retention and the sub-tile gap.
- `spectro_bench_gate` (the 4/3 cost-model gate) is timing normalised and was
  once failed by a fully parallel suite run while passing in isolation. It now
  holds the serial lane (`RUN_SERIAL`) and additionally gates absolute
  real-time headroom on the 5-tier config (ceiling 0.5; Debug+ASan baseline
  0.238, Release 0.012), so a uniform 3x slowdown can no longer pass behind a
  healthy ratio.
- Device tile geometry: measured, not yet changed. The 64×128 option is now
  *required* by the budget math rather than an open question, but the format
  change itself is not started.
- Pro-tier 192 kHz sizing and the NCO/DMA recalc path are untouched.

