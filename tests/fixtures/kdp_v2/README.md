# KDP v2 conformance fixtures

Byte-level conformance corpus for the KDP v2 wire format
([`docs/KDP_V2.md`](../../../docs/KDP_V2.md)) — the wire half of Gyrfalcon
([`docs/GYRFALCON.md`](../../../docs/GYRFALCON.md) §8 parity bar). Every
consumer — device software rasteriser, NemaP GPU backend, desktop decoder,
and (later) iOS decoder — must reproduce the op walks, the frame integrity
checks, and the golden pixels exactly. This corpus is the ground truth.

The v1 corpus (`tests/fixtures/kdp/`) is **not** touched; v2 replaces v1 in
one lockstep release.

## Fixture index (file → what it proves)

| File | Frames (seq) | Proves |
|---|---|---|
| `frames_basic.bin` | 0, 1, 2 | Every core primitive in one stream. Frame 0 ships the retained resources (glyph atlas `res=1` + tiny image `res=2`) through RES_DECLARE/RES_CHUNK/RES_COMMIT (21+1 chunks). Frame 1 draws CLEAR, RECT (incl. partly and fully offscreen), RECT_ROUND, CIRCLE (incl. partly offscreen), LINE (width 3, incl. fully offscreen), TEXT over the committed atlas (incl. partly offscreen), and BLIT (committed image at 4×, plus an uncommitted `res=3` that must draw nothing). Frame 2 exercises CLIP to a sub-region, CLIP_RESET, and a partly-offscreen rect. |
| `frames_state.bin` | 0, 1, 2 | State-op sequencing: BLEND_MODE, TRANSFORM (translation, uniform 2× scale), TRANSFORM_RESET, CLIP/CLIP_RESET. Frame 0 shows the clip before the transformed shapes so the golden keeps all of them visible. |
| `frames_gradient.bin` | 0, 1 | GRADIENT_LINEAR (2-stop and 3-stop) and GRADIENT_RADIAL (2-stop and 4-stop), clip-bounded regions so four gradients coexist, plus a diagonal clipped linear and a partly-offscreen radial in frame 1. Exercises the reserved byte after the stop count. |
| `frames_triangle.bin` | 0, 1 | TRIANGLE fill: normal, degenerate (two equal vertices), collinear degenerate (draws nothing), and partly offscreen. |
| `frames_chunked.bin` | — (only seq 6 completes) | One frame (seq 5, 3 chunks) interrupted mid-stream by a different-seq frame (seq 6, 2 chunks). The seq-6 first chunk discards the seq-5 partial; the two late seq-5 chunks are stale. Exactly one frame completes: drop-stale costs one frame, never a desync. |
| `frames_crc_bad.bin` | — (frame 9 decodes but is discarded) | A valid-looking frame whose END_FRAME CRC-16 is deliberately wrong. A client must discard it (render nothing) and request a checkpoint; it must not attempt repair. |
| `stream_checkpoint.bin` | 0–6 | Recovery contract: seq 0 = on-connect CHECKPOINT; seqs 1–5 = live frames; seq 6 = CHECKPOINT\|RESYNC answer that replays the last ≤ KDP_CHECKPOINT_DEPTH completed frames (seqs 1–5) + the current frame's ops, byte-preserving. |

Golden PPMs (`golden/<fixture>_f<n>.ppm`) exist for every fixture that proves
pixels: `frames_basic` (3), `frames_state` (3), `frames_gradient` (2),
`frames_triangle` (2). The transport-semantics fixtures (`frames_chunked`,
`frames_crc_bad`, `stream_checkpoint`) are covered by the C test's
reassembly/CRC/checkpoint assertions, not by pixels.

## Container format (test container, not the wire)

Each `.bin` file is a sequence of records, one per wire chunk, concatenated in
**arrival order**:

```
u16 LE chunk_length     = 6 + payload length (the whole chunk as shipped)
u8  version             = 2
u8  frame_seq           ┐
u8  chunk_index         │ the chunk exactly as shipped over BLE,
u8  chunk_count         │ per docs/KDP_V2.md §3.1 (6-byte header)
u8  flags               │ bit0 FINAL · bit1 CHECKPOINT · bit2 RESYNC
u8  reserved            ┘ (must be 0)
u8[payload]             the frame ops (opcodes back-to-back, ending with
                        END_FRAME)
```

The `u16` prefix is container framing so variable-length chunks can be packed
in a file; the wire bytes inside each record are untouched. Chunk payloads
are at most 240 bytes (`CHUNK_CAPACITY`, the post-MTU-negotiation capacity),
matching the v1 corpus convention.

Frame-level flags (CHECKPOINT/RESYNC) ride every chunk of a frame; FINAL is
set on the last chunk only.

## Wire rules every decoder must match

Reassembly (from §3.1 + the v1 rules carried forward):

1. Accumulate one partial frame per `frame_seq`. A chunk whose seq differs
   from the partial in hand **discards** the partial (one lost frame).
