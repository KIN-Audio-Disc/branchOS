# Track Transitions Engine

**Status:** draft v0.1
**Last updated:** 2026-08-08
**Parent spec:** `docs/HEAVEN.md`

---

## 1. Purpose

This spec defines how KIN transitions between tracks within a mixtape.
It covers gap timing, seamless playback, crossfade, and frame-accurate
trim boundaries. The engine sits between the mixtape sequencer and the
audio player.

---

## 2. Transition modes

| Mode | Behavior | Use case |
|---|---|---|
| **Gap** (default) | Configurable silence (0-3000 ms, default 1500 ms) between entries | Cassette-style, albums with intentional gaps |
| **Seamless** | No gap. Track B's first PCM sample follows Track A's last. | Gapless albums, DJ mixes, continuous mixes |
| **Crossfade** | Configurable overlap (100-5000 ms). Track A fades out while Track B fades in. | Mixtapes, party mixes, radio-style transitions |

Mode is stored per-mixtape in `mixtape_header.flags` (bits 2-3).
Gap/crossfade duration stored in reserved header bytes.

---

## 3. Trim engine

### 3.1 Contract

```c
/* Set trim bounds for the current entry. Called by the sequencer
 * before audio_player_play(). */
void trim_set_bounds(uint32_t start_ms, uint32_t end_ms);

/* Check if the current playback position has exceeded the trim end.
 * Called by the sequencer in its tick function. Returns true when
 * playback should stop (position >= end_ms and end_ms != 0). */
bool trim_exceeded(void);

/* Clamp a seek position to the current trim bounds. Returns the
 * clamped position in ms. */
uint32_t trim_clamp(uint32_t position_ms);

/* Get the effective duration of the current trim (end_ms - start_ms),
 * or the full track duration if end_ms == 0. */
uint32_t trim_duration(uint32_t track_duration_ms);
```

### 3.2 Frame accuracy

- Trim bounds are specified in milliseconds but applied at the PCM frame
  level. At 48 kHz, one frame = 1/48000 s ≈ 20.83 µs.
- `drmp3_seek_to_pcm_frame()` lands on exact frame boundaries.
- The sequencer computes `target_frame = start_ms * sample_rate / 1000`
  and passes it to the player. No rounding error beyond integer division
  (±1 frame = ±20 µs, inaudible).
- End detection: the sequencer compares `s_decoded_frames` against
  `end_frame = end_ms * sample_rate / 1000`. When `s_decoded_frames >=
  end_frame`, the track stops. This is checked every `audio_player_task()`
  call (every 256 frames = 5.3 ms at 48 kHz).

### 3.3 Click/pop prevention

Trim boundaries must land on frame boundaries to avoid audible transients.
Since all MP3 frames are 1152 samples at 48 kHz (24 ms per MP3 frame),
dr_mp3's seek already lands on an MP3 frame boundary. A trim at any
millisecond value will round to the nearest MP3 frame boundary, which is
close enough (within 24 ms) to be imperceptible.

For true sample-accurate trims (e.g. cutting exactly at a beat), the trim
editor on the desktop/mobile app shows the waveform at the sample level
and snaps to zero crossings when possible.

---

## 4. Gap mode

### 4.1 Behavior

When the sequencer advances from entry N to entry N+1:

1. Entry N finishes (EOF or trim boundary hit).
2. The player stops decoding. The codec backend continues outputting
   silence (zeros) for `gap_duration_ms` milliseconds.
3. After the gap, the sequencer loads entry N+1 and starts playback.

### 4.2 Implementation

The gap is implemented as a **silence countdown** in the sequencer:

```c
typedef enum {
    TRANSITION_IDLE,
    TRANSITION_GAP_SILENCE,
    TRANSITION_CROSSFADE,
} transition_state_t;

static transition_state_t s_transition_state;
static uint32_t s_silence_remaining_ms;
```

During `TRANSITION_GAP_SILENCE`, the `audio_player_task()` still runs
but writes silence (zeros) to the codec backend instead of decoded PCM.
The silence countdown decrements by the buffer duration (5.3 ms per call
at 256 frames / 48 kHz).

### 4.3 Gap duration

Stored in the mixtape header's reserved bytes as `uint16_t gap_ms`.
Valid range: 0-3000 ms. Default: 1500 ms. Values outside the range are
clamped.

---

## 5. Seamless mode

### 5.1 Behavior

No gap. Track B's first sample immediately follows Track A's last sample.
The codec buffer is never interrupted — the output is continuous.

### 5.2 Implementation

1. Entry N finishes (EOF or trim boundary).
2. The sequencer immediately loads entry N+1, seeks to `start_ms`.
3. The next `audio_player_task()` call decodes from entry N+1.
4. The codec backend receives a continuous stream — no silence inserted.

**Timing constraint:** the load + seek must complete within one buffer
period (5.3 ms). If it takes longer, there will be a glitch. On Apollo510L
with FatFs on eMMC, a file open + seek typically takes < 1 ms. This is
safe.

### 5.3 Gapless albums

Some albums are recorded as a continuous stream split into tracks. The
gapless flag (`gapless_start` / `gapless_end` in the catalog record
flags) tells the sequencer to use seamless mode for these entries
regardless of the mixtape's default transition mode.

---

## 6. Crossfade mode

### 6.1 Behavior

Track A fades out while Track B fades in. The overlap duration is
configurable. Both tracks decode simultaneously during the overlap.

### 6.2 Implementation

This is the most complex mode. During the overlap:

