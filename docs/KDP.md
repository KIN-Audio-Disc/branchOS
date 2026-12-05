# KDP — KIN Display Protocol

**Status:** live contract. The device wire is currently version 4; its opcode
table, payload layouts, header constants and CRC are projected from the pinned
kin-engines `kdp/ops/ops.json` by `tools/check_generated.py` into
`src/kdp_protocol_table.inc`. This document states the rules those bytes
implement; the generated table is the only place their exact numbers live.
The retired v2 companion contract was removed when the last v2-named client
and fixtures went away.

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

### 3.0 Frame header

Every display list begins with a 6-byte header and ends with an `END_FRAME`
that carries a CRC over everything after the header:

```
u8 version       KDP_VERSION (currently 4, from the pinned op table)
u8 frame_seq     the codec's frame counter (informational; see 3.3)
u8 chunk_index   0 — the codec does not slice
u8 chunk_count   1
u8 flags         dialect bit 0; other bits reserved 0 here
u8 reserved      0
```

The version byte is on the wire so a mismatched client notices at byte 0
instead of misparsing an opcode. The CRC is **CRC-16/CCITT-FALSE** (poly
`0x1021`, init `0xFFFF`, no reflection, no final xor) over every payload byte
from the end of the header up to and excluding the `END_FRAME` opcode. Known
answer: `0x29B1` for `"123456789"`. `KDP_CRC_OFFSET(flags)` in the generated
table names the CRC start; it depends on the dialect bit.

**Validation order is part of the contract.** A client walks the op list
computing payload sizes and draws nothing, checks the CRC, and only then
renders. A truncated or corrupt frame must leave the framebuffer byte-identical.

The authoritative op table is **not** in this repository: it is
`kdp/ops/ops.json` in `kin-engines`, with generated layout and wire header under
`kdp/ops/generated/`. `gyrfalcon/ops/ops.json` is the gated compatibility mirror
at the pinned commit; `tools/check_generated.py` reads the `kdp/ops/` copy, so a
mirror that drifts cannot silently become the authority. The committed byte
vectors `tests/vectors/kdp_v5_core.hex` and `kdp_v5_scene.hex` are verbatim
copies of the pin's vectors, and `tests/test_kdp_encoder.c` must reproduce them.

### 3.1 Opcodes

Opcode numbers, names, payload layouts and lengths come from
[`src/kdp_protocol_table.inc`](../src/kdp_protocol_table.inc), which is
GENERATED from the pin — they are deliberately not duplicated in prose here.
Every core op has a `KDP_OP_<NAME>_PAYLOAD` and a field-offset macro, so an
encoder or decoder that spells a length itself is a bug the pin check catches.

The core range `0x00`–`0xBF` is frozen. Two of its retired numbers, `0x06`
(TEXT) and `0x07` (BLIT), stay unallocated: the live text and image rows are
`TEXT_RUN` and `IMAGE` in the extension space, with different field layouts.
A frame carrying a retired number is refused as malformed, never re-meant.
`tests/test_kdp_encoder.c` walks every pinned op rather than spot-checking a
few, which is how the CIRCLE/CLIP length confusion was caught.

### 3.2 Forward compatibility

`0x00`–`0xBF` is the frozen core range: never add to it, never change a length,
never reuse a retired opcode. `0xC0`–`0xFF` is the extension range, and header
flags bit 0 selects how it is walked:

- **Flag set:** each extension op carries a generated `u8` payload length after
  its opcode, so a decoder can step over an op it does not know.
- **Flag clear:** the extension range is CLOSED. A known op takes the payload
  bytes the pin declares; an unknown op is refused, not skipped by guessing
  at its first payload byte.

`kdp_op_payload_length_dialect()` in the generated table implements both walks;
`kdp_frame_op_payload_length()` reads the flag from the header. The legacy
four-argument `kdp_op_payload_length()` keeps the flagged channel for callers
that cannot change. Every live device frame uses the flag-clear dialect, and
the desktop decoder walks it with `KDP_FRAME_FLAGS_CLEAR`.

### 3.3 Transport framing

The header above is the codec's view of one display list, which is never
sliced (`chunk_index`/`chunk_count` are always `0`/`1`). The transport rewrites
those two fields as it slices the same header for notifications — one 6-byte
header, not two (~2.4% of a 247-byte MTU). `version`, `frame_seq`, `flags` and
`reserved` are unchanged by slicing.

`frame_seq` is authoritative for reassembly. A chunk whose seq differs from the
partial frame in hand discards that partial frame, so a dropped chunk costs
exactly one frame and abandoned chunks cannot blend into the next one. There
is no FINAL bit: a frame is complete when `chunk_index + 1 == chunk_count`.
`flags` is dialect-only (bit 0 is `KDP_FLAG_EXTENSIONS`); CHECKPOINT/RESYNC
travel as bits in the defined `u8 flags` field of a `FONT_FACE` op placed first
in the payload, inside the CRC. The pin's frame reader refuses any other header
bit, and 0x84 is a core opcode so both dialects walk it identically.
A frame without `END_FRAME` is incomplete and is discarded; so is one whose
CRC does not cover its payload under the active dialect.

## 4. Progressive images

`IMAGE` references a resource by id. Resources arrive out of band on the same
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
3. An `IMAGE` of a resource with no committed LOD **draws nothing**. It must not
   blank the frame, substitute a placeholder, or stall the stream.
4. `RES_EVICT` frees a resource. Clients may also evict under memory pressure;
   the device will re-send on the next `BLIT` that misses.

This is deliberately how a web page loads: something correct and legible
immediately, sharpening as bandwidth allows.

## 5. Fonts

`FONT_FACE` declares a face and its fallback. `fallback_font_id` chains to
another declared face, or `KDP_FONT_FALLBACK_SYSTEM` (`0xFF`) to stop at the
client's own system font. Resolution order for a `TEXT_RUN` op:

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
| [`src/kdp_protocol.h`](../src/kdp_protocol.h) | Wire definitions, colour helpers and the include of the generated table. |
| [`src/kdp_protocol_table.inc`](../src/kdp_protocol_table.inc) | GENERATED from the pin: opcode enum, payload lengths, field offsets, dialect walks. |
| [`desktop/kdp_decoder.h`](../desktop/kdp_decoder.h), [`desktop/kdp_client.c`](../desktop/kdp_client.c) | Desktop wire translator and mirror runtime; the same bytes, no second table. |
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

Live: the pin-derived wire (v5), encoder, transport, stream, uplink, resource
sender, host conformance vectors, the freestanding desktop decoder/client and
the miniBLE carriage used by the mirror. Gyrfalcon is the software render half;
the compositor applies the round mask. The desktop companion renders the
device's own commands; the iOS mirror was deleted by owner decision and is not
being ported.

Remaining work is product wiring, not wire design: drive catalog rows onto the
panel through `display_service`, finish the miniBLE transport swap in the
firmware image, and keep the desktop mirror in lockstep with pin bumps. See
[ROADMAP.md](ROADMAP.md) for the owned sequence and [GATES.md](GATES.md) for
what each gate proves.
