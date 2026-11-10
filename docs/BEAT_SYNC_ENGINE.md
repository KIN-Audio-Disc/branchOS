# Beat Sync Engine

**Status:** draft v0.1
**Last updated:** 2026-08-08
**Parent spec:** `docs/TRACK_TRANSITIONS.md`
**Phase:** 3 (after core transitions are working)

---

## 1. Purpose

The beat sync engine analyzes the tempo of tracks and aligns crossfade
transitions to beat boundaries. Instead of fading at an arbitrary
millisecond offset, the crossfade starts and ends on downbeats — so
the transition feels musical, not mechanical.

This is what separates a good DJ mix from a good playlist. The timing
is invisible when it works and jarring when it doesn't.

---

## 2. Concepts

| Term | Definition |
|---|---|
| **BPM** | Beats per minute. The tempo of a track. |
| **Beat interval** | Time between beats = 60000 / BPM ms. At 120 BPM, one beat = 500 ms. |
| **Beat grid** | An array of timestamps marking every beat in a track. The skeleton of the rhythm. |
| **Downbeat** | The first beat of a bar (typically beat 1). The strong beat. |
| **Phase** | Where within the beat grid a point falls. Phase 0 = exactly on a beat. |
| **Beat-matched crossfade** | A crossfade where the transition point (the moment Track B becomes dominant) lands on a beat boundary of both tracks. |

---

## 3. BPM detection

### 3.1 Algorithm

Autocorrelation on the decoded PCM energy envelope, computed via CMSIS-DSP.

**Pipeline:**

1. **Downsample** decoded PCM to 11025 Hz mono (decimate by ~4.35 from
   48 kHz). Reduces compute by 4.4× without losing rhythm information
   (BPM lives below 200 Hz ≈ 3.3 beats/sec).

2. **Compute energy envelope.** Square each sample, integrate over a
   sliding window of `beat_interval_min` samples (~300 ms at 11025 Hz).
   This gives a smooth energy curve that peaks on transients (drum hits,
   vocal onsets).

3. **Autocorrelate** the energy envelope. CMSIS-DSP's `arm_correlate_f32`
   computes the full autocorrelation in O(n log n) via FFT.

4. **Find the peak** in the autocorrelation lag range corresponding to
   BPM 60-200 (i.e. lag = 60000/BPM * 11025 / 1000 samples). The lag
   with the highest autocorrelation is the beat interval.

5. **Refine.** Parabolic interpolation around the peak for sub-sample
   accuracy. Typical error: ±0.5 BPM.

### 3.2 Accuracy targets

| BPM range | Target error | Method |
|---|---|---|
| 60-120 | ±1 BPM | Autocorrelation peak |
| 120-180 | ±1 BPM | Autocorrelation peak |
| 180-200 | ±2 BPM | Harmonic ambiguity (double-time detection) |

Double-time ambiguity (e.g. 80 vs 160 BPM) is resolved by checking
which tempo produces stronger autocorrelation at the bar level (4-beat
period).

### 3.3 Compute budget

| Step | Cycles (M55 @ 96 MHz) | Notes |
|---|---|---|
| Downsample 10 sec @ 48 kHz → 11025 Hz | ~200 k | Simple decimation, no filter needed for autocorrelation |
| Energy envelope | ~50 k | Square + sliding window, 11025 samples |
| Autocorrelation | ~350 k | `arm_correlate_f32` on ~11025 samples (10 sec) |
| Peak detection + refinement | ~10 k | Scan + parabolic fit |
| **Total for 10 sec analysis** | **~610 k** | ~6.4 ms at 96 MHz |

For a 3-minute track, analyze the first 10 seconds (enough for stable
tempo detection). Total: ~6 ms of compute, one-time at track load.

### 3.4 RAM budget

