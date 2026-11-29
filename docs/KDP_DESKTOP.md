# KDP v2 Desktop Mirror & Replay

The desktop companion app (`desktop/`) is the **first KDP v2 client**
(docs/KDP_V2.md, docs/GYRFALCON.md). It renders the device's UI from the v2
GPU instruction stream — display list, not pixels — and provides the headless
replay tool that proves pixel parity against the device's Gyrfalcon software
rasteriser without hardware.

Four pieces, all in `desktop/`:

| File | Role | Deps |
|---|---|---|
| `kdp_v2_decoder.{h,c}` | Wire → render-command translation: the frozen v2 length table, 6-byte chunk header, END_FRAME CRC-16, one command struct per op | freestanding C11 |
| `kdp_v2_client.{h,c}` | Mirror runtime: chunk reassembly, checkpoint/resync recovery, retained frames/resources, clip/blend/transform state, the Gyrfalcon-mapped software rasteriser, uplink encoder | freestanding C11 |
| `kin_mirror.{h,c}` | The raylib Mirror tab: round mask, 30 Hz pacing, virtual input surface, INPUT_STATE echo readout, fixture replay, live bridge hook | raylib |
| `kin_replay.c` | Headless replay tool: chunk stream → framebuffer → P6 PPM for parity diffing | freestanding only |

`desktop/CMakeLists.txt` builds `kdp-v2-decoder` and `kdp-v2-client` as strict
(`-Wall -Wextra -Wpedantic -Werror`) object libraries shared by the app and
`kin-replay`; the replay tool links **no raylib**.

---

## 1. Why not "include the firmware sources" like v1

The v1 desktop mirror compiled `src/kdp_protocol.h` and `src/kdp_transport.c`
into its own TU, byte-exact by construction. For v2 that is not possible yet:
`src/kdp_protocol.h` still carries the frozen v1 table (the v2 move is
lockstep and `src/` is owned by the firmware lane), so the decoder
re-implements the **contract** of `kdp_op_payload_length()` — the same shape
(core range fixed lengths; extension range explicit `u8` length) — against the
v2 table of docs/KDP_V2.md §3.2, byte-for-byte. `kdp_v2_op_payload_length()`
is the single walk every v2 client must match, exactly as v1's was.

---

## 2. The decoder — `kdp_v2_decoder.{h,c}`

```c
bool kdp_v2_op_payload_length(uint8_t opcode, const uint8_t *payload,
                              size_t available, size_t *out_length);
bool kdp_v2_parse_chunk_header(const uint8_t *chunk, size_t length,
                               kdp_v2_chunk_header_t *out);
uint16_t kdp_v2_crc16(const uint8_t *data, size_t length);
kdp_v2_decode_result_t kdp_v2_decode_frame(const uint8_t *frame, size_t length,
                                           kdp_v2_cmd_t *cmds, size_t cmds_capacity);
```

- **Length table** — matches docs/KDP_V2.md §3.2 exactly: `END_FRAME=2`
  (now carries `u16 crc16`), `CLEAR=2`, `RECT=10`, `RECT_ROUND=11`,
  `CIRCLE=8`, `LINE=11`, `TEXT=9+n` (`n` at payload[8]), `BLIT=11`,
  `TRIANGLE=14`, `GRADIENT_LINEAR=10+3n` (`n` at payload[8]),
  `GRADIENT_RADIAL=8+3n` (`n` at payload[6]), `CLIP=8`, `CLIP_RESET=0`,
  `BLEND_MODE=1`, `TRANSFORM=36`, `TRANSFORM_RESET=0`, `RES_DECLARE=13`,
  `RES_CHUNK=8+n` (`n` at payload[6..7]), `RES_COMMIT=6`, `RES_EVICT=2`,
  `FONT_FACE=6+n` (`n` at payload[5]); `0xC0–0xFF` = `payload[0]+1`.
- **Chunk header** — 6 bytes (`version=2`, `frame_seq`, `chunk_index`,
  `chunk_count`, `flags` bit0 EXTENSIONS / other bits reserved 0,
  `reserved`). Structurally invalid headers (version ≠ 2, `chunk_count == 0`,
  `index >= count`) are rejected as `BAD_INPUT`.
