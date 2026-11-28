# KDP — KIN Display Protocol

**Status:** v1 wire format frozen. Encoder, transport and stream implemented and
unit-tested. Not yet carried over BLE — see [Where this stands](#where-this-stands).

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

### 3.0 Frame header (v2)

Every display list begins with a 6-byte header, and ends with an `END_FRAME`
that carries a CRC over everything in between:

```
u8 version      2

u8 frame_seq    the codec's frame counter (informational; see 3.3)
u8 chunk_index  0 — the codec does not slice

u8 chunk_count  1

u8 flags        0

u8 reserved     0
```

`version` is why this exists. Until v2 the version was a compile-time constant
both ends had to agree on out of band, so a mismatched client misparsed byte 0
of the first opcode with no way to notice. Now byte 0 says which wire this is.

The CRC is **CRC-16/CCITT-FALSE** (poly `0x1021`, init `0xFFFF`, no reflection,
no final xor) over every payload byte from the end of the header up to and
excluding the `END_FRAME` opcode. Known answer: `0x29B1` for `"123456789"`.

**Validation order is part of the contract.** A client walks the op list computing
payload sizes and draws nothing, checks the CRC, and only then renders. A frame
that is truncated or corrupt must leave the framebuffer byte-identical —
"rejected" and "half drawn" are indistinguishable to a user looking at a panel.

The authoritative op table is **not** in this repository: it is
`kdp/ops/ops.json` in `kin-engines`, with the generated layout and wire header
under `kdp/ops/generated/`. `gyrfalcon/ops/ops.json` is the gated compatibility
mirror at the pinned commit: `tools/check_generated.py` reads the `kdp/ops/`
copy, so a mirror that drifts cannot silently become the authority here. A
committed byte vector lives at `gyrfalcon/ops/vectors/`. `tests/vectors/kdp_v2_core.hex`
here is a copy, and `tests/test_kdp_encoder.c` builds the same scene with this
encoder and requires the exact same bytes.

### 3.1 Opcodes

Payload lengths are given in bytes, excluding the opcode byte itself.

| Op | Name | Len | Payload |
|---|---|---:|---|
| `0x00` | `END_FRAME` | 2 | `u16` crc16 (see 3.0) |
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

> **OPEN — the extension range and the v2 table disagree (2026-11-02).** While
> this document was being written the authoritative table (`ops.json` v2) claimed
> `0xC0`/`0xC1` for `INPUT_DESC`/`INPUT_STATE`, and it also closed the wire: an
> unknown opcode cannot be skipped, because payload length is not self-describing.
> That is the opposite of the rule above. Both designs are defensible and they
> cannot both be true:
>
> 1. **Keep the extension range** and carve the input ops out of it (they move to
>    `0xC0`-as-`INPUT_*` only by convention, or to fresh opcodes above `0xC2`).
>    Cost: a decoder must still learn every op's length, so the range buys
>    forward-compatibility only for clients that were written to skip blind.
> 2. **Adopt the closed wire** (the kin-engines rule): `0xC0`–`0xFF` stops being a
>    free space, adding an op becomes a decoder-visible change, and the version
>    byte becomes the only compatibility lever. Cost: a firmware update to the
>    mirror for every new primitive, which is cheap here because the browser host
>    ships with the firmware image.
>
> Nothing in the shipped image emits an extension opcode (`kdp_encode_extension`
> has no production caller), so this is a decision, not a migration. Until it is
> made, this document is deliberately the only place the two rules are both
> written down.

### 3.3 Transport framing

The frame header (3.0) describes the **codec's** view of one display list, which
is never sliced: `chunk_index`/`chunk_count` are always `0`/`1`. Slicing for the
link is the transport's business and uses its own 4-byte per-notification header,
~1.6% of a 247-byte MTU:

```
u8 frame_seq     increments per frame, wraps
u8 chunk_index   0-based
u8 chunk_count   known up front; the encoder completes a frame before any of it ships
u8 flags         bit 0 = EXTENSIONS (KDP v2 authority); other bits reserved 0
```

Two layers, two counters: the transport's `frame_seq` is authoritative for
reassembly, and the frame header's copy is informational. A frame is accepted for
shipping only if `kdp_encoder_ok()` — an overflowing arena drops the whole frame
rather than sending a truncated display list.

A client accumulates chunks for one `frame_seq`. **If a chunk arrives whose seq
differs from the partial frame in hand, that partial frame is discarded.** That
single rule is what makes a dropped chunk cost exactly one frame, and what makes
the drop-stale policy safe: abandoned chunks can never blend into the next frame.

Render only on `FINAL`. A frame without a trailing `END_FRAME` is incomplete and
must be discarded — and in v2, so must a frame whose trailing CRC does not cover
its payload.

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

This is deliberately how a web page loads: something correct and legible
immediately, sharpening as bandwidth allows.

## 5. Fonts

`FONT_FACE` declares a face and its fallback. `fallback_font_id` chains to
another declared face, or `KDP_FONT_FALLBACK_SYSTEM` (`0xFF`) to stop at the
client's own system font. Resolution order for a `TEXT` op:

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

### Where row content comes from

KDP carries the *drawing commands*; it does not carry the music. The content of
a row — title, folded artist line, track number, duration — comes from the
mounted catalog pack through [`src/catalog_mount.c`](../src/catalog_mount.c),
which reads it in place through a storage vtable with no heap and no whole-pack
read. See [CATALOG.md](CATALOG.md).

The two paths meet at the `text` call: the row draw resolves a title from the
pack, then issues `text` like any other draw, and the encoder mirrors it. KDP
never sees the pack, and the pack never learns what the wire looks like — which
is what keeps a 1.05 MB image and a 200-byte frame from having to negotiate.

## 7. Where this stands

Implemented and tested:

- Wire format, encoder, transport, stream, host tests (9/9 passing under
  sanitizers), `display_service` tap, WASM host imports.
- `circle` rasterises locally too — GPU via `nema_fill_circle`, otherwise a
  scanline span fallback.

Not yet done, in dependency order:

1. **Catalog rows on screen.** The mount and the wire both exist and neither
   calls the other yet: `src/catalog_mount.c` is wired into the host test target
   only, not into `ap510dl_template` ([CATALOG.md](CATALOG.md) §7).
2. **BLE carriage.** No GATT characteristic ships KDP chunks yet. `kdp_stream`
   exposes `kdp_stream_next_chunk()` ready for a notify path.
3. **Unified build.** *This is the blocker.* `CMakeLists.txt` puts
   `AP510_ENABLE_BLE` and the creative runtime in an `if/else`, so BLE and
   WASM/display cannot currently exist in one image — and KDP needs both by
   definition. Resolving it means linking Cordio, NemaGFX, WAMR and FreeRTOS
   together and re-checking the SRAM budget against the 2 KiB of arenas and the
   115 KB framebuffer.
4. **Client decoder.** A Swift port of `kdp_op_payload_length()` plus a
   `Canvas` renderer.
5. **On-device text and images.** `TEXT` and `BLIT` are mirrored to clients but
   not rasterised on the panel; that needs a glyph store and an image decoder.
6. **Resource sender.** The encoder can emit `RES_*`, but nothing yet chooses
   what to send or drives LOD escalation.
