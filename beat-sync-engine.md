# Beat-Sync Engine — KIN

Technical specification for real-time beat-synchronized track transitions on the Apollo510 SoC.

**Status:** Draft
**Target:** Apollo510D Lite (Cortex-M55, MVE/Helium, 2MB SRAM, 64MB PSRAM)
**Dependencies:** CMSIS-DSP, heliaCORE, FreeRTOS
**Author:** Andreas Abbaszadeh
**Last updated:** 2026-08-07

---

## 1. Overview

The beat-sync engine enables seamless transitions between two audio tracks on KIN by automatically detecting tempo, aligning beat grids, time-stretching the incoming track, and crossfading at musically coherent boundaries. The entire pipeline runs on-device with no cloud or phone dependency.

### Design goals

- Real-time beat tracking with <10ms jitter on the active track
- Tempo-matched transitions within ±15% BPM range without audible artifacts
- Phase-aligned crossfade at bar or half-bar boundaries
- Total SRAM budget under 200KB (excluding audio decode buffers)
- Per-frame compute budget under 2ms at 192 MHz (leaving headroom for codec, display, BLE)

### Non-goals (v1)

- Harmonic mixing / key detection
- Downbeat-aware transitions (bar-level alignment)
- User-adjustable crossfade curves or manual beat nudging
- Support for time signatures other than 4/4

---

## 2. Pipeline architecture

```
┌──────────────────────────────────────────────────────────────┐
│                                                              │
│  TRACK A (playing)           TRACK B (queued)                │
│  ──────────────              ──────────────                  │
│  Codec decode ──┐            Codec decode ──┐                │
│                 │                           │                │
│           ┌─────▼──────┐             ┌──────▼───────┐        │
│           │ PLP Beat   │             │ Pre-analysis │        │
│           │ Tracker    │             │ (offline BPM │        │
│           │ (live)     │             │  + beat grid)│        │
│           └─────┬──────┘             └──────┬───────┘        │
│                 │ bpm_a, phase_a            │ bpm_b, grid_b  │
│                 │                           │                │
│                 │                    ┌──────▼───────┐        │
│                 │                    │ WSOLA Time   │        │
│                 │                    │ Stretch      │        │
│                 │                    │ ratio=a/b    │        │
│                 │                    └──────┬───────┘        │
│                 │                           │                │
│                 │                    ┌──────▼───────┐        │
│                 │                    │ Phase Offset │        │
│                 │                    │ (beat align) │        │
│                 │                    └──────┬───────┘        │
│                 │                           │                │
│           ┌─────▼───────────────────────────▼──────┐         │
│           │         Crossfade Mixer                │         │
│           │    equal-power cos²/sin² ramp           │         │
│           │    over N beats (configurable)          │         │
│           └─────────────────┬──────────────────────┘         │
│                             │                                │
│                       ┌─────▼─────┐                          │
│                       │  I2S DAC  │                          │
│                       └───────────┘                          │
│                                                              │
└──────────────────────────────────────────────────────────────┘
```

---

## 3. Beat detection (PLP tracker)

### Algorithm

Predominant Local Pulse, adapted for real-time causal operation per Meier et al. (TISMIR 2024).

### Signal chain

1. **Framing:** 2048-sample window, 1024-sample hop (50% overlap, ~23ms per frame at 44.1 kHz)
2. **STFT:** `arm_rfft_fast_f32`, 2048-point. Hann window precomputed at init.
3. **Onset novelty:** Half-wave rectified spectral flux — magnitude difference between consecutive frames, positive values only, summed across bins.
4. **Novelty buffer:** Circular buffer, 350 frames (~8 seconds). Stores recent onset history for kernel matching.
5. **PLP kernel bank:** 141 half-cosine kernels covering 60–200 BPM in 1 BPM steps. Each kernel is a windowed cosine at the corresponding period. The dot product between a kernel and the novelty buffer measures pulse strength at that tempo.
6. **Tempo selection:** Kernel with highest dot product wins. IIR smoothing (α=0.85) prevents frame-to-frame jitter. Tempo update runs every 8 frames (~185ms) to save cycles.
7. **Phase-locked loop:** Advances a phase accumulator by 1 per frame. When a strong onset lands within ±3 frames of the expected beat, the phase snaps to it. Phase wrap triggers a beat event.
8. **Beat prediction:** Right half of the winning kernel extrapolates the pulse forward, giving `next_beat_sec` with zero additional latency.

### Onset function alternatives

Spectral flux is the default. For non-percussive music, swap in one of:

| Function | Strengths | Cost |
|---|---|---|
| Spectral flux | Clear transients, drums, most pop/electronic | Cheapest: 1 subtract + HWR per bin |
| High Frequency Content (HFC) | Better for bright onsets, hi-hats, cymbals | Weighted sum of upper bins |
| Complex domain | Phase-sensitive, catches soft melodic onsets | Needs complex STFT output, ~2x cost |

The onset function is a single swappable function pointer in the API. No structural changes needed.

### Tempo doubling guard

The PLP approach is susceptible to 2× / 0.5× ambiguity (detecting 80 BPM as 160 or vice versa). Mitigation:

```
if (abs(new_bpm / current_bpm - 2.0) < 0.1 ||
    abs(new_bpm / current_bpm - 0.5) < 0.1) {
    // Only accept if salience exceeds current by >40%
    if (new_salience < 1.4 * current_salience) {
        new_bpm = current_bpm;  // reject octave jump
    }
}
```

### Memory

| Component | Size |
|---|---|
| FFT buffers (window, in, out, mag×2) | ~24 KB |
| Novelty circular buffer | 1.4 KB |
| Kernel bank (141 × ~172 floats avg) | ~96 KB |
| Tempo salience array | 0.6 KB |
| **Total** | **~122 KB** |

### Performance

| Operation | Time (M55 @ 192 MHz, MVE) |
|---|---|
| FFT 2048-point f32 | ~0.15 ms |
| Magnitude spectrum | ~0.02 ms |
| Spectral flux | ~0.01 ms |
| Kernel bank (141 tempi, every 8th frame) | ~0.20 ms |
| Phase tracking | ~0.001 ms |
| **Total per frame** | **~0.4 ms** (< 2% of 23ms budget) |

### Optimization paths

- **Reduce kernel count:** 2 BPM steps → 71 tempi, halves kernel bank time.
- **Linearize buffer reads:** Copy relevant novelty window to contiguous scratch before running kernels. Avoids modular indexing in inner loop.
- **f16 mode:** Switch to `arm_rfft_fast_f16` and `arm_dot_prod_f16`. Halves memory, doubles MVE throughput (16 × f16 per 128-bit vector vs 4 × f32).
- **`arm_dot_prod_f32`:** Replace manual dot product loop. Auto-vectorizes to VFMA on MVE.

---

## 4. Pre-analysis (Track B)

Track B's BPM and beat grid are computed before the transition starts, not in real-time. Two strategies:

### A. Metadata BPM

If the audio file carries a BPM tag (ID3, Vorbis comment), trust it. Most DAW exports and streaming catalogs include this. No compute cost.

### B. Offline PLP pass

Run the same PLP tracker on Track B's audio from flash in a fast buffer pass (non-real-time). At 44.1 kHz with no I2S timing constraint, this processes the first 10 seconds of audio in ~50ms on the M55. Sufficient to get a stable BPM estimate.

### Beat grid construction

Once BPM is known, the beat grid is a simple arithmetic sequence:

```
beat[n] = first_beat_offset + n * (60.0 / bpm)
```

The `first_beat_offset` is found by scanning the first few seconds of novelty curve for the strongest onset that aligns with the detected period. This anchors the grid to the actual downbeat of the track.

---

## 5. Time-stretching (WSOLA)

Waveform Similarity Overlap-Add. Time-domain algorithm — no additional FFT required.

### Principle

To change playback speed without pitch shift: read overlapping segments from the source, find the best alignment point within a search window using cross-correlation, then overlap-add the segments at the new output rate.

### Parameters

| Parameter | Value | Rationale |
|---|---|---|
| Segment length | 2048 samples (~46ms) | Roughly one beat period at 150 BPM. Long enough to preserve pitch, short enough for transient fidelity. |
| Overlap | 50% (1024 samples) | Standard for WSOLA. |
| Search window | ±512 samples (~±11ms) | Limits the maximum phase offset per segment. Covers ±15% tempo change. |
| Stretch ratio | `bpm_a / bpm_b` | Matches Track B's tempo to Track A. |

### Algorithm (per output segment)

1. Compute the ideal read position in source: `src_pos += segment_length * stretch_ratio`
2. Within `[src_pos - search_window, src_pos + search_window]`, find the offset that maximizes cross-correlation with the previous output segment's tail.
3. Extract the segment at the best offset.
4. Apply a Hann fade-in/fade-out to the overlap region.
5. Overlap-add with the previous segment.
6. Output the non-overlapping portion.

### Cross-correlation

The search step uses `arm_correlate_f32` on the overlap region (~1024 samples) against candidates in the search window (~1024 search positions). This is the most expensive operation in WSOLA.