- **CRC-16** — `END_FRAME` carries CRC-16/CCITT-FALSE: poly `0x1021`, init
  `0xFFFF`, no reflection or final XOR (check value "123456789" = 0x29B1),
  matching `src/kdp_encoder.c` `kdp_crc16()`. A mismatch drops the
  frame whole and requests a checkpoint. Only the FINAL `END_FRAME` of a
  frame is validated; a CHECKPOINT payload concatenates frames' ops, each
  still carrying its own historical END_FRAME, and its final END_FRAME CRC
  covers the whole prefix.
- **Command struct** — one fixed `kdp_v2_cmd_t` per op with named fields,
  gradient stops, and pointers into the frame for variable data (TEXT utf8,
  RES_CHUNK data, FONT_FACE family, extension payloads). The decoder is pure
  translation: no state, no rendering, no heap.

---

## 3. The client runtime — `kdp_v2_client.{h,c}`

### 3.1 Transport and recovery (docs/KDP_V2.md §3.1, §3.6)

```c
kdp_v2_event_t kdp_v2_client_feed_chunk(kdp_v2_client_t *, const uint8_t *chunk, size_t len);
kdp_v2_event_t kdp_v2_client_feed_frame(kdp_v2_client_t *, const uint8_t *frame, size_t len);
bool kdp_v2_client_poll_resync(kdp_v2_client_t *);  /* host sends RESYNC_REQUEST when true */
bool kdp_v2_client_history_frame(const kdp_v2_client_t *, size_t i, ...);
```

- The v1 drop-stale rule is unchanged: a chunk whose `frame_seq` differs from
  the partial frame in hand **discards** that partial frame. A chunk whose seq
  is not newer than the last completed frame is stale and dropped.
- Render only on `FINAL`, and only when the frame ends with `END_FRAME` **and**
  the CRC-16 verifies.
- **Every loss requests a checkpoint** (docs/KDP_V2.md §3.6.2): a superseded
  partial, a chunk-index gap, a whole-frame seq jump at completion, a missing
  `END_FRAME`, or a CRC mismatch all set the resync-pending flag; the host
  emits `RESYNC_REQUEST` and the device answers with a checkpoint.
- **Checkpoints are absolute.** A `CHECKPOINT` frame clears the canvas first
  and replays its ops, so a late joiner or a detected gap resyncs in one
  frame. Live frames draw on top of the presented canvas (v1 semantics).
- **Sync gate:** live frames are not presented until the first checkpoint
  renders (`synced`); a live frame before sync is dropped and requests a
  resync (the device sends a checkpoint immediately on connect, §3.6.4).
  `kdp_v2_client_force_sync()` is the testing override.
- **Retained frames:** the last `KDP_V2_CHECKPOINT_DEPTH` (8) complete,
  CRC-valid frame payloads are kept in a ring (`kdp_v2_client_history_frame`),
  exposed for verification against checkpoint contents.

### 3.2 Render state

`clip`, `blend_mode` and `transform` reset at **every frame start** (clip to
the full canvas, blend to `SRC`, transform to identity). This is required for
checkpoint correctness: a checkpoint concatenates several frames' ops, and
each frame must replay with the same initial state it had live.

### 3.3 Gyrfalcon pixel semantics (the parity-critical part)

The rasteriser implements docs/GYRFALCON.md §4 exactly as the firmware's
software rasteriser is specified: **16.16 fixed-point span math, integer-only,
no float** (the only float in the mirror is raylib UI layout, never pixels).

- **Transform model.** A non-identity `TRANSFORM` maps primitive *geometry*
  (vertices, corners, centres, the gradient axis) with round-half-up:
  `x' = (m00·x + m01·y + m02 + 0x8000) >> 16`; clip coordinates are
  device-space and never transformed. Rects transform via their
  top-left/bottom-right corners (staying axis-aligned for the diagonal
  matrices the fixtures use); circles and rounded-rect radii scale by the
  uniform scale factor; gradients transform their axis endpoints / centre.
  This is the exact model of the fixture generator (tools/kdp_v2_fixtures.py
  `Rasteriser.xf`) and passes parity byte-for-byte.