| Buffer | Size | Notes |
|---|---|---|
| Downsampled PCM | ~44 k | 11025 samples × 4 bytes (float32) = 44.1 KB |
| Energy envelope | ~44 k | Same length as downsampled signal |
| Autocorrelation output | ~88 k | 2× input length (full correlation) |
| **Total** | **~176 KB** | Static-allocated, reused across tracks |

This is the largest allocation in the beat sync system. The buffers are
file-static and reused — only one track is analyzed at a time. The 176 KB
fits comfortably in the M55's ~1.2 MiB SRAM budget (audio DSP budget
is 64 KB for the processing chain; this is analysis, not real-time).

---

## 4. Beat grid

### 4.1 Structure

```c
#define BEAT_GRID_MAX 512  /* enough for ~4 min at 200 BPM */

typedef struct {
    float32_t bpm;                /* detected tempo */
    float32_t beat_interval_ms;   /* 60000.0 / bpm */
    uint32_t beat_count;          /* number of beats in the grid */
    uint32_t beat_offsets_ms[BEAT_GRID_MAX]; /* timestamp of each beat */
    uint32_t first_downbeat_ms;   /* phase offset: where beat 1 falls */
    uint8_t  time_signature;      /* 4 = 4/4, 3 = 3/4, 0 = unknown */
} beat_grid_t;
```

### 4.2 Generation

The beat grid is generated at track load time (in parallel with ID3
parsing and catalog lookup). The first 10 seconds of audio are decoded,
analyzed, and the grid is populated.

For a 3-minute track at 120 BPM: 360 beats × 4 bytes = 1.44 KB per grid.
At 200 BPM: 600 beats × 4 bytes = 2.4 KB. The `BEAT_GRID_MAX` of 512
covers tracks up to ~4.3 minutes at 200 BPM (covers 99% of pop songs).

Longer tracks use a **periodic grid:** the beat interval is constant, so
the grid is computed as `beat_offsets_ms[i] = first_downbeat_ms + i *
beat_interval_ms`. Only the first beat offset and the interval are stored;
the rest is computed on the fly. This reduces storage to 8 bytes per
track.

### 4.3 Storage

Beat grids are not stored on disk. They are computed at load time and
kept in RAM for the duration of the mixtape playback. When the mixtape
changes, the grid for the new track is computed.

If analysis time becomes a UX issue (e.g. the user skips tracks
frequently), grids can be cached in `.kin/beat_grids.bin` — a fixed-record
file keyed by `track_id`. This is a future optimization.

---

## 5. Beat-matched crossfade

### 5.1 The problem

A naive crossfade starts at a fixed millisecond offset from the end of
Track A. If Track A's beat grid has a downbeat 200 ms before the end
and Track B's beat grid has a downbeat 150 ms after the start, the
crossfade misses both downbeats. The transition sounds like two songs
playing at once — because they are, and they're not in sync.

### 5.2 The solution

The beat sync engine finds the **nearest beat-aligned transition point**
for both tracks simultaneously:

1. **Track A's exit point:** the last downbeat before Track A's natural
   end (or trim end). This is where Track A starts fading out.

2. **Track B's entry point:** the first downbeat after Track B's start
   (or trim start). This is where Track B starts fading in.

3. **Alignment:** the crossfade is placed so that Track A's exit
   downbeat and Track B's entry downbeat are the **same moment** in
   the mix. The crossfade overlap spans from Track A's exit to
   Track B's entry.

4. **Duration:** the crossfade duration is the time between the two
   downbeats. If they're 500 ms apart, the crossfade is 500 ms. If
   they're 3000 ms apart, the crossfade is 3000 ms. The user's
   configured crossfade duration is treated as a **maximum** — the
   actual duration is whatever the beat grids dictate.

### 5.3 Visual

```
Track A:  ──────────────[beat]───[beat]───[beat]───[beat]──── fade out
                                ↑ exit point
                                │
                         crossfade overlap
                                │
Track B:              [beat]───[beat]───[beat]───[beat]────
                      ↑ entry point
                      │
              (B's first audible beat aligns with A's last strong beat)
```

