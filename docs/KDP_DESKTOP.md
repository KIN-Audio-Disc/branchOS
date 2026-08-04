# KDP Desktop Mirror & Fixture Replay

The desktop companion app (`desktop/`) gains a **Mirror** tab that renders KDP
display lists, plus a headless replay tool (`tools/kdp_replay.py`) that audits
the shared fixture corpus against the wire format.

**Byte-exact by construction.** The desktop client does not port the KDP
decoder — it *includes* the firmware's own sources:

- `src/kdp_protocol.h` (the frozen length table and opcode structs)
- `src/kdp_transport.c` (chunk framing constants)

`desktop/kin_mirror.c` compiles both into its translation unit, so a frame
that decodes on the panel decodes identically here. There is no second
implementation to drift. `desktop/CMakeLists.txt` builds `kin_mirror.c` as an
object library with `-Wall -Wextra -Wpedantic -Werror` and an include path
into `../src`.

---

## 1. The mirror client — `desktop/kin_mirror.h` / `kin_mirror.c`

Freestanding C11, no raylib, no platform headers, no heap. All state lives in
`kin_mirror_t` (one static allocation in the app; an opaque blob for the
replay tool).

### 1.1 Feeding

```c
kin_mirror_event_t kin_mirror_feed_chunk(kin_mirror_t *, const uint8_t *chunk, size_t len);
kin_mirror_event_t kin_mirror_feed_frame(kin_mirror_t *, const uint8_t *frame, size_t len);
```

`feed_chunk` takes one transport record
(`[u8 seq][u8 index][u8 count][u8 flags b0=FINAL]` + payload) and reassembles
per docs/KDP.md §3.3: a chunk whose `seq` differs from the partial frame in
hand discards that partial frame (drop-stale). Duplicate chunks are ignored; a
gap means the frame can never complete and it is discarded when FINAL arrives.
`feed_frame` skips transport entirely (raw `frames/*.kdp`).

### 1.2 Presentation rule

A frame is **presented** (canvas updated, `frames_presented` incremented) only
when it arrives complete **and** ends with `END_FRAME`. Everything else is
discarded whole:

| Event | Meaning |
|---|---|
| `FRAME_RENDERED` | FINAL + `END_FRAME`: canvas updated |
| `FRAME_INCOMPLETE` | FINAL arrived without `END_FRAME`, or chunks missing |
| `FRAME_DECODE_ERR` | unknown core opcode or payload overruns the frame |
| `FRAME_TOO_COMPLEX` | > `KIN_MIRROR_MAX_FRAME_OPS` ops; frame dropped whole |
| `STALE_DROPPED` | a new `seq` discarded a partial frame |
| `BAD_INPUT` | malformed chunk header / oversized payload |

`END_FRAME` must be the **last** byte of the frame; trailing bytes after it
are treated as a decode error. The canvas is double-buffered: drawing goes
into `working`, which is copied to `presented` only on a clean frame, so a
dropped frame never leaks partial pixels. Resource mutations (`RES_CHUNK`,
`RES_COMMIT`) are *not* rolled back on a dropped frame — an uncommitted LOD is
simply not renderable, which is exactly the §4 contract.

### 1.3 Drawing semantics

Coordinates are signed 16-bit and may lie outside the 240×240 canvas; every
op clips to both the canvas and the current `CLIP` rect.

- **CLEAR** — fills the whole canvas (ignores clip), like the device's clear.
- **RECT** — filled rectangle.
- **RECT_ROUND** — filled rounded rectangle; radius clamped to `min(w,h)/2`;
  corners are quarter circles (pixel inside if within the core rect or within
  `r` of the corner centres).
- **CIRCLE** — filled disc, inclusive radius (integer math, int64 squared
  distances).
- **LINE** — thick segment, `width` pixels centred on the ideal line. A pixel
  is covered when `4·d² ≤ (width-1)²` (width 1 paints exactly the segment
  pixels; int64 arithmetic with an overflow guard).
- **TEXT** — rendered with a built-in 5×7 bitmap font (public-domain font8x5,
  embedded), scaled by `scale = max(1, (size+3)/7)`, advance 6·scale px.
  ASCII 0x20–0x7E paint glyphs; every other byte (multi-byte UTF-8 included)
  paints the U+FFFD substitute block. `FONT_FACE` declarations are tracked and
  logged; glyph-atlas commits are **not** rasterised yet — this is the "start
  with a local font" step of the docs/KDP.md §5 fallback chain, with
  re-layout on atlas commit still to come.
