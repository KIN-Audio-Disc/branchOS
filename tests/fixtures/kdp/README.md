# KDP conformance fixtures

Byte-level conformance corpus for the KDP v1 wire format (docs/KDP.md).
Every client port (Swift, desktop, future ones) must reproduce the oracle
values exactly.

## Layout

| Path | Contents |
|---|---|
| `frames/<name>.kdp` | One raw display list: opcodes back-to-back, including the trailing `END_FRAME`. |
| `streams/<name>.kdp` | The same frame re-chunked per KDP §3.3, as a **container** (below). |
| `<name>.dump` | Canonical text walk from the reference C decoder (`kdp_op_payload_length`). Single source of truth. |
| `<name>.json` | The same walk as a machine-readable oracle: `{"scenario", "ops": [{"op", "name", "fields"}...], "decoded_payload_bytes", "frames": [{"seq", "chunks", "complete"}...]}`. |

Regenerate everything with `make kdp-fixtures` (builds a small C host program
that encodes with the real `src/kdp_encoder.c` and chunks with the real
`src/kdp_transport.c`, so the corpus is produced by the shipped code, not by
hand). The `.json` files are derived from the `.dump` files by
`tools/kdp_fixtures.py`; `tests/test_kdp_fixtures.c` compares its own decode
against the `.dump` files in CI.

The per-op lengths in the `.dump` walks come from `kdp_op_payload_length()`,
whose single definition now lives in `tools/kdp_table.py` and is emitted into
`src/kdp_protocol_table.inc` by `tools/gen_kdp_tables.py` — edit the table
module and regenerate, never the generated artifacts.

## Stream container format

`streams/*.kdp` is a test container, not the wire. Each record:

```
u16 LE chunk length        (wire header + payload, i.e. 4 + payload)
u8  frame_seq              ┐
u8  chunk_index            │ the chunk exactly as shipped over BLE
u8  chunk_count            │ (KDP §3.3 header)
u8  flags  (bit0 = FINAL)  ┘
u8[payload]                chunk payload
```

Chunks are concatenated in arrival order. **The wire bytes inside each
record are untouched** — only the u16 length prefix is container framing.

## Client reassembly rules (must match exactly)

1. Accumulate one partial frame per `frame_seq`. A chunk whose seq differs
   from the partial in hand **discards** the partial (counts as one lost
   frame).
2. **A chunk whose seq is not newer than the last completed frame is
   stale**: discard it without starting a partial. This matters because a
   stale trailing chunk is FINAL-flagged on the wire; rendering it would
   show a torn frame. (Seq is u8; the fixtures do not wrap — treat
   comparison as near-monotonic.)
3. Render only on `FINAL`, and only if the reassembled bytes end with
   `END_FRAME`; otherwise discard the frame.

`decoded_payload_bytes` is the completed frame's byte length; `frames[]`
records each stream's expected outcome (`complete` = rendered).

## Scenarios

| Scenario | Exercises |
|---|---|
| `shapes` | Every core primitive: CLEAR, CLIP, RECT, RECT_ROUND, CIRCLE, LINE, CLIP_RESET, END_FRAME |
| `text_fallback` | FONT_FACE (atlas flag, fallback chain) + UTF-8 TEXT |
| `multi_chunk` | A 279-byte frame split across two 240-byte chunks, one op split mid-op across the boundary |
| `progressive` | RES_DECLARE LOD 0 → CHUNK → COMMIT → BLIT, then LOD 1 DECLARE + partial CHUNK (never committed) + BLIT: clients render the highest committed LOD; uncommitted LOD draws nothing |
| `extension_skip` | Two unknown `0xC0`-range extensions (one with payload, one empty) between known ops — decoders must skip them blind |
| `drop_stale` | Interleaved chunks of two frames (seq 1 partial, seq 2 complete, then a late FINAL seq-1 chunk): exactly one frame completes, one partial is discarded, one chunk is stale |

## Adding a scenario

1. Add a `build_<name>()` in `tools/kdp_fixture_builder.c` that encodes the
   frame with `kdp_encode_*` calls.
2. Register it in `main()` and in the `SCENARIOS` tuple of
   `tools/kdp_fixtures.py`.
3. Run `make kdp-fixtures`; the dump/json/stream files regenerate.
4. The C test picks it up automatically via the scenario list in
   `tests/test_kdp_fixtures.c` (add the name there).
