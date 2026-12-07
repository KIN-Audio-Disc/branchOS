# KDP Desktop Mirror & Replay

The desktop companion app (`desktop/`) is the KDP client: it renders the
device's own drawing commands from the live wire (see [KDP.md](KDP.md) and
[GYRFALCON.md](GYRFALCON.md)), not a local copy of the UI. It also provides a
headless replay tool that dumps presented frames as P6 PPMs so a renderer can
be checked against the committed golden pixels without hardware.

Four pieces, all in `desktop/`:

| File | Role | Deps |
|---|---|---|
| `kdp_decoder.{h,c}` | Wire → render-command translation: pin-derived length table, 6-byte header, END_FRAME CRC, one command struct per op | freestanding C11 |
| `kdp_client.{h,c}` | Mirror runtime: chunk reassembly, checkpoint/resync recovery, retained frames/resources, clip/blend/transform state, software rasteriser, uplink encoder | freestanding C11 |
| `kin_mirror.{h,c}` | The raylib Mirror tab: round mask, 30 Hz pacing, virtual input surface, INPUT_STATE echo readout, live bridge hook | raylib |
| `kin_replay.c` | Headless replay tool: chunk stream → framebuffer → P6 PPM | freestanding only |

`desktop/CMakeLists.txt` builds `kdp-decoder` and `kdp-client` as strict
(`-Wall -Wextra -Wpedantic -Werror`) object libraries shared by the app and
`kin-replay`; the replay tool links **no raylib**.

## 1. One table, both ends

`kdp_decoder.h` includes `../src/kdp_protocol.h` and the generated
`../src/kdp_protocol_table.inc`, so opcode numbers, payload lengths, field
offsets, framing constants, resource kinds and uplink opcodes are the device's
definitions — not a second desktop copy. The only desktop-specific names are
the frame-op budget, the blob budget, the blend modes, the flag-clear dialect
used for live frames and the extension echo ids. `tools/gen_kdp_tables.py`
owns the generated include/walk region; `tools/check_generated.py` owns the
table bytes from the pinned kin-engines op table.

## 2. The decoder — `kdp_decoder.{h,c}`

```c
bool kdp_decode_op_payload_length(uint8_t opcode, const uint8_t *payload,
                                  size_t available, uint8_t flags,
                                  size_t *out_length);
bool kdp_parse_chunk_header(const uint8_t *chunk, size_t length,
                            kdp_chunk_header_t *out);
uint16_t kdp_decode_crc16(const uint8_t *data, size_t length);
kdp_decode_result_t kdp_decode_frame(const uint8_t *frame, size_t length,
                                     kdp_cmd_t *cmds, size_t cmds_capacity);
const char *kdp_decode_op_name(uint8_t opcode);
```

- **Length walk** — `kdp_op_payload_length_dialect()` from the generated table.
  Flags bit 0 selects the self-describing extension walk; with the bit clear
  (the live device case, `KDP_FRAME_FLAGS_CLEAR`) a known extension uses its
  generated payload length and an unknown one is refused rather than skipped
  by guessing at its first byte.
