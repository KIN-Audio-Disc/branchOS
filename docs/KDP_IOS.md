# KDP on iOS / macOS — KDPKit + KINView

**Status:** Swift client for the frozen KDP v1 wire format. `KDPKit` is a pure
Swift package (no AppKit/UIKit, no simulator, no Xcode project) whose decoder
and length table are a byte-exact port of `src/kdp_protocol.h`. `KINView` is a
macOS SwiftUI shell that mirrors the AP510DL-BLE display over CoreBluetooth.

The wire format is defined once, in [`docs/KDP_V2.md`](KDP.md), and frozen.
`src/kdp_protocol.h` is the shared implementation; `KDPProtocolLength` here must
stay in lockstep with `kdp_op_payload_length()`.

---

## Layout

```
ios/
├── KDPKit/                       Swift package (host-testable, pure Swift)
│   ├── Package.swift             swift-tools-version 5.9, macOS 13+
│   ├── Sources/KDPKit/
│   │   ├── KDPProtocol.swift     opcodes, frozen length table, payload structs,
│   │   │                         KDPOp enum, RGB565 helpers, byte reader
│   │   ├── KDPDecoder.swift      frame payload walk -> [KDPOp]
│   │   ├── KDPTransport.swift    chunk reassembly + drop-stale rule
│   │   ├── KDPResources.swift    DECLARE/CHUNK/COMMIT/EVICT, LOD commit gating
│   │   ├── KDPGeometry.swift     KDPRect / KDPPixel / alpha blend
│   │   └── KDPCanvas.swift       renderer model + KDPFontStore (§5 fallback)
│   └── Tests/KDPKitTests/        self-contained unit tests (45 + oracle)
└── KINView/
    ├── KINView.swift             SwiftUI + CoreBluetooth mirror shell
    └── Info.plist                bluetooth usage descriptions
```

## Build and test (the acceptance gate)

```sh
cd ios/KDPKit
swift build            # pure SwiftPM, macOS host, no simulator
swift test             # 46 tests: 45 run, 1 skipped when fixtures are absent
```

Typecheck the app shell (it is not part of the SwiftPM package):

```sh
swiftc -typecheck -swift-version 5 \
    -I ios/KDPKit/.build/debug/Modules ios/KINView/KINView.swift
```

## What each module does

### KDPProtocol — the frozen contract

`KDPOpcode` mirrors `kdp_opcode_t`. `KDPProtocolLength.length(for:payload:)`
is the Swift twin of `kdp_op_payload_length()`:

- `0x00`–`0xBF` core range: fixed lengths, frozen. Unknown core opcodes return
  `nil` (the frame is undecodable and is dropped).
- `0xC0`–`0xFF` extension range: `1 + payload[0]` bytes, so any decoder steps
  over them blind.

All multi-byte fields are little-endian and read byte-wise (no alignment).
`kdpRGB565` / `kdpRGB565(fromRGBA8888:)` mirror the C colour helpers, including
the NemaGFX `0xRRGGBBAA` convention.

### KDPDecoder — the walk

`KDPDecoder.decode(_ frame:)` consumes a transport-reassembled display list and
produces `[KDPOp]`. Failure is `nil` and costs one frame (never a desync):

- unknown core opcode, truncated variable-length payload, bytes remaining after
  `END_FRAME`, or no trailing `END_FRAME` at all.

Extension ops decode to `.extension(KDPExtension(...))` with the explicit length
byte stripped, so the payload is exactly what the emitter intended to send.

### KDPTransport — drop-stale reassembly

Each BLE notification is `[u8 frame_seq][u8 chunk_index][u8 chunk_count]
[u8 flags (b0 = EXTENSIONS)] + payload`. `KDPTransport.receive(_:)` accumulates
chunks for one `frame_seq`; a chunk with a different seq discards the partial
frame immediately (§3.3). A frame is emitted only when the FINAL chunk
completes the promised `chunk_count`. A FINAL that arrives short of
`chunk_count` is treated as a truncated frame and discarded.

