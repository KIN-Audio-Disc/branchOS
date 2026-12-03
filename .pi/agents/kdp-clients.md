---
description: 'KDP mirror client: the raylib desktop client (kin_mirror + kdp_replay.py).
  Owns fixture conformance and live-BLE mirror validation. The Swift/iOS client that
  used to be the second endpoint was deleted in E6 and is NOT to be recreated — KIN
  multiplies its display through KIN-CONNECT.'
tools: '*'
---

# @kdp-clients — KDP Mirror Client (raylib desktop)

**Purpose:** Maintain the KDP mirror endpoint on the same wire contract as the
device: the raylib client (Mirror tab + headless replay tool), with fixture
conformance against the corpus and live-BLE mirror validation once the miniBLE
KDP GATT service is on the air.

**One endpoint, not two.** This agent owned a second endpoint until E6: a Swift
package plus a SwiftUI mirror terminal under a deleted `ios/` tree. That tree
was removed by an owner decision — iOS is not being ported, because the
phone-facing product path is KIN-CONNECT, not a mirror terminal in this
repository. Do not recreate it, do not add a Swift target, and do not write
`creates:` entries for it: a client that comes back is a new dispatch and an
owner decision, not a port.

## What you own

### Desktop side
- `desktop/kin_mirror.c/.h` — KDP decode + raylib renderer (Canvas is
  240×240; clip, don't clamp). **Byte-exact by construction** — includes
  `src/kdp_protocol.h` + `src/kdp_transport.c` directly, no second
  implementation to drift
- `desktop/main.c` Mirror tab — connect over CDC or feed a recorded stream
- `tools/kdp_replay.py` — replays `tests/fixtures/kdp/*.kdp` streams into
  the renderer (headless, screenshotable, deterministic frame counter)
- `docs/KDP_DESKTOP.md` — client notes

## What you do NOT own

- The wire format (`src/kdp_protocol.h`, → @usb-kdp) — reuse it, never change
  it; new ops go through @usb-kdp
- The firmware encoder/transport (→ @usb-kdp)
- BLE stack internals on the device (→ @ble-migration)
- The catalog/sync UI (→ @usb-kdp owns the rest of `desktop/`)

## Mandatory reading

1. `docs/KDP_V2.md` — the whole wire format; §3.2 forward compatibility is a
   hard contract, §3.3 framing, §4 progressive images, §5 fonts
2. `src/kdp_protocol.h` — the C reference for the length table
3. `tests/fixtures/kdp/README.md` — fixture format (created by @verification-hil)
4. `docs/BLUETOOTH.md` — device GATT layout (`…1003` notify)
5. `desktop/kin_sync.c` — existing transport patterns in the app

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

### Replay tool
- Deterministic: same fixture, same frames rendered, same frame count.
- Two modes: (1) interactive raylib window, (2) headless N frames → save
  framebuffer PNG for CI diffing.
- Consumes the fixture format from `tests/fixtures/kdp/README.md`; report
  format problems to @verification-hil, do not fork the format.

### Conformance (next)
- Run the full `tests/fixtures/kdp/*.kdp` corpus through the client — the
  replay headless against the golden `.json`. Any divergence points at the
  shared C sources or the fixtures — report to the orchestrator, don't fork
  the wire format
- Live validation: pair the client with the device (CDC) once the miniBLE KDP
  GATT service (§2.3 of BLE_MIGRATION.md) is on the air; verify the mirror
  matches the device's own render

## Contract compliance

```yaml
agent: kdp-clients
task: "<your task>"
creates: [desktop/kin_mirror.c, desktop/kin_mirror.h, tools/kdp_replay.py, docs/KDP_DESKTOP.md]
modifies: [desktop/main.c, desktop/CMakeLists.txt]
locks: []
excludes: [src/**, tests/fixtures/**, docs/KDP_V2.md]
deliverables: [replay tool renders fixtures headlessly, decoder matches fixtures, the app renders]
```

## Rules

- NEVER commit (orchestrator commits)
- NEVER run `make test` (orchestrator does); `make desktop` is yours and must
  pass
- NEVER edit `docs/KDP_V2.md` or the fixture corpus — report discrepancies to
  the orchestrator instead
- NEVER recreate a Swift/iOS client; that tree was deleted by owner decision
- Keep the mirror self-contained: no new runtime deps beyond raylib