- **RECT** — half-open `[x, x+w) × [y, y+h)`, clipped to canvas + CLIP.
- **RECT_ROUND** — corner arc centres at `(x0+r, y0+r)` and
  `(x1-1-r, y1-1-r)`; a pixel is inside unless it lies in a corner zone
  outside the arc (midpoint test below). Radius scales with a uniform
  transform; it is NOT clamped to `min(w,h)/2` (the fixture convention).
- **CIRCLE / arc midpoint** — a pixel is inside iff its centre
  `(2x+1, 2y+1)` satisfies `(2x+1-2cx)² + (2y+1-2cy)² ≤ (2r)²` (the
  doubled-pixel-centre test, matching the fixtures exactly).
- **LINE** — integer Bresenham (both endpoints plotted); thickness draws
  `width` parallel lines at perpendicular offsets `-(w-1)/2 .. w/2` with unit
  step `(-dy, dx)/gcd(|dx|,|dy|)`; zero-length line draws one pixel.
- **TRIANGLE** — fixed-point edge functions at the doubled pixel centre;
  CCW winding (vertices swapped if the signed area is negative), inside iff
  all three edge values ≥ 0; zero area (degenerate) draws nothing.
- **GRADIENT_LINEAR / GRADIENT_RADIAL** — fill the current clip region (a
  gradient op has no geometry; the clip is the fill region). Linear: integer
  projection onto the transformed axis, `value = clamp(t,0,1)·255` (axis
  length 0 ⇒ 255). Radial: `value = isqrt((d²·255²)/r²)` at the doubled
  pixel centre, 255 beyond `r`. Stops interpolate per RGB565 channel (5/6/5,
  not 8-bit) in 16.16 with round-half-up; pixels beyond the last stop take
  the end-stop colour.
- **TEXT** — glyphs from the committed `GLYPH_ATLAS` (`res == font_id`):
  5×7 cells, cell index `ord(c)-0x20`, row-major over the atlas
  (`col = (idx·5) % w`, `row = (idx·5)//w · 7`), tinted by the TEXT colour
  with the atlas alpha plane, advance 6 px, `(x,y)` top-left. No atlas ⇒ the
  v1 5×7 substitute face (fallback; no golden coverage).
- **BLIT** — highest committed LOD (IMAGE kind only), nearest-neighbour
  `sx = (px-x0)·src_w/dw` (truncating), effective alpha
  `plane_alpha·alpha/255`; skip 0 / replace 255 / else blend. Blend mode
  governs compositing: `SRC` (default) replaces ignoring alpha; `SRC_OVER` /
  `SRC_IN` use the truncating channel formula
  `dst = (src·a + dst·(255-a)) / 255`; unknown modes degrade to `SRC_OVER`.
- **Resources** — unchanged v1 pipeline: DECLARE/CHUNK/COMMIT/EVICT, commit
  applies to the streaming LOD, a LOD is renderable only when complete **and**
  its IEEE CRC32 matches; a BLIT of a missing/uncommitted resource draws
  nothing. JPEG/PNG LODs are tracked but not rasterised (`blits_undecoded`).
- **The round mask is NOT applied here.** The canvas stays a 240×240
  rectangle (docs/GYRFALCON.md §3 layer 3); the Mirror tab and the replay
  tool's `--round` apply the inscribed-circle mask at compositor time.

### 3.4 Uplink (docs/KDP_V2.md §3.4–3.5)

```c
void kdp_v2_client_set_encoder(kdp_v2_client_t *, uint8_t enc, int16_t position);
size_t kdp_v2_client_encode_enc_state(kdp_v2_client_t *, uint8_t out[4]);
void kdp_v2_client_push_button(kdp_v2_client_t *, uint8_t btn, uint8_t state);
size_t kdp_v2_client_encode_btn_event(kdp_v2_client_t *, uint8_t out[4]);
void kdp_v2_client_note_input_echo(kdp_v2_client_t *, uint8_t last_btn_seq);
size_t kdp_v2_client_encode_resync_request(uint8_t out[1]);
```

- `ENC_STATE` (`[0x01][enc][i16 position]`) is a state-sync: absolute,
  lossy-ok, emitted on change (dirty flag), cleared after encode. The host
  paces the ≥4 Hz periodic resend.