### KDPResources — LOD commit gating

Implements §4:

- `RES_DECLARE` (re)creates a LOD; `RES_CHUNK` writes bytes at an offset
  (out-of-range writes are ignored); `RES_COMMIT` marks the LOD being streamed
  (most recently declared) committed; `RES_EVICT` frees the resource.
- `resolveBlit(res:)` returns the **highest committed LOD** or `nil`. A `BLIT`
  with no committed LOD draws nothing — it never blanks the frame.

### KDPCanvas — renderer model

Pure-Swift framebuffer model, 240×240, clipping not clamping. It rasterises
clear / rect / rounded-rect / circle / line and RGB565 / RGB565A blits itself;
TEXT glyphs and JPEG/PNG blits are delegated to host-supplied protocols
(`KDPGlyphRenderer`, `KDPImageRenderer`), which KINView implements with SwiftUI.

`KDPFontStore.resolve(fontId:resources:)` implements the §5 order:
committed glyph atlas → local `family`+`weight`+flags match → `fallback_font_id`
by the same rules → system font. `layoutVersion` increments when a glyph atlas
commits so hosts re-layout (§5). `KDPCanvas.textSpans` records the resolved
selection for each TEXT op, so a re-layout does not require re-walking the frame.

## KINView — mirror shell

- Scans for `AP510DL-BLE` (CoreBluetooth), connects, and subscribes to the KDP
  notify characteristic `19b10000-1003-537e-4f6c-d104768a1214` (…1003, see
  `src/ble_peripheral.c`).
- Every notify callback feeds `KDPTransport` → `KDPDecoder` → the renderer.
- `MirrorCanvasView` draws the decoded ops with SwiftUI `Canvas`, splitting the
  frame into CLIP segments rendered inside `drawLayer` calls so
  `CLIP_RESET` restores the full canvas.
- TEXT renders with the system font (the §5 terminal fallback) and BLIT renders
  committed RGB565/RGB565A LODs; JPEG/PNG decode and glyph-atlas rasterisation
  are the next step.

Full on-device bring-up is intentionally out of scope for this wave — the shell
compiles and is ready to pair when hardware is available.

## Tests

`ios/KDPKit/Tests/KDPKitTests/KDPKitTests.swift` is self-contained: a
`TestFrameBuilder` mirrors `kdp_encode_*` byte-for-byte, so every opcode is
round-tripped without external fixtures. It covers the frozen length table,
little-endian field order, the 16-op walk from `tests/test_kdp_encoder.c`,
extension skippability, transport reassembly/drop-stale/no-render-without-FINAL,
LOD commit gating, §5 font fallback, and canvas clipping/rasterisation.

`KDPFixtureOracleTests` additionally loads `tests/fixtures/kdp/*.kdp` with
matching `*.json` oracles when they exist (they are generated in parallel) and
asserts the decoder output matches `ops` / `decoded_payload_bytes`. It skips
when the fixtures are absent.

## Wire-format notes for the orchestrator

1. **Glyph atlas ↔ font_id association is not on the wire.** `RES_DECLARE`
   carries `kind=GLYPH_ATLAS` and a `u16 res`; `FONT_FACE` sets
   `KDP_FONT_FLAG_HAS_ATLAS` but no atlas resource id. KDPKit assumes the
   convention `atlas resource id == font id` and exposes
   `KDPResourceStore.atlasResourceOverride` for hosts that know a different
   mapping. If the device has a different convention, tell us and we will adjust.
2. **`RES_COMMIT` applies to the LOD being streamed.** The op carries only
   `res` + `crc32`; KDPKit commits the most recently declared LOD, which is what
   the documented DECLARE → CHUNK* → COMMIT flow implies. A device that commits
   an LOD out of declaration order would need a clarifying rule.
3. **TEXT `x,y` is treated as the top-left baseline anchor.** The wire defines
   `i16 x, y` without an anchor semantic; KINView draws with `.topLeading`.
   The on-device renderer's anchor (likely a baseline) may differ — worth
   confirming against a captured frame.