- **BLIT** — renders the highest **committed** LOD held for the resource:
  RGB565 and RGB565A are rasterised (nearest-neighbour scaling; per-pixel
  alpha for RGB565A combined with the op's `alpha`); JPEG/PNG LODs are tracked
  but not rasterised (`blits_undecoded`); a resource with **no** committed LOD
  draws nothing (`blits_missed`) — never a placeholder, never a stall.
- **CLIP / CLIP_RESET** — intersect / reset the clip rect. Clip is per-frame
  (reset at the start of every decode).
- **Extension ops (0xC0–0xFF)** — skipped blind using the explicit length
  byte, and logged as `EXT_0xNN`.

### 1.4 Resources

`RES_DECLARE` allocates `byte_length` bytes from a 256 KiB block pool (a
first-fit free list inside `kin_mirror_t`; no malloc). `RES_CHUNK` copies at
`offset` (clamped to the LOD's bounds). `RES_COMMIT` marks a LOD renderable
**only** when its data is complete **and** its IEEE CRC32 matches — a wrong or
stale CRC leaves the LOD uncommitted (`crc_mismatches`). `RES_EVICT` frees all
LODs of a resource. 16 resource ids × 4 LODs.

### 1.5 Op log and the JSON dump

Every decoded frame records its ops (`opcode`, canonical `name`,
`payload_bytes` = `kdp_op_payload_length()` result, named fields). The dump is
pure ASCII JSON — STR fields are `\u00XX`-escaped outside 0x20–0x7E, DATA
fields are lowercase hex — so it parses anywhere:

```json
{"frame":1,"presented":true,"event":"RENDERED",
 "decoded_payload_bytes":22,"frame_bytes":26,
 "ops":[{"op":1,"name":"CLEAR","payload_bytes":2,"fields":{"colour":4358}},
        {"op":4,"name":"CIRCLE","payload_bytes":8,
         "fields":{"cx":120,"cy":120,"r":48,"colour":64000}},
        {"op":6,"name":"TEXT","payload_bytes":12,
         "fields":{"x":8,"y":200,"font":0,"size":14,"colour":65535,"text":"KIN"}},
        {"op":0,"name":"END_FRAME","payload_bytes":0,"fields":{}}]}
```

`decoded_payload_bytes` is the sum of `payload_bytes` over the frame's ops —
i.e. the total bytes after the opcode bytes, exactly what
`kdp_op_payload_length()` accounts for. The op log is valid until the next
feed call.

### 1.6 Canonical field names (the oracle vocabulary)

| Op | Fields |
|---|---|
| CLEAR | `colour` |
| RECT | `x y w h colour` |
| RECT_ROUND | `x y w h colour radius` |
| CIRCLE | `cx cy r colour` |
| LINE | `x0 y0 x1 y1 width colour` |
| TEXT | `x y font size colour text` |
| BLIT | `x y w h res alpha` |
| CLIP | `x y w h` |
| RES_DECLARE | `res kind lod w h fmt bytes` |
| RES_CHUNK | `res offset data` (hex) |
| RES_COMMIT | `res crc32` |
| RES_EVICT | `res` |
| FONT_FACE | `font flags weight fallback family` |
| EXT_0xNN | `data` (hex, payload after the length byte) |

All ints are the raw little-endian wire values (colours are RGB565).

---

## 2. The Mirror tab — `desktop/main.c`

The Mirror tab (4th sidebar entry, after Catalog) replays the shared fixture
corpus through the mirror and shows the presented 240×240 canvas at 1.6× with
a point filter. KDP frames travel over BLE, not the CDC line protocol the
other tabs use, so there is no live link here — the tab is a replay surface
for the fixture corpus and dropped `.kdp` files.

- **Fixtures** are found in `$KDP_FIXTURES_DIR`, or `tests/fixtures/kdp`
  relative to the working directory (searched up to six levels up), or
  **dragged onto the window**.
- Click a fixture to load; **Play/Pause** (or Space), **Step** (or →), and
  **Restart** (or R). Playback paces one decoded frame per tick (~60 fps).
- The left column lists `streams/…` and `frames/…`; the right side shows the
  canvas, a status line (frame count, presented/incomplete/dropped, ops), and
  the last frame's op JSON (wrapped).
- Files under `streams/` are fed chunk-wise; files under `frames/` are fed as
  raw payloads. A stream whose chunk capacity cannot be determined shows an
  error asking for `"chunk_payload"` in the sidecar oracle (see §4).

---

## 3. The replay tool — `tools/kdp_replay.py`

Decodes fixtures with the **same C decoder** as the desktop app: it compiles
`desktop/kin_mirror.c` (which includes the `src/` wire sources) into a tiny
shared object with `cc` and drives it through ctypes. There is no Python
decoder — the replay is byte-exact by construction, and `cc` failing is a
hard error.

```
python3 tools/kdp_replay.py [--fixtures-dir DIR] [-s streams/x.kdp] [-f frames/x.kdp]
                            [--interactive] [--list] [--verbose] [--dump-dir DIR]
                            [--allow-missing-oracle] [--build-dir DIR] [--keep-build]
```

**Headless (default)** — decodes every selected fixture, renders each frame
into the mirror's offscreen 240×240 RGB565 canvas, and compares the decoded op
lists against each fixture's `<name>.json` oracle. Prints a per-fixture line
(frame count, stale drops, op counts) and exits **0 iff every fixture matches
its oracle**; 1 on any mismatch or missing oracle (unless
`--allow-missing-oracle`); 2 on usage/build errors. Deterministic: fixed
sorted order, no timing, no randomness, no sleeps. `--verbose` prints every
frame's op list; `--dump-dir` writes the final presented canvas per fixture as
a P6 PPM.

**Interactive (`--interactive`)** — raylib window (the optional `raylib` PyPI
binding; `pip install raylib`): click a fixture, Space play/pause, Right step,
R restart, Up/Down select, wheel scrolls the list. The canvas is shown at 2×
with per-frame updates.

### 3.1 Oracle schema

`<name>.json` sits next to the fixture (or in the fixture root). All fields
are optional; anything present is compared strictly:

```json
{
  "chunk_payload": 32,
  "frames": [
    {"presented": true, "decoded_payload_bytes": 10,
     "ops": [{"op": 1, "name": "CLEAR", "payload_bytes": 2,
              "fields": {"colour": 4369}}]}
  ],
  "ops": [ ... flattened across frames ... ],
  "decoded_payload_bytes": 31
}
```

- `frames` — one entry per **decoded** frame (FINAL received), presented or
  not, in order: count must match, and each entry's `presented`,
  `decoded_payload_bytes` and `ops` are compared when present.
- `ops` (top level) — flattened across frames in decode order.
- `decoded_payload_bytes` (top level) — the stream total.

Per-op comparison: `op` (opcode) and `name` when present, `payload_bytes`
when present, and every `fields` key present in the oracle. A decode-error
frame contributes the ops decoded up to the failure; an incomplete frame
contributes everything it decoded.

---

## 4. Stream fixture format and chunk capacity

`streams/*.kdp` is the byte output of `src/kdp_transport.c`: records of
`[u8 seq][u8 index][u8 count][u8 flags b0=FINAL]` + payload. Because the
format has no per-chunk length field, the parser needs the fixture's chunk
capacity:

1. the oracle's `"chunk_payload"` field (recommended), or
2. inference: within a frame, every non-final chunk carries the same payload
   length, so the distance between the first two records of a frame pins it
   exactly, or
3. a single-record stream (one frame, one FINAL chunk) needs no capacity — the
   payload runs to EOF.

The parser validates headers structurally (index < count; FINAL implies
index == count-1; a frame of `count` chunks needs ≥ 5 bytes/chunk) and scores
candidate parses by completeness (a record scores 1 when FINAL or continued
by the next record), so the true boundaries win over random payload windows —
while still accepting streams that deliberately drop frames mid-way. The
desktop tab implements the same rules with the sidecar-first policy and shows
a clear error when capacity is undeterminable.

**Fixture author note:** the transport starts `frame_seq` at 1 (memset 0 then
increment on first submit) and increments per submitted frame; a fixture that
splices chunks from multiple transport instances must rewrite the seq bytes to
tell a coherent story (that is how drop-stale fixtures are made).

---

## 5. Status and limitations

- Wire format, transport reassembly, op decode and the software renderer are
  implemented, unit-exercised against fixtures built with the firmware's own
  encoder + transport, and integrated into the desktop app.
- JPEG/PNG LODs, glyph-atlas fonts, and `RES_EVICT`-under-pressure are
  tracked but not rasterised; text uses the embedded 5×7 substitute face.
- The Mirror tab is replay-only: KDP is carried by BLE (characteristic
  …1003), so a live mirror needs the BLE client, not the CDC link this app
  uses.
