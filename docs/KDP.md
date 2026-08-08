# KDP — KIN Display Protocol

**Status:** v1 wire format frozen. Encoder, transport and stream implemented,
unit-tested, and **running on hardware over BLE** — see
[Where this stands](#where-this-stands).

A display-list protocol for mirroring a 240×240 UI over a low-bandwidth link.
The device sends the *drawing commands* a sketch already issues instead of the
pixels they produce.

---

## 1. Why

The obvious way to mirror a screen is to ship the framebuffer. At 240×240 RGB565
that is 115,200 bytes per frame, or **27.6 Mbit/s at 30 fps**. BLE, on a good
connection with a 247-byte MTU, delivers on the order of 1 Mbit/s. Framebuffer
mirroring is roughly 30× over budget, so it can only ever work over a wire.

A frame of the KIN UI is a clear, an arc, a few rounded rects and two text runs.
As a display list that is **~200 bytes**:

| Approach | Bytes/frame | 30 fps | Fits BLE |
|---|---:|---:|:--:|
| RGB565 framebuffer | 115,200 | 27.6 Mbit/s | no |
| KDP display list | ~200 | 48 kbit/s | yes, with ~20× headroom |

The headroom is the point. It is what pays for progressive images, font
streaming and retries while keeping frame latency at one connection interval.

## 2. Design rules

Four decisions do most of the work.

**One draw call, two consumers.** `display_service` rasterises to the panel *and*
records to the encoder in the same call. The mirror cannot drift from the panel
because there is no second drawing path to drift from. Colour conversion happens
once, in `rgba_to_rgb565()`, for the same reason.

**Drop stale frames, never queue them.** If the renderer outruns the radio,
queueing means every frame still arrives — each later than the last — and the
display drifts further behind reality without bound. The transport holds at most
one frame; submitting a new one discards whatever was in flight. Latency stays
bounded by a single frame time no matter how far ahead the renderer gets.
Dropping frame 41 to show frame 42 on time is invisible; showing 41 late is not.

**Degrade structurally, not by special case.** Unknown opcodes are skippable, a
missing resource draws nothing rather than blanking the frame, an over-complex
frame is dropped whole rather than truncated, and a lost chunk costs one frame
rather than desynchronising the stream. None of these are error paths — they are
the normal path with less input.

**Fixed-width fields.** Varints would save perhaps 15% on a 200-byte frame. That
is not the win; the win was already banked by not sending 115 KB. Fixed-width
little-endian keeps the decoder trivial and unambiguous on every target.

## 3. Wire format

Little-endian throughout. Colours are RGB565. Coordinates are signed 16-bit and
may fall outside the canvas — clients clip, as the on-device GPU does.

### 3.1 Opcodes

Payload lengths are given in bytes, excluding the opcode byte itself.

| Op | Name | Len | Payload |
|---|---|---:|---|
| `0x00` | `END_FRAME` | 0 | — |
| `0x01` | `CLEAR` | 2 | `u16` colour |
| `0x02` | `RECT` | 10 | `i16` x, y · `u16` w, h, colour |
| `0x03` | `RECT_ROUND` | 11 | as `RECT` + `u8` radius |
| `0x04` | `CIRCLE` | 8 | `i16` cx, cy · `u16` r, colour |
| `0x05` | `LINE` | 11 | `i16` x0, y0, x1, y1 · `u8` width · `u16` colour |
| `0x06` | `TEXT` | 9+n | `i16` x, y · `u8` font, size · `u16` colour · `u8` n · `u8[n]` UTF-8 |
| `0x07` | `BLIT` | 11 | `i16` x, y · `u16` w, h, res · `u8` alpha |
| `0x40` | `CLIP` | 8 | `i16` x, y · `u16` w, h |
| `0x41` | `CLIP_RESET` | 0 | — |
| `0x80` | `RES_DECLARE` | 13 | `u16` res · `u8` kind, lod · `u16` w, h · `u8` fmt · `u32` bytes |
| `0x81` | `RES_CHUNK` | 8+n | `u16` res · `u32` offset · `u16` n · `u8[n]` data |
| `0x82` | `RES_COMMIT` | 6 | `u16` res · `u32` crc32 |
| `0x83` | `RES_EVICT` | 2 | `u16` res |
| `0x84` | `FONT_FACE` | 6+n | `u8` font, flags · `u16` weight · `u8` fallback · `u8` n · `char[n]` family |
| `0xC0`–`0xFF` | *extension* | 1+n | `u8` n · `u8[n]` payload |

`CIRCLE` and `CLIP` are both 8 bytes but are not interchangeable: `CIRCLE`
carries a colour, `CLIP` carries a height. Conflating them was a real bug caught
by the round-trip test in `tests/test_kdp_encoder.c`, which is why that test
walks every opcode rather than spot-checking a few.

### 3.2 Forward compatibility

A decoder must be able to skip an opcode it does not understand, or one new
primitive makes the whole stream undecodable for older clients.

- **`0x00`–`0xBF` is the core range. Its length table is frozen.** Never add to
  it, never change a length, never reuse a retired opcode.
- **`0xC0`–`0xFF` is the extension range.** These carry an explicit `u8` length
  after the opcode, so any decoder can step over them blind.

All additions after v1 go in the extension range. `kdp_op_payload_length()` in
[`src/kdp_protocol.h`](../src/kdp_protocol.h) is the shared implementation of
this walk and is the one function a client port must match exactly.

### 3.3 Transport framing

Each BLE notification carries a 4-byte header, ~1.6% of a 247-byte MTU:

```
u8 frame_seq     increments per frame, wraps
u8 chunk_index   0-based
u8 chunk_count   known up front; the encoder completes a frame before any of it ships
u8 flags         bit 0 = FINAL
```

A client accumulates chunks for one `frame_seq`. **If a chunk arrives whose seq
differs from the partial frame in hand, that partial frame is discarded.** That
single rule is what makes a dropped chunk cost exactly one frame, and what makes
the drop-stale policy safe: abandoned chunks can never blend into the next frame.

Render only on `FINAL`. A frame without a trailing `END_FRAME` is incomplete and
must be discarded.

## 4. Progressive images

`BLIT` references a resource by id. Resources arrive out of band on the same
stream and are versioned by level of detail:

```
RES_DECLARE(res=7, kind=IMAGE, lod=0, 32x32, RGB565, 2048)
RES_CHUNK  (res=7, offset=0,  …)          ← ~1 KB, lands in a frame or two
RES_COMMIT (res=7, crc32)                 ← now renderable
…background…
RES_DECLARE(res=7, kind=IMAGE, lod=1, 240x240, JPEG, 18000)
RES_CHUNK  (res=7, …) × n                 ← streams behind live frames
RES_COMMIT (res=7, crc32)                 ← replaces LOD 0
```

Client rules:

1. Render the **highest committed LOD** held for a resource.
2. **Never render a partially received LOD.** `RES_COMMIT` is the barrier; until
   it arrives the new LOD does not exist as far as drawing is concerned.
3. A `BLIT` of a resource with no committed LOD **draws nothing**. It must not
   blank the frame, substitute a placeholder, or stall the stream.
4. `RES_EVICT` frees a resource. Clients may also evict under memory pressure;
   the device will re-send on the next `BLIT` that misses.

Two conventions (frozen for v1):

- **`RES_COMMIT` commits the most recently declared LOD of that resource.**
  The wire carries only `res + crc32`; the commit applies to the LOD being
  streamed. A device that commits LODs out of declaration order is a
  protocol violation.
- **A glyph atlas is a resource whose id equals its `font_id`.** A
  `FONT_FACE` with `KDP_FONT_FLAG_HAS_ATLAS` refers to the atlas resource
  `res == font_id` (kind `GLYPH_ATLAS`); the atlas flows through the same
  DECLARE/CHUNK/COMMIT pipeline as images. This keeps the binding off the
  wire — there is no field for it.

This is deliberately how a web page loads: something correct and legible
immediately, sharpening as bandwidth allows.

## 5. Fonts

`FONT_FACE` declares a face and its fallback. `fallback_font_id` chains to
another declared face, or `KDP_FONT_FALLBACK_SYSTEM` (`0xFF`) to stop at the
client's own system font. **`TEXT`'s `(x, y)` is the top-left of the text
run** (not the baseline) — all renderers, on-device and client, anchor the
same way so positions agree. Resolution order for a `TEXT` op:

1. A committed glyph atlas for that `font_id`, if the face set
   `KDP_FONT_FLAG_HAS_ATLAS` and the atlas has arrived.
2. A local font matching `family` + `weight` + italic/monospace flags.
3. The face named by `fallback_font_id`, resolved by the same rules.
4. The system font.

Text is therefore legible on the very first frame, using a substitute face, and
sharpens if an atlas arrives later — the same contract as `@font-face` with a
`font-family` fallback list. Metrics will differ between substitute and final
face; clients should re-layout on atlas commit rather than assume stability.

## 6. Implementation

| File | Role |
|---|---|
| [`src/kdp_protocol.h`](../src/kdp_protocol.h) | Wire definitions, length table, colour helpers. No dependencies. |
| [`src/kdp_encoder.c`](../src/kdp_encoder.c) | Display-list encoder into a caller-owned buffer. |
| [`src/kdp_transport.c`](../src/kdp_transport.c) | Chunking and the drop-stale policy. |
| [`src/kdp_stream.c`](../src/kdp_stream.c) | Double-buffered frame arenas + transport, wired into `display_service`. |
| [`tests/test_kdp_encoder.c`](../tests/test_kdp_encoder.c) | Byte-offset assertions and a full opcode round-trip walk. |
| [`tests/test_kdp_transport.c`](../tests/test_kdp_transport.c) | Reassembly, drop-stale, bounded latency, malformed input. |

The encoder and transport are freestanding C11 with no hardware or BLE
dependency, which is why they run on the host under ASan/UBSan in CI.

**Two arenas, not one.** The transport does not copy. Frame N can still be going
out while frame N+1 is encoded, so a second arena is required or the encoder
would overwrite bytes the radio has not read yet. At `KDP_STREAM_ARENA_BYTES`
(1 KiB) that is 2 KiB of SRAM.

### Sketch API

WASM sketches call these host imports (`src/wasm_engine.c`):

```
clear(i32 rgba)
fill_rect(i32 x, i32 y, i32 w, i32 h, i32 rgba)
circle(i32 cx, i32 cy, i32 r, i32 rgba)
text(i32 x, i32 y, i32 font, i32 size, i32 rgba, ptr utf8, i32 len)
blit(i32 x, i32 y, i32 w, i32 h, i32 res, i32 alpha)
```

`rgba` is `0xRRGGBBAA` (NemaGFX's convention, used throughout this repo).

`text` bounds-checks its guest pointer with `wasm_runtime_validate_app_addr()`
before dereferencing. Skipping that would let a sketch read arbitrary firmware
memory straight onto the wire.

## 7. Where this stands

Working on hardware, verified 2026-07-25 on probe `1160003512`:

- Wire format, encoder, transport, stream, host tests (8/8 under sanitizers).
- `display_service` tap, WASM host imports, `circle` rasterised locally
  (`nema_fill_circle`, or a scanline span fallback).
- **BLE carriage.** KDP chunks ship on characteristic `…1003` (notify), one
  chunk per callback, silent when the stream is idle.
- **Single application.** BLE, WASM, display and KDP link into one FreeRTOS
  image; the mutually exclusive build profiles are gone.

Measured live: 634 frames rendered from the WASM sketch, 634 KDP frames
submitted, 0 overflowed, HCI 61 tx / 61 rx.

`frames_dropped` sat at 633 in that run, which is the drop-stale policy behaving
correctly rather than a fault: with no client connected nothing drains the
stream, so each new frame supersedes the one before it and latency stays bounded
at one frame. A rising drop count while a client *is* connected is the signal
that the renderer is outrunning the link.

Still to do, in dependency order:

1. ~~**Client decoder.**~~ Done. A Swift port of `kdp_op_payload_length()`
   (`ios/KDPKit`) plus the raylib desktop mirror (`desktop/kin_mirror.c`) both
   render the frozen v1 format; conformance fixtures live in `tests/fixtures/`.
2. ~~**Frame pacing.**~~ Done. `frame_timer_handler()` re-arms the timer *before*
   rendering rather than after, so the period is `max(33 ms, render)` instead of
   33 ms plus render time, and render cost no longer leaks into the cadence as
   jitter. The connection interval moved with it: 30–50 ms sat above the frame
   period and beat against it, and is now 15–30 ms.
3. ~~**MTU negotiation.**~~ Done. `ble_event()` now resets the stream to the
   23-byte minimum on `NS_BLE_EVENT_CONNECTED` and raises it on
   `NS_BLE_EVENT_MTU_UPDATED`, which iOS drives to 247. Payload capacity goes
   from 16 bytes to 240, so a typical frame ships in one notification instead
   of nine. Measured with a phone attached: 518 frames submitted, 505
   completed, 13 dropped — the drops are the brief window before the client
   negotiates. Before this, `frames_completed` was stuck at 0 and every frame
   was superseded mid-send, which presented on the client as a permanent
   `WAITING`.
4. ~~**On-device text and images.**~~ Done. `src/kin_font.c` provides the baked
   glyph store; `src/kdp_images.c` decodes RGB565/RGB565A with per-pixel alpha.
   `display_service_text()` / `display_service_blit()` rasterise on the panel
   *and* record to the stream, so a sketch's TEXT/BLIT now shows identically on
   the device and the mirror. JPEG/PNG resources are declared but not decodable
   on-device yet (BLIT draws nothing for them, matching the client rule).
 5. **Resource sender.** The encoder can emit `RES_*`, and the on-device
    resource sender (`src/kdp_resource_sender.c`) now streams declared LOD
    chains to connected clients behind live frames; driving it from a sketch
    (registering assets + LOD escalation triggers) is the remaining consumer
    step.