- **Chunk header** — six bytes from `kdp_chunk_header_t`: `version` must equal
  `KDP_VERSION` (from the pin), `frame_seq`, `chunk_index`, `chunk_count`,
  `flags` (dialect bit only — CHECKPOINT/RESYNC are bits in the first
  `FONT_FACE` op's `u8 flags` field, not header bits) and `reserved`.
  A structurally invalid header is `KDP_EVENT_BAD_INPUT`.
- **Integrity** — END_FRAME carries CRC-16/CCITT-FALSE over the bytes after
  the header up to (not including) the END_FRAME opcode. A frame is decoded
  only after the whole op list has been walked and the CRC checked; a bad or
  incomplete frame leaves the canvas untouched.
- **Command struct** — one fixed `kdp_cmd_t` per op. `data`/`data_len` point
  into the caller's frame buffer and stay valid only until the next decode.

## 3. The client runtime — `kdp_client.{h,c}`

```c
void kdp_client_init(kdp_client_t *);
kdp_event_t kdp_client_feed_chunk(kdp_client_t *, const uint8_t *chunk, size_t len);
kdp_event_t kdp_client_feed_frame(kdp_client_t *, const uint8_t *frame, size_t len);
const uint16_t *kdp_client_canvas(const kdp_client_t *);
const kdp_stats_t *kdp_client_stats(const kdp_client_t *);
bool kdp_client_poll_resync(kdp_client_t *);
bool kdp_client_synced(const kdp_client_t *);
```

- **Recovery** — a frame-seq gap, CRC mismatch or incomplete frame discards
  the frame, renders nothing and arms RESYNC_REQUEST. A CHECKPOINT frame is
  absolute: the canvas is cleared and its concatenated frames' ops replay from
  scratch. Live frames are presented only after the first checkpoint.
- **Retained frames** — the last `KDP_CHECKPOINT_DEPTH` complete CRC-valid
  frame payloads are kept in a ring for checkpoint replay and verification.
- **Resources** — RES_DECLARE/CHUNK/COMMIT/EVICT with a CRC-32 commit barrier;
  only the highest committed LOD renders, and a missing resource draws nothing
  rather than blanking the frame. RGB565/RGB565A are rasterised; JPEG/PNG LODs
  are tracked but not drawn.
- **Per-frame state** — clip, blend and transform reset at every frame start,
  so replaying a checkpoint's concatenated frames reproduces their original
  pixels. At wire v8 the transform moves TEXT anchors/origins as well as
  geometry; a similarity's uniform scale sizes glyph cells. END_FRAME inside
  a checkpoint payload is a no-op; only the final CRC is checked.
- **Uplink** — encoder position (write-without-response), sequenced button
  events (write-with-response) and the RESYNC control write, from the
  `KDP_UPLINK_*` definitions in `src/kdp_uplink.h`. INPUT_DESC supplies the
  encoder resolution; INPUT_STATE echoes the applied button sequence.

## 4. The Mirror tab — `desktop/kin_mirror.{h,c}`

`kin_mirror_tab_t` drives the raylib tab: a 240×240 canvas presented through
the inscribed-circle round mask at 30 Hz, a virtual encoder/button surface,
the INPUT_STATE echo readout and the live bridge toggle. The live toggle
spawns `tools/kdp_ble_bridge.py`, which forwards 6-byte-header chunks and
carries uplink writes with the per-opcode BLE write mode. Without a device the
mirror shows the bridge's diagnostics and can still replay a dropped fixture
container. Fixture discovery uses `$KDP_FIXTURES_DIR` (baked into the app by
`desktop/CMakeLists.txt` so it works when launched from Finder).

## 5. The replay tool — `desktop/kin_replay.c`

```
kin_replay <file.kdp> [--out out.ppm] [--every DIR] [--frames N]
            [--chunk-payload N] [--round] [--verbose] [--no-presync-gate]
```

It feeds a chunk-stream container (or raw fixed-capacity chunks) through the
same client and writes the final presented canvas — or every presented frame —
as P6 PPM (RGB565 → RGB888 by bit replication). `--round` applies the
compositor mask before writing. Output is deterministic: fixed order, no
timing, no sleeps, no randomness; exit 0 on a clean run, 1 on parse errors,
2 on usage errors.

## 6. Golden pixels

The committed golden PPMs live in `tests/fixtures/kdp_v4/golden/`. They are
generated raster output, not a live fixture corpus: `tests/test_gyrfalcon_compositor.c`
replays three of them byte-for-byte through the software renderer, and
`tools/kdp_parity.py` can compare any two renderers' PPM output against one.
The retired v2 binary fixture streams and their generator are gone; the
device-side byte vectors are `tests/vectors/kdp_v8_*.hex`, derived from the pin.

## 7. Status

Wire walk, transport reassembly, checkpoint/resync recovery, retained frames,
resources, uplink and the fixed-point rasteriser are implemented. Pixel parity
is pinned by the compositor host test against the committed goldens. Radio
verification of the live bridge still needs an EVB; see [END_TO_END_TEST.md](END_TO_END_TEST.md).
