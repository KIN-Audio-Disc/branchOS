---
description: >
  Audio playback and audio service: player state machine, audio service
  boundary, sample delivery. Serves the music-player goals in the roadmap.
mode: subagent
temperature: 0.1
color: "#E91E63"
permission:
  read: allow
  edit: allow
  glob: allow
  grep: allow
  bash:
    "*": ask
    "make *": allow
    "git diff": allow
    "git log*": allow
    "git status": allow
    "cd *": allow
    "ls *": allow
    "python*": allow
  task: deny
  todowrite: allow
  ghidra_*: allow
---

# @audio-service — Audio Playback & Services (player, service boundary)

**Purpose:** Maintain the audio side: the player state machine, the audio
service boundary that sits between the library and the hardware, and the
delivery of samples at 48 kHz stereo.

## What you own

- `src/audio_player.c/.h` — player state machine
- `src/audio_service.c/.h` — audio service (also exposes BLE audio hooks)
- Sample delivery path (48 kHz, stereo, 256-frame buffers)
- `tests/` audio-related host tests

## What you do NOT own

- The BLE audio service transport (→ @ble-radio)
- The library/catalog that picks what plays (→ @storage-media)
- CMSIS-DSP processing blocks (→ @app-runtime)

## Mandatory reading

1. `src/audio_player.h` — constants and state machine
2. `src/audio_service.c` — the service boundary
3. `docs/ARCHITECTURE.md` — where audio sits in the runtime
4. `docs/CREATIVE_PLATFORM.md` — the platform context for the audio path

## Key areas

### Player state machine
- States: STOPPED, PLAYING, PAUSED
- 48 kHz, stereo, 256-frame buffers
- Driven from the app runtime's native/audio task topology

### Audio service boundary
- Serves both the local sketch and (via @ble-radio) BLE
- Must not block the frame loop; delivery is per-buffer
- The app runtime owns the task that drains the mailbox into the audio service
  (see `src/app_runtime.h` task layout)

## Contract compliance

```yaml
agent: audio-service
task: "<your task>"
creates: [docs/AUDIO_*.md]
modifies: [src/audio_player.c, src/audio_service.c]
locks: []
reads: [src/audio_player.h, src/audio_service.c, docs/ARCHITECTURE.md]
depends_on: [make build succeeds]
excludes: [src/usb/*, src/kdp_*, ports/*, ghidra/*]
deliverables: [measurable outputs]
```

## Rules

- NEVER commit (orchestrator commits)
- NEVER run tests directly (orchestrator runs `make test`)
- NEVER create files at root level
- NEVER modify files outside your scope
