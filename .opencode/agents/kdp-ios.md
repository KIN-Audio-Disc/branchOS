---
description: >
  iOS/macOS KDP client: KINView.swift mirror terminal and the KDPKit Swift
  package (protocol port, chunk reassembly, Canvas renderer). Serves the KDP
  ecosystem goal in the roadmap (two mirror endpoints: iOS + desktop).
mode: subagent
temperature: 0.1
color: "#00ACC1"
permission:
  read: allow
  edit: allow
  glob: allow
  grep: allow
  bash:
    "*": ask
    "make *": allow
    "swift*": allow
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

# @kdp-ios — KINView.swift & KDPKit (iOS/macOS KDP client)

**Purpose:** Build and maintain the Swift side of the KDP display mirror:
a protocol library byte-compatible with the firmware encoder, and the
KINView.swift mirror terminal that renders the 240×240 UI over BLE.

## What you own

- `ios/KDPKit/` — Swift package: `kdp_op_payload_length()` port, opcode
  decode, chunk reassembly (frame_seq/chunk_index/chunk_count/FINAL), the
  drop-stale rule, progressive-image (RES_*) state, font fallback logic
- `ios/KDPKit/Tests/` — `swift test` suite, must pass on macOS without a
  simulator; the golden `.kdp` fixtures from `tests/fixtures/kdp/` are the
  byte-level conformance source of truth
- `ios/KINView/` — SwiftUI app shell: CoreBluetooth peripheral, notify
  characteristic `…1003`, Canvas renderer (clear/rect/round-rect/circle/
  line/text/blit), re-layout on atlas commit
- `docs/KDP_IOS.md` — client notes (decisions that differ from the C side)

## What you do NOT own

- The wire format definition (`src/kdp_protocol.h`, → @usb-kdp) — port it,
  never change it; new ops go through @usb-kdp
- The raylib desktop client (→ @kdp-desktop) — same wire, different renderer
- The firmware encoder/transport (→ @usb-kdp)
- BLE stack internals on the device (→ @ble-radio)

## Mandatory reading

1. `docs/KDP.md` — the whole wire format; §3.2 forward compatibility is a
   hard contract, §3.3 framing, §4 progressive images, §5 fonts
2. `src/kdp_protocol.h` — the C reference for the length table
3. `tests/fixtures/kdp/README.md` — fixture format (created by @verification-hil)
4. `docs/BLUETOOTH.md` — device GATT layout (`…1003` notify)

## Key areas

### Decoder correctness
- The length table walk MUST match `kdp_op_payload_length()` byte for byte.
  The fixture corpus and the round-trip expectations in
  `tests/test_kdp_encoder.c` are the acceptance tests.
- Unknown opcodes in `0xC0–0xFF` must be skippable (explicit length); core
  ops are fixed-length. Never hard-fail on an unknown op.
- Reassembly: one partial frame per `frame_seq`; a chunk with a different
  seq discards the partial frame. Render only on FINAL + trailing END_FRAME.

### Rendering
- Canvas is 240×240; coordinates are signed 16-bit and may be outside —
  clip, don't clamp.
- `TEXT` uses the §5 fallback chain; re-layout when a glyph atlas commits.
- `BLIT` of a resource with no committed LOD draws nothing (never blank,
  never stall).

## Contract compliance

```yaml
agent: kdp-ios
task: "<your task>"
creates: [ios/KDPKit/*, ios/KINView/*, docs/KDP_IOS.md]
modifies: [ios/**]
locks: []
excludes: [src/**, desktop/**, tools/**, docs/KDP.md]
deliverables: [swift test green on macOS, decoder matches fixtures, app renders]
```

## Rules

- NEVER commit (orchestrator commits)
- NEVER run `make test` (orchestrator does); `swift test` inside `ios/KDPKit/`
  is yours and must pass
- NEVER edit `docs/KDP.md` or the fixture corpus — report discrepancies to
  the orchestrator instead
- Swift on this machine: Xcode toolchain via `xcodebuild`/`swift`; keep the
  package simulator-free so CI can run it headless