- `BTN_EVENT` (`[0x02][btn][state][seq]`) is a sequenced event stream: each
  event gets the next `seq`, is retried on every encode until the device's
  `INPUT_STATE` echo (`last_btn_seq`) acknowledges it (reliable delivery,
  docs/KDP_V2.md §3.5). The downlink `INPUT_STATE` / `INPUT_DESC` extension
  ops update the descriptor and echo state automatically during decode.
- `RESYNC_REQUEST` (`[0x00]`) is the recovery control write.

---

## 4. The Mirror tab — `desktop/kin_mirror.{h,c}`

`kin_mirror_tab_t` (one static allocation in `main.c`) drives everything:

- **Fixtures** — `$KDP_FIXTURES_DIR` or `tests/fixtures/kdp_v2` (searched up
  six levels), root files plus one subdirectory level, sorted. A dropped
  `.kdp` file loads directly. Fixtures are **chunk-stream containers**:
  records of `[u16 LE chunk length][chunk bytes (6-byte v2 header + payload)]`
  (the repo's v1 container convention, extended to the 6-byte header).
- **Round mask** — the presented canvas is uploaded as RGBA with alpha 0
  outside the inscribed circle (centre 120,120, radius 120) and drawn over a
  dark panel: the masked corners show the tab background, exactly what the
  panel shows.
- **30 Hz pacing** — playback advances one frame per `1/30 s` (GetTime()),
  matching the wire's frame cadence.
- **Virtual input** — a wheel (mouse wheel / drag) drives the encoder uplink;
  a button sends DOWN on press, UP on release, and CLICK on a fast release.
  The uplink payloads are shown as hex (on a live link they would be written
  to the BLE write characteristic …1004).
- **Input echo** — the device's `INPUT_STATE` (encoder position, pressed
  mask, last applied button seq) and `INPUT_DESC` (encoders/buttons/flags/
  resolution) are shown under the virtual surface, so the virtual controls
  track what the panel reports.
- **Live BLE** — the `kin_live` bridge source spawns
  `tools/kdp_ble_bridge.py` (macOS BLE over a Unix socket) and feeds v2
  chunks through the same `kdp_v2_client_t`. The socket carries
  length-prefixed chunks (downlink) and uplink packets (app → bridge →
  BLE write characteristic …1004). `kin_live_poll` drains chunks and, while
  the bridge reports a connected link, flushes the client's pending uplink
  (encoder state-sync, unacknowledged button events, resync requests) back
  over the socket. With no device (or no …1004 characteristic) the bridge
  logs it and the mirror keeps working downlink-only.

---

## 5. The replay tool — `desktop/kin_replay.c`

```
kin_replay <file.kdp> [--out out.ppm] [--every DIR] [--frames N]
            [--chunk-payload N] [--round] [--verbose] [--no-presync-gate]
```

Plays a raw v2 byte stream through `kdp_v2_client_t` into the 240×240 RGB565
framebuffer and writes P6 PPMs — **the parity harness**: identical pixels to
the device software rasteriser means identical PPMs.

- **Input** — container records (`[u16 len][chunk]`, auto-detected) or raw
  fixed-capacity chunks (`--chunk-payload N`).
- **Output** — the final presented canvas to `--out` (default `<file>.ppm`),
  every presented frame to `--every DIR` as `frame_<n>.ppm`, with `--round`
  masking to the inscribed circle before writing.
- Deterministic: fixed order, no timing, no sleeps, no randomness. Exit 0 on
  a clean run, 1 on input/parse errors, 2 on usage errors.

---

## 6. Spec ambiguities resolved by this client (for @usb-kdp / @app-runtime)

1. **Gradient lengths.** `GRADIENT_LINEAR=10+3n` and `GRADIENT_RADIAL=8+3n`
   are implemented exactly as the §3.2 table states, with the **reserved
   byte** immediately after `n` (stops at payload offset 10 / 8). This is
   confirmed by the landed firmware header (`src/kdp_protocol.h`) and the
   fixture corpus; parity passes.
2. **CRC-16 polynomial.** Pinned by `kin-engines/kdp/ops/ops.json`
   (`wire.encoding.crc16`) and `docs/KDP_V2.md` §3.2 as **CRC-16/CCITT-FALSE**:
   poly `0x1021`, init `0xFFFF`, no reflection, no final XOR (check value
   "123456789" = 0x29B1). `kdp_v2_crc16()` matches `src/kdp_protocol.h`
   `kdp_crc16()` byte-for-byte.