### 5.4 Algorithm

```c
/* Find the transition point that aligns both beat grids.
 * Returns the crossfade duration in ms, or 0 if beat-sync is not
 * possible (e.g. BPM too different, grids too sparse). */
uint32_t beat_sync_find_transition(
    const beat_grid_t *grid_a,    /* Track A's beat grid */
    uint32_t a_end_ms,            /* Track A's trim end (or 0 = full) */
    const beat_grid_t *grid_b,    /* Track B's beat grid */
    uint32_t b_start_ms,          /* Track B's trim start (or 0 = full) */
    uint32_t max_crossfade_ms     /* user-configured maximum */
);
```

The function:

1. Find the last downbeat of Track A at or before `a_end_ms`.
2. Find the first downbeat of Track B at or after `b_start_ms`.
3. Compute `crossfade_ms = b_entry_ms - a_exit_ms` (relative to a
   shared timeline).
4. If `crossfade_ms <= max_crossfade_ms` and `crossfade_ms >=
   MIN_CROSSFADE_MS` (100 ms), return `crossfade_ms`.
5. If the downbeats are too far apart, shift Track B's entry point
   forward to the next downbeat, reducing the crossfade duration.
6. If no valid alignment is found within `max_crossfade_ms`, return 0
   (fall back to standard crossfade without beat alignment).

### 5.5 BPM compatibility

Beat-matched crossfades work best when the two tracks have similar BPM.
The engine handles BPM differences gracefully:

| BPM difference | Behaviour |
|---|---|
| **±0-2 BPM** | Ideal. Beat grids align naturally. Crossfade is clean. |
| **±3-5 BPM** | Acceptable. Slight drift over the crossfade duration, but imperceptible in a short overlap. |
| **±6-10 BPM** | Risky. The drift is audible in a long crossfade. The engine shortens the crossfade to minimize drift. |
| **±11+ BPM** | Not beat-matched. Fall back to standard crossfade. The BPM difference is too large for the grids to align. |

The engine returns 0 (no beat sync) when the BPM difference exceeds
10 BPM, falling back to the user's configured crossfade duration.

---

## 6. Phase locking

### 6.1 The phase problem

Even with matching BPM, two tracks can be **out of phase** — Track A's
downbeat falls on beat 1 of bar 3, while Track B's downbeat falls on
beat 3 of bar 1. The transition works rhythmically (the beats are the
same tempo) but feels wrong because the bar structure doesn't align.

### 6.2 Bar-level alignment

For a more musical transition, the engine can align at the **bar level**:

1. Detect the time signature (4/4 or 3/4) from the beat grid. This is
   done by analyzing the autocorrelation at the bar period (4× or 3× the
   beat interval). The period with the stronger autocorrelation wins.

2. Find the downbeat that starts a bar (beat 1) in both tracks.

3. Align the transition so that Track A's exit is a bar boundary and
   Track B's entry is a bar boundary.

This produces transitions that feel "on the 1" — the musical equivalent
of a DJ mix that lands on the downbeat.

### 6.3 Bar detection

```c
/* Detect time signature from beat grid. Returns 3, 4, or 0 (unknown). */
uint8_t beat_grid_detect_time_signature(const beat_grid_t *grid);
```

The detection works by checking the autocorrelation energy at the 3-beat
and 4-beat periods. Most pop/rock/dance music is 4/4. The engine defaults
to 4/4 when the analysis is ambiguous (which is most of the time — 4/4
dominates popular music).

---

## 7. Integration with the transition engine

### 7.1 Modified crossfade flow

When the mixtape header has `transition_mode == CROSSFADE` and beat
sync is enabled:

1. Entry N finishes (EOF or trim boundary).
2. **Beat sync analysis:** call `beat_sync_find_transition()` with
   Track A's grid, Track B's grid, and the configured max crossfade.
3. **If beat sync returns > 0:** use the returned crossfade duration
   and start both tracks at their aligned downbeats.