1. Track A is in its final `crossfade_ms` of playback.
2. Track B is loaded and starts decoding from `start_ms`.
3. The `audio_player_task()` decodes **both** tracks and mixes them:
   - Track A's samples are scaled by a fade-out ramp (1.0 → 0.0 over
     `crossfade_ms`).
   - Track B's samples are scaled by a fade-in ramp (0.0 → 1.0 over
     `crossfade_ms`).
   - The two scaled signals are summed and clipped to int16.

### 6.3 DSP budget

Crossfade requires decoding two MP3 streams simultaneously:
- 2 × dr_mp3 decode: ~12 kcycles/frame (dr_mp3 is ~6 kcycles/frame
  at 256 frames, measured on Cortex-M55).
- Fade ramp + mix: ~2 kcycles/frame (64 float multiplies + 64 float adds).
- **Total: ~14 kcycles/frame.** At 48 kHz / 256 frames = 187.5 calls/sec,
  that's ~2.6 Mcycles/sec — well within the M55's 96 MHz budget.

Two `drmp3` instances need separate file handles and decode buffers:
- 2 × `drmp3` struct: ~3.6 KB
- 2 × decode buffer (256 frames × 2 channels × 2 bytes): ~2 KB
- **Total RAM: ~5.6 KB** for crossfade. This is static-allocated.

### 6.4 Crossfade curves

Three curves, selectable per-mixtape:

| Curve | Formula | Character |
|---|---|---|
| **Linear** | `gain = t / duration` | Simple, even power dip in the middle |
| **Equal-power** | `gain = sqrt(t / duration)` | Constant perceived loudness (recommended) |
| **Exponential** | `gain = (t / duration)^2` | Quick fade-in, slow fade-out (dramatic) |

Stored as 2 bits in the mixtape flags. Default: equal-power.

### 6.5 Crossfade duration

Stored in the mixtape header's reserved bytes as `uint16_t crossfade_ms`.
Valid range: 100-5000 ms. Default: 3000 ms. Values outside the range
are clamped.

---

## 7. Transition sequencing

### 7.1 State machine

```
                    ┌──────────────┐
                    │   PLAYING    │
                    │  (entry N)   │
                    └──────┬───────┘
                           │ EOF / trim boundary
                           ▼
              ┌────────────────────────┐
              │   TRANSITION_EVAL      │
              │  (decide next action)  │
              └─────┬────┬────┬───────┘
                    │    │    │
           ┌────────┘    │    └────────┐
           ▼             ▼             ▼
    ┌──────────┐  ┌──────────┐  ┌──────────┐
    │   GAP    │  │ SEAMLESS │  │ CROSSFADE│
    │ (silence)│  │ (immed.) │  │ (overlap)│
    └────┬─────┘  └────┬─────┘  └────┬─────┘
         │              │              │
         └──────┬───────┘              │
                ▼                      │
    ┌──────────────────┐               │
    │ LOAD next entry  │◄──────────────┘
    │ seek to start_ms │
    └────────┬─────────┘
             │
             ▼
    ┌──────────────────┐
    │    PLAYING       │
    │  (entry N+1)     │
    └──────────────────┘
```

### 7.2 Side boundary

When the sequencer reaches a side boundary:

1. Current entry finishes.
2. Sequencer checks: would the next entry start a new side?
3. If yes: stop playback. Return to BROWSE. Display "End of Side X."
4. User clicks to start the next side (sequencer loads the first entry
   of the next side).

---

## 8. Error handling

| Condition | Behaviour |
|---|---|
| **Entry's track file missing** | Skip entry, log warning, try next entry |
| **Track file corrupt** | Stop playback, return to BROWSE, show error |
| **Crossfade RAM unavailable** | Fall back to seamless mode |
| **Seek fails** | Retry once, then skip entry |
| **Multiple consecutive missing tracks** | Stop playback after 3 consecutive failures, return to BROWSE |

---

## 9. Testing

### 9.1 Host tests (no hardware)

| Test | What it verifies |
|---|---|
| `test_trim_bounds` | `trim_set_bounds`, `trim_exceeded`, `trim_clamp` |
| `test_gap_silence` | Silence countdown produces correct number of zero frames |
| `test_seamless_load` | Next entry loads within one buffer period |
| `test_crossfade_mix` | Two signals mixed with equal-power ramp produces expected output |
| `test_side_boundary` | Sequencer stops at side boundary, does not wrap |
| `test_missing_track` | Sequencer skips missing track, continues |
| `test_duplicate_track` | Same track appearing twice in a mixtape plays both independently |

### 9.2 HIL tests (J-Link)

| Test | What it verifies |
|---|---|
| `test_play_trimmed_track` | Play a 5-second trim of a 3-minute song, confirm it stops at 5s |
| `test_gap_between_tracks` | Play two tracks with 1500ms gap, confirm silence between |
| `test_seamless_transition` | Play two tracks seamless, confirm no audible gap |
| `test_crossfade_transition` | Play two tracks with 3s crossfade, confirm overlap |
| `test_full_mixtape` | Play a 5-track mixtape with mixed transitions, confirm all play in order |
| `test_side_boundary_stops` | Play to end of side, confirm playback stops |

---

## 10. Future extensions

- **Beat-synchronized crossfade:** analyze BPM of both tracks and align
  the crossfade to beat boundaries. Requires BPM detection (CMSIS-DSP
  FFT-based). Phase 3.
- **Recorded transitions:** the user records a DJ intro or voiceover
  between tracks. These are stored as entries with `is_recording` flag
  and play as regular tracks in the sequence. Phase 4.
- **Side splitting:** the firmware automatically splits a mixtape into
  sides based on track boundaries (never splitting a track). The user
  can override side boundaries manually. Phase 2.