3. **TRANSFORM serialisation.** "3×3 16.16 fixed matrix (18 × i16)" is 36
   bytes = 9 little-endian 32-bit 16.16 entries (the "(18 × i16)" is a
   byte-count shorthand), row-major, confirmed by `src/kdp_protocol.h`.
4. **Extension opcodes for INPUT_DESC / INPUT_STATE.** Pinned as `0xC0`
   (INPUT_DESC: `u8 encoders, u8 buttons, u8 flags, u16 resolution`) and
   `0xC1` (INPUT_STATE: `u8 enc, i16 position, u8 pressed_mask,
   u8 last_btn_seq`), matching the firmware header (which cites this
   decoder). Invisible to the length walk.
5. **Uplink opcodes.** `0x00` RESYNC, `0x01` ENC_STATE, `0x02` BTN_EVENT are
   pinned for this client (the firmware's `kdp_uplink.c` decodes them).
6. **Transform semantics.** A transform maps primitive geometry with
   round-half-up (`x' = (m00·x + m01·y + m02 + 0x8000) >> 16`), matching the
   fixture generator exactly; the goldens use diagonal matrices so rects
   stay axis-aligned and circle/rounded-rect radii scale uniformly. This
   passed parity byte-for-byte against all ten golden frames. Non-uniform or
   rotating transforms of circles/rounded rects are a documented fixture
   limitation (revisit with the NemaP backend parity work).
7. **Per-frame state reset.** Clip/blend/transform reset at every frame start
   (see §3.2); END_FRAME is a no-op inside the payload (a CHECKPOINT
   concatenates frames' ops, each still carrying its own historical
   END_FRAME; only the final one's CRC is validated) — matching the fixture
   ground truth.

---

## 7. Fixture format (tests/fixtures/kdp_v2/, landed by the fixture lane)

The parity corpus exists: 7 `.bin` fixtures + 10 golden PPMs, generated by
`tools/kdp_v2_fixtures.py` (README in `tests/fixtures/kdp_v2/`). The shape:

```
<name>.bin    chunk-stream container: [u16 LE chunk length][chunk bytes]
              where chunk bytes = 6-byte header (version=2, seq, index,
              count, flags FINAL/CHECKPOINT/RESYNC, reserved=0) + payload
              (chunk payloads <= 240 bytes). Frame-level flags ride every
              chunk of the frame; FINAL on the last chunk only.
golden/<name>_f<n>.ppm   P6 PPM of frame n's compositor output, RGB565 ->
              RGB888 by bit replication, from the device software rasteriser.
```

`kin_replay` and the Mirror tab consume the container format;
`--chunk-payload` covers raw fixed-capacity streams.

---

## 8. Status and limitations

- Wire walk, transport reassembly, checkpoint/resync recovery, retained
  frames, resources, uplink and the fixed-point rasteriser are implemented.
- **Pixel parity: PASS.** `desktop/kin-replay` is byte-identical to all ten
  golden frames of the four pixel fixtures (`frames_basic`, `frames_state`,
  `frames_gradient`, `frames_triangle`), round-masked and unmasked, via
  `tools/kdp_parity.py`. Transport fixtures behave per contract: one frame
  completes through drop-stale (`frames_chunked`), a bad CRC is discarded
  with a resync request (`frames_crc_bad`), and the connect-checkpoint +
  live + RESYNC-answer replay decodes and renders (`stream_checkpoint`).
- JPEG/PNG LODs and eviction-under-pressure are tracked but not rasterised;
  TEXT uses the committed glyph atlas when present and the embedded 5×7
  substitute face otherwise (v1 fallback rule; no golden coverage for the
  substitute).
- Live BLE: the live toggle spawns `tools/kdp_ble_bridge.py`, which now
  speaks the v2 wire contract end to end — forwards 6-byte-header chunks
  unchanged and carries uplink writes (…1004) with the per-opcode BLE write
  mode (write-without-response for ENC_STATE/RESYNC, write-with-response for
  BTN_EVENT). A real EVB is required to verify the radio leg (see
  `docs/KDP_V2.md` §3.4/§3.5); with no device the mirror degrades to
  downlink-only and shows the bridge's STATE diagnostics.
