# kdp — the KDP protocol engine

KDP v0.0.1 is a **protocol engine**, not a second renderer. `kdp/` owns the op
table and the frame codec; gyrfalcon owns every pixel verb. The accepted design
is [docs/KDP_V0.0.1_ADR.md](../docs/KDP_V0.0.1_ADR.md).

## Authority and mirrors

`ops/ops.json` is THE op table: opcode, fields, blob rule, `range`, wasm/ABI
surface. `tools/genops/genops.py` regenerates nine artefacts into
`ops/generated/`. The generator also emits the extension dialect's u8 length
macros (`GFX_OP_<OP>_EXT_LENGTH`) from the very same payload rows, so no
producer hand-writes a KDP length.

```sh
python3 kdp/tools/genops/genops.py                         # regenerate authority
python3 kdp/tools/genops/genops.py --check                 # check authority
python3 kdp/tools/genops/genops.py --mirror ../gyrfalcon --check   # check both
```

`gyrfalcon/ops/ops.json` and `gyrfalcon/ops/generated/**` are byte-identical
**compatibility mirrors** written by the same generator with `--mirror`.
`gyrfalcon/tools/genops/genops.py` forwards to this generator and checks both
trees; it contains no table of its own. Both `--check` paths print
`genops: 9 artefact(s) match ops/ops.json`.

## Framing

The six-byte header stays version **2**; `flags` bit 0 selects the walk:

- bit clear — today's CLOSED fixed walk. Core payload sizes come from the
  generated table, and an unknown opcode is MALFORMED. All committed
  flag-clear vectors are byte-identical.
- bit set — 0xC0+ ops carry a generated u8 payload length. A known extension's
  length must equal the table's payload bytes or the whole frame is **refused
  by name**; an unknown extension is skipped and named. Core ops stay fixed,
  so a flagged frame may mix the two walks.

CRC-16/CCITT-FALSE (init `0xFFFF`, known answer `0x29B1` for `123456789`)
covers every payload byte, including generated length bytes, but not the
header. A flag-blind older decoder refuses a flagged frame by name instead of
guessing a walk; `kdp_frame_flag_blind` is that refusal, not a decoder.

`include/kdp_frame.h` / `src/frame.c` are freestanding: no allocation, no libc,
no renderer. Decoding hands ops to a callback; rasterisation stays in
gyrfalcon.

## Gates

```sh
cd kdp
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-debug
```

| CTest row | Claim |
|---|---|
| `frame-dialect` | committed core vectors unchanged; CRC known answer; generated extension lengths; table mismatch and unvalidatable refusals; unknown-op skip; named flag-blind refusal |
| `cross-engine-byte-identity` | kdp emit → gyrfalcon `gfx_exec_frame_res`: flagged core-only frame and flagged frame with known/unknown extensions, compared with the same pictures emitted directly: work buffer, `gfx_stats`, touched pixels, packed pixels and both frame hashes |
| `library-purity` | static archive has no external symbol, heap, clock or random source |
| `genops-authority` | both the authority and the gyrfalcon mirror match the table |

The first cross-engine frame is flagged but core-only; the second carries a
known extension and an unknown one. Both are executed by the same gyrfalcon
rasteriser, so the length-prefixed walk is proved end to end without a second
decoder or pixel source.

Version `0.0.1` is the engine identity; no tag, pin, push or release is part of
this change.