2. A chunk whose seq is not newer than the last completed frame is **stale**:
   discard it without starting a partial (a late FINAL of a superseded frame
   must not render a torn frame).
3. Render only on `FINAL`, and only if the reassembled payload ends with
   `END_FRAME` whose CRC-16 matches; otherwise discard the frame.
4. A CHECKPOINT frame replays the last `KDP_CHECKPOINT_DEPTH` (8) completed
   frames of ops **plus** the current frame's ops, byte-preserving — the
   intermediate END_FRAME ops are retained historical bytes. The checkpoint's
   own END_FRAME CRC covers the entire payload before it.

Op walking uses the frozen length table in `docs/KDP_V2.md` §3.2, defined once
in `tools/kdp_table.py`. The C side (`src/kdp_protocol_table.inc`, generated)
and this fixture encoder consume that same definition, and
`tests/test_kdp_v2_fixtures.c` pins the two against each other with a parity
sweep over every opcode (its freestanding walk is the conformance oracle; the
generated table must agree byte-for-byte). Regenerate the C/Swift/desktop
artifacts with `python3 tools/gen_kdp_tables.py` — never by hand.

## Golden generation method

`tools/kdp_v2_fixtures.py` is the generator. It is freestanding (no import of
the device encoder; `src/kdp_protocol.h` may still be v1 while the v2 encoder
lands in parallel) and deterministic — running it twice produces byte-identical
trees. Its opcode values and the frozen length walk come from
`tools/kdp_table.py` (the single source also feeding the generated C/Swift/
desktop tables), so the fixtures are exactly derivable from that table: a
hand-edit drift regenerates a different tree and fails the suite. It encodes
the exact wire bytes and renders the goldens with the Gyrfalcon §4 fixed-point
semantics:

- **Canvas** 240×240 RGB565; conversion to PPM is 5/6/5 → 8/8/8 via bit
  replication (`r8 = (r5<<3)|(r5>>2)`, `g8 = (g6<<2)|(g6>>4)`,
  `b8 = (b5<<3)|(b5>>2)`).
- **CLEAR** fills the whole canvas regardless of clip.
- **Clip** is device-space (never transformed) and bounds every draw op.
- **Blend mode** defaults to SRC (0): source replaces destination, alpha
  ignored. SRC_OVER (1) and SRC_IN (2 — opaque canvas, no destination alpha)
  use the v1 device formula `dst = (src*a + dst*(255-a)) / 255` per RGB565
  channel, truncating, identical to `src/kdp_images.c blend_rgb565()`.
  Fixtures that rely on per-pixel alpha set BLEND_MODE=SRC_OVER explicitly.
- **Circle / rounded-rect** integer midpoint: a pixel is inside iff its
  center `(2x+1, 2y+1)` satisfies `(2x+1-2cx)² + (2y+1-2cy)² ≤ (2r)²`.
  Rounded-rect corners use the same test against each corner's arc center;
  edge bands are plain rect membership `[x, x+w) × [y, y+h)`.
- **Line** integer Bresenham (both endpoints plotted); thickness draws
  `width` parallel lines at perpendicular offsets
  `-(w-1)//2 .. w//2` with unit step `(−dy, dx)/gcd(|dx|,|dy|)`.
- **Triangle** fixed-point edge functions at pixel centers (doubled to stay
  integer); CCW winding, inside iff all three edge values ≥ 0; zero area
  (degenerate) draws nothing.
- **Gradients** cover the current clip region. Linear projects the pixel onto
  the axis `(x0,y0)→(x1,y1)` in 16.16: `value = clamp(t,0,1)·255`. Radial uses
  `value = isqrt((d²·255²)/r²)` with `d²` at the doubled pixel center,
  clamped to 255 beyond `r`. Stops interpolate per RGB565 channel in 16.16
  with round-half-up.
- **TEXT** renders glyphs from the committed `GLYPH_ATLAS` (`res == font_id`);
  no atlas ⇒ falls back to a system face ⇒ no golden pixels. Fixture atlas
  layout: 5×7 cells, cell index `ord(c)−0x20`, row-major over the atlas —
  `col = (idx·5) % w`, `row = (idx·5)//w · 7`. Glyph colour is tinted by the
  TEXT colour with the glyph alpha plane (RGB565A: RGB565 plane then alpha
  plane). Advance is 6 px (5+1); `(x, y)` is the top-left of the run.
- **BLIT** matches `src/kdp_images.c kdp_images_blit()` exactly:
  nearest-neighbour `sx = (px−x)·src_w//dest_w`, effective alpha
  `plane_alpha·alpha/255`, skip 0 / replace 255 / else blend.
- **TRANSFORM** is a 3×3 16.16 matrix (9 × i32, row-major, LE) applied to
  primitive geometry: `x' = (m00·x + m01·y + m02 + 0x8000) >> 16` (round-half-
  up). Rects transform via their top-left/bottom-right corners (goldens use
  diagonal matrices, so the result stays axis-aligned); circles scale their
  radius by the uniform scale factor; clip is unaffected. Non-uniform or
  rotating transforms of circles/rounded rects are not exercised in the v2.0
  goldens (documented limitation, revisit with the NemaP backend parity work).