4. **If beat sync returns 0:** fall back to standard crossfade with
   the user's configured duration.

### 7.2 Entry points

The sequencer calls into the beat sync engine through a thin API:

```c
/* Analyze a track's beat grid. Called at track load time.
 * Returns true on success, false if analysis fails (e.g. silence). */
bool beat_sync_analyze(uint32_t track_id, beat_grid_t *grid_out);

/* Find a beat-aligned crossfade between two tracks.
 * Returns crossfade duration in ms, or 0 for no beat sync. */
uint32_t beat_sync_find_crossfade(
    const beat_grid_t *grid_a, uint32_t a_end_ms,
    const beat_grid_t *grid_b, uint32_t b_start_ms,
    uint32_t max_crossfade_ms);
```

### 7.3 State

The beat sync engine holds one `beat_grid_t` at a time (the current
track). When the sequencer prepares a crossfade, it temporarily holds
two grids (current + next). Total RAM: ~5 KB for two grids + ~176 KB
for the analysis buffers (released after analysis completes).

---

## 8. When beat sync is disabled

Beat sync is a per-mixtape flag (`MIXTAPE_FLAG_BEAT_SYNC`). When
disabled (or when the engine can't detect BPM):

- Crossfades use the user's configured duration exactly.
- No beat grid analysis is performed.
- No analysis buffers are allocated.
- The transition engine falls back to the basic crossfade path.

This is the default for mixtapes that don't need beat-matched transitions
(e.g. ambient mixes, spoken word, podcasts).

---

## 9. Compute and memory summary

| Component | Cycles | RAM | When |
|---|---|---|---|
| BPM analysis (10 sec) | ~610 k (~6.4 ms) | ~176 KB | Track load, one-time |
| Beat grid generation | ~10 k | ~2.4 KB | After analysis |
| Crossfade alignment | ~500 | 0 (stack only) | At transition point |
| Crossfade decode (2× MP3) | ~12 k/frame | ~5.6 KB | During crossfade overlap |
| **Total (with beat sync)** | **~620 k + 12 k/frame** | **~184 KB** | Mixed: one-time + real-time |
| **Total (without beat sync)** | **0** | **0** | Disabled |

The 184 KB budget is significant but manageable. The analysis buffers
(176 KB) are file-static and reused — only one track is analyzed at a
time. The 5.6 KB crossfade buffers are always allocated when crossfade
mode is enabled (beat sync or not).

---

## 10. Testing

### 10.1 Host tests

| Test | What it verifies |
|---|---|
| `test_bpm_detection_120bpm` | 120 BPM sine wave → detected BPM within ±1 |
| `test_bpm_detection_variable` | Various tempos (60-200 BPM) detected correctly |
| `test_beat_grid_generation` | Beat offsets are evenly spaced at the detected interval |
| `test_beat_grid_time_signature` | 4/4 and 3/4 detected correctly |
| `test_crossfade_alignment_both_beats` | Crossfade starts and ends on beat boundaries |
| `test_crossfade_bpm_too_different` | Falls back to standard crossfade when BPM differs by >10 |
| `test_crossfade_within_max_duration` | Crossfade never exceeds user's configured maximum |
| `test_silence_no_beats` | Analysis of silence returns failure gracefully |

### 10.2 HIL tests

| Test | What it verifies |
|---|---|
| `test_beat_sync_hearing` | Two 120 BPM tracks crossfade on beat — audible alignment |
| `test_beat_sync_different_bpm` | 120 + 124 BPM tracks — slight drift, but transition is clean |
| `test_beat_sync_disabled` | Standard crossfade without analysis |

---

## 11. Future work

- **BPM cache:** store detected BPM in `.kin/beat_grids.bin` to avoid
  re-analysis on every load. Keyed by `track_id`.
- **Real-time BPM tracking:** adjust the beat grid during playback if
  the track has tempo drift (rare in studio recordings, common in live
  recordings). Uses a phase-locked loop (PLL) on the energy envelope.
- **Stem separation:** separate drums from melodic content for more
  accurate beat detection in complex mixes. Requires ML inference —
  Phase 4 at earliest.
- **Beat-synced visuals:** the WASM UI playground canvas could pulse on
  the beat during playback. Same beat grid, different consumer.

---

## 12. Engineering deep-dive (archived predecessor spec)

The original beat-sync engineering spec (root `beat-sync-engine.md`,
2026-08-07) described a more ambitious pipeline than the analysis core
landed here. That file was removed in the 2026-08-09 dedup — the full text
is preserved in git history (the pre-deletion blob). The forward-looking
parts worth keeping on the record:

### 12.1 v1 ambitions (not in the landed analysis core)

- **Time-stretch Track B to Track A's tempo (WSOLA)** instead of only
  snapping fade points to the beat grid. "Overlap-Add Technique Based on
  Waveform Similarity (WSOLA)" — Verhelst & Roelands, ICASSP 1993.
  Clean range is ±15 % tempo (≈ ±20 BPM); outside that, fall back to a
  straight crossfade without tempo matching.
- **PLP onset function** ("Extracting Predominant Local Pulse Information
  from Music Recordings" — Grosche & Müller, IEEE TASLP 2011) instead of
  plain energy-envelope autocorrelation.
- **v1 limitations from that spec:** 4/4 meter only (no meter detection);
  no downbeat tracking (crossfades align at beat boundaries, not bar
  boundaries); no harmonic mixing (no key detection); ±15 % tempo range.

### 12.2 v2 candidates carried over

- **BeatNet CRNN front-end** (Heydari et al., ISMIR 2021 / TISMIR 2024) —
  replace the PLP onset function with a quantized CRNN via heliaCORE for
  downbeat + meter awareness. Particle-filter backend stays.
- **Bar-aligned transitions** — with downbeat tracking, snap crossfades to
  bar boundaries instead of arbitrary beats.
- **Elastic tempo mode** — gradually bend Track A toward Track B over the
  crossfade duration, meeting in the middle. More natural for large BPM
  differences.
- **User-triggered cue points** — manual transition start/end points,
  stored as metadata.
- **f16 pipeline** — switch the audio path to float16. Halves memory,
  doubles MVE throughput; validate quality (likely fine for beat tracking,
  may need f32 for the final mix output).

### 12.3 Memory budget from the archived spec (for planning only)

The deep-dive spec budgeted the full pipeline at ~199 KB SRAM
(PLP tracker 122 KB, WSOLA 20 KB, crossfade mixer 8 KB, ring buffers 40 KB,
I2S DMA 8 KB) + ~768 KB PSRAM (decode cache 512 KB, pre-analysis 256 KB).
The landed autocorrelation core is far smaller; these numbers are only
relevant if the WSOLA/PLP pipeline is resurrected.

### 12.4 References preserved from the archived spec

- Meier, P. et al. "A Real-Time Beat Tracking System with Zero Latency and
  Enhanced Controllability." TISMIR, 2024.
- Heydari, M. et al. "BeatNet: CRNN and Particle Filtering for Online Joint
  Beat Downbeat and Meter Tracking." ISMIR, 2021.
- Heydari, M. et al. "BeatNet+: Real-Time Rhythm Analysis for Diverse Music
  Audio." TISMIR, 2024.
- Verhelst, W. & Roelands, M. "An Overlap-Add Technique Based on Waveform
  Similarity (WSOLA) for High Quality Time-Scale Modification of Speech."
  ICASSP, 1993.
- Grosche, P. & Müller, M. "Extracting Predominant Local Pulse Information
  from Music Recordings." IEEE TASLP, 2011.
- ARM. "CMSIS-DSP Software Library." arm-software.github.io/CMSIS-DSP.
- Ambiq. "heliaCORE — Edge AI Kernel Library for Apollo SoCs." ambiq.com, 2026.