Optimization: downsample the correlation to every 4th sample (256 candidates), then refine around the peak at full resolution. Reduces cost by ~4× with negligible quality loss.

### Quality notes

- WSOLA handles ±15% tempo change cleanly. Beyond that, artifacts become audible (phase smearing on sustained tones).
- For KIN's use case (DJ-style transitions), ±15% covers the vast majority of transitions. A 120 BPM track can match anything from 102–138 BPM.
- If both tracks are too far apart (>15% difference), the engine should skip tempo matching and do a straight crossfade instead, or notify the user.

### Memory

| Component | Size |
|---|---|
| Source read buffer | 8 KB (2048 × f32) |
| Previous output tail | 4 KB (1024 × f32) |
| Search scratch buffer | 8 KB |
| **Total** | **~20 KB** |

---

## 6. Phase alignment

After time-stretching Track B to match Track A's BPM, the beat grids may still be offset (e.g. Track A's beat lands 150ms before Track B's). This offset must be corrected so beats coincide during the crossfade.

### Calculation

```
offset = beat_a_next - beat_b_first_after_stretch
offset_samples = offset * SAMPLE_RATE
```

If `offset > 0`: delay Track B's playback start by `offset_samples`.
If `offset < 0`: advance Track B's read pointer by `|offset_samples|`.

This is computed once when the transition is triggered, not per-frame.

### Beat grid snap

Snap the offset to the nearest whole beat to avoid landing between beats:

```
beat_period = 60.0 / bpm_a
offset_snapped = round(offset / beat_period) * beat_period
```

---

## 7. Crossfade mixer

### Curve

Equal-power crossfade using complementary cosine curves:

```
gain_a = cos(π/2 * t)²    // fade out
gain_b = sin(π/2 * t)²    // fade in
```

Where `t` ramps from 0.0 to 1.0 over the crossfade duration.

This maintains constant perceived loudness through the transition, unlike a linear crossfade which dips in the middle.

### Duration

Default: 8 beats (2 bars at 4/4). Configurable from 4–16 beats.

At 120 BPM, 8 beats = 4 seconds. The `t` parameter advances by `1 / (crossfade_beats * beat_period_samples)` per output sample.

### Implementation

Per output sample during crossfade:

```c
output[i] = gain_a * track_a[i] + gain_b * track_b[i];
```

Vectorized: `arm_scale_f32` for gain application, `arm_add_f32` for mixing. Cost is negligible — two multiply-accumulates per sample.

### Transition trigger

The crossfade begins N beats before Track A's end (or at a user-triggered point). The engine needs to know Track A's remaining duration to auto-trigger, which requires either:
- File duration metadata (available from codec header)
- A silence/fade detector near the end of the file

For v1, use file duration: `trigger_time = duration_a - crossfade_duration - pre_roll` where `pre_roll` is ~2 seconds for Track B's WSOLA to stabilize.

---

## 8. FreeRTOS task architecture

```
Task               Priority   Stack    Rate
─────────────────────────────────────────────
audio_decode_a     6          4 KB     Continuous (DMA-driven)
audio_decode_b     6          4 KB     Continuous (DMA-driven)
beat_tracker       5          4 KB     Every HOP_SIZE samples (~23ms)
wsola_stretch      5          4 KB     Every segment output (~23ms)
crossfade_mix      7          2 KB     Every audio output buffer (~5ms)
transition_ctrl    3          2 KB     Event-driven (beat events)
```

### Data flow

- Codec tasks decode PCM into ring buffers (one per track).
- Beat tracker reads from Track A's ring buffer, outputs beat events to a queue.
- WSOLA reads from Track B's ring buffer, writes tempo-matched PCM to a stretch output buffer.
- Crossfade mixer reads from Track A's ring buffer and WSOLA's output buffer, writes to the I2S DMA buffer.
- Transition controller subscribes to beat events and manages the state machine (idle → pre-roll → crossfading → post-fade).

### Synchronization

- Ring buffers are lock-free SPSC (single-producer, single-consumer). No mutexes in the audio path.
- Beat events use a FreeRTOS queue (depth 4). Dropped events are acceptable — the phase-locked loop recovers within one beat.
- The transition controller communicates with the mixer via a shared atomic state struct (current gain_a, gain_b, active flags).

---

## 9. State machine