- **No anti-aliasing** in v2.0.

## CRC-16 polynomial (must match the device encoder)

`END_FRAME` carries **CRC-16/CCITT-FALSE**: polynomial `0x1021`, init
`0xFFFF`, no input/output reflection, no final XOR. Check value for the ASCII
string `"123456789"` is `0x29B1`; the C test verifies it, so any port that
disagrees fails immediately. The CRC covers the frame payload **excluding**
the END_FRAME op itself (all bytes before the `0x00` opcode).

Authority: `third_party/kin-engines/kdp/ops/ops.json`
(`wire.encoding.crc16`) and `docs/KDP_V2.md` §3.2. This corpus previously used
CRC-16/ARC (reflected `0xA001`, check `0xBB3D`), which is a different wire; the
fixtures were regenerated to the pinned CCITT-FALSE variant.

## Resolved spec ambiguities (decision records)

1. **Gradient lengths.** The §3.2 rows read `GRADIENT_LINEAR 10+3n` and
   `GRADIENT_RADIAL 8+3n`, while the field lists sum to 9+3n and 7+3n. Each
   op carries one **reserved byte** (zero on the wire) after the stop count:
   `[i16 x0,y0,x1,y1 | u8 n | u8 reserved | stops × n]` (n at payload offset 8)
   and `[i16 cx,cy | u16 r | u8 n | u8 reserved | stops × n]` (n at offset 6).
   Decoders skip the frozen table length.
2. **Default blend mode.** §3.2 lists modes but not the initial value; the
   default is **SRC (0)**. Fixtures that need alpha set SRC_OVER explicitly.
   SRC_IN (2) is treated as SRC_OVER in v2.0 (the canvas has no destination
   alpha plane).
3. **Checkpoint replay structure.** A CHECKPOINT payload is the byte-preserving
   concatenation of the last ≤ `KDP_CHECKPOINT_DEPTH` completed frames' ops
   (each still carrying its own END_FRAME) followed by the current frame's
   ops and one END_FRAME covering the whole prefix.
4. **Transform + clip.** The transform maps primitive geometry; clip
   coordinates are device-space and unaffected. Render state (clip, blend,
   transform) resets at the start of every frame; resources persist across
   frames by id.
5. **Fixture atlas layout.** The fixture GLYPH_ATLAS uses the grid convention
   in "Golden generation method" above; a decoder that needs a character
   outside the atlas falls back to its system face (v1 rule).

## How to regenerate

From the repo root:

```
python3 tools/kdp_v2_fixtures.py
```

This rewrites all 7 `.bin` fixtures and all 10 golden PPMs. Determinism is
self-checked: the generator asserts the CRC-16/CCITT-FALSE check value, and
the outputs are byte-stable across runs. Do **not** hand-edit the binaries; edit
the generator (and the expected-op tables in `tests/test_kdp_v2_fixtures.c`)
instead, then regenerate.

The C conformance test is compiled by the host suite (`tests/host/CMakeLists.txt`
target `test_kdp_v2_fixtures`); `tools/kdp_parity.py` is the pixel gate.

## CI parity gate

The exact command the parity gate runs once a desktop replay tool and a host
Gyrfalcon renderer exist (P1 gate in GYRFALCON.md §8):

```
python3 tools/kdp_parity.py \
    --fixture tests/fixtures/kdp_v2/frames_basic.bin \
    --render-a ./desktop/kdp_replay \
    --render-b ./build/host_gyrfalcon_render \
    --mask-round
```

For every pixel fixture (`frames_basic.bin`, `frames_state.bin`,
`frames_gradient.bin`, `frames_triangle.bin`), renderer A (desktop) and
renderer B (device software rasteriser) must be byte-identical; `--mask-round`
applies the compositor's inscribed-circle mask (radius 120 centered at
(119.5, 119.5); inside iff `(2x−238)² + (2y−238)² ≤ 240²`) to both sides
first. A brand-new renderer can be checked against the ground truth alone:

```
python3 tools/kdp_parity.py \
    --fixture tests/fixtures/kdp_v2/frames_basic.bin \
    --render-a ./desktop/kdp_replay \
    --render-b ./desktop/kdp_replay \
    --golden tests/fixtures/kdp_v2/golden/frames_basic_f1.ppm
```

Exit status: 0 = identical, 1 = pixel diff (first differing pixel reported),
2 = usage/runtime error.

## Adding a fixture

1. Add a `build_<name>()` in `tools/kdp_v2_fixtures.py` returning
   `(chunks, goldens)` and register it in the `FIXTURES` dict.
2. Add the completed-frame expectations (seq, chunks, flags, CRC validity, op
   sequence) to `tests/test_kdp_v2_fixtures.c`.
3. Run `python3 tools/kdp_v2_fixtures.py`, rebuild the host suite, and check
   the parity gate for any new golden.