```
         ┌──────────────────────────────────────┐
         │                                      │
         ▼                                      │
    ┌─────────┐   trigger    ┌──────────┐       │
    │  IDLE   │ ──────────▶  │ PRE-ROLL │       │
    │         │              │          │       │
    └─────────┘              └────┬─────┘       │
                                  │              │
                          Track B analyzed,      │
                          WSOLA stabilized       │
                                  │              │
                            ┌─────▼──────┐       │
                            │ CROSSFADE  │       │
                            │            │       │
                            └─────┬──────┘       │
                                  │              │
                         t reaches 1.0           │
                                  │              │
                            ┌─────▼──────┐       │
                            │ POST-FADE  │       │
                            │ (cleanup)  │ ──────┘
                            └────────────┘
                             Track B becomes
                             new Track A
```

### IDLE
Single track playing. Beat tracker runs on Track A. No WSOLA. No mixer overhead (pass-through).

### PRE-ROLL
Triggered by auto-timer or user action. Track B begins decoding and pre-analysis. WSOLA starts processing but output is not mixed yet. Lasts ~2 seconds (enough for WSOLA to fill its search buffer and stabilize). Phase alignment is computed. Transition to CROSSFADE on the next beat boundary after pre-roll completes.

### CROSSFADE
Both tracks mixed with ramping gains. Beat tracker continues on Track A to maintain phase lock. Lasts N beats (default 8). Transition to POST-FADE when `t >= 1.0`.

### POST-FADE
Track A stops decoding. Track B becomes the new Track A. Beat tracker switches to the new track (or was already running on it during crossfade). WSOLA is torn down. State returns to IDLE. The old Track B slot is now free for the next queued track.

---

## 10. Memory budget summary

| Component | SRAM | PSRAM |
|---|---|---|
| PLP beat tracker | 122 KB | — |
| WSOLA time-stretcher | 20 KB | — |
| Crossfade mixer | 8 KB | — |
| Transition controller | 1 KB | — |
| Track A ring buffer | 16 KB | — |
| Track B ring buffer | 16 KB | — |
| WSOLA output buffer | 8 KB | — |
| I2S DMA double buffer | 8 KB | — |
| **Subtotal (SRAM)** | **~199 KB** | |
| Audio file decode cache | — | ~512 KB |
| Track B pre-analysis buffer | — | ~256 KB |
| **Subtotal (PSRAM)** | | **~768 KB** |

Fits within 2MB SRAM with ample headroom for codec, display (LVGL), BLE stack, and FreeRTOS heap.

---

## 11. Limitations and future work

### v1 limitations

- **4/4 only.** No meter detection. Tracks in 3/4, 6/8, or odd meters will get incorrect beat grids. Acceptable for the vast majority of popular music.
- **No downbeat tracking.** Crossfades align at beat boundaries, not bar boundaries. A transition might start on beat 3 of a bar. For most listeners this is imperceptible, but a DJ would notice.
- **No harmonic mixing.** No key detection or pitch adjustment for harmonic compatibility.
- **±15% tempo range.** Tracks differing by more than ~20 BPM fall outside WSOLA's clean range. Fallback is a straight crossfade without tempo matching.

### v2 candidates

- **BeatNet CRNN front-end.** Replace PLP onset function with a quantized CRNN via heliaCORE for better downbeat detection and meter awareness. The particle filter back-end stays the same.
- **Bar-aligned transitions.** With downbeat tracking, crossfades can snap to bar boundaries instead of arbitrary beats.
- **Elastic tempo mode.** Instead of stretching Track B to a fixed ratio, gradually bend Track A's tempo toward Track B's over the crossfade duration, meeting in the middle. More natural for large BPM differences.
- **User-triggered cue points.** Allow setting manual cue points on tracks for transition start/end, stored as metadata.
- **f16 pipeline.** Switch entire audio path to float16. Halves memory footprint and doubles MVE throughput. Requires validating that audio quality holds (likely fine for beat tracking and WSOLA; may need f32 for final mix output).

---

## 12. References

- Meier, P. et al. "A Real-Time Beat Tracking System with Zero Latency and Enhanced Controllability." TISMIR, 2024.
- Heydari, M. et al. "BeatNet: CRNN and Particle Filtering for Online Joint Beat Downbeat and Meter Tracking." ISMIR, 2021.
- Heydari, M. et al. "BeatNet+: Real-Time Rhythm Analysis for Diverse Music Audio." TISMIR, 2024.
- Verhelst, W. & Roelands, M. "An Overlap-Add Technique Based on Waveform Similarity (WSOLA) for High Quality Time-Scale Modification of Speech." ICASSP, 1993.
- Grosche, P. & Müller, M. "Extracting Predominant Local Pulse Information from Music Recordings." IEEE TASLP, 2011.
- ARM. "CMSIS-DSP Software Library." arm-software.github.io/CMSIS-DSP.
- Ambiq. "heliaCORE — Edge AI Kernel Library for Apollo SoCs." ambiq.com, 2026.
