# ADR — KDP v0.0.1: one protocol engine, two compatible walks

Status: **DESIGN ACCEPTED — implementation not started** (2026-11-19).
Every design choice below was resolved by the owner. No engine, opcode, pin or
golden has moved yet.

## Context

Three read-only maps were taken before writing this:

1. `gyrfalcon/ops/` owns the wire authority today: `ops.json`, nine generated
   artefacts, `tools/genops/genops.py`, the CRC/writer in `src/ops_wire.c`, the
   classifier in `src/ops_exec.c`, and the conformance vectors. Everything else
   in `gyrfalcon/src` is rasterisation. Most renderer tests reach verbs through
   emitted ops, so a hard path move breaks includes and CMake, not pixels.
2. The template already calls its wire **KDP** (`docs/KDP.md`, `src/kdp_protocol.h`,
   `src/kdp_protocol_table.inc`, `kdp_v2_*.hex`). Four artefacts are generated
   from the pinned table; transport, MTU/BLE chunking, UUIDs and checkpoints are
   template-owned. The extension rule is the unresolved conflict: the pin is
   CLOSED (fixed table payloads, unknown opcode = MALFORMED), while KDP 3.1
   length-prefixes `0xC0+` so an unknown extension can be skipped. The local
   table now has `0xC9` sprite and `0xCA` image rows; the vendored pin has only
   through `0xC8`.
3. Consumers pin the *path as well as the bytes*: leafOS's op-surface record and
   test name `gyrfalcon/ops/ops.json` and `ops/generated/ops_wire.h`; the site
   gate hardcodes `gyrfalcon/tools/genops/genops.py`; the template's
   `check_generated.py` reads four pinned paths; a forwarding header cannot
   satisfy any of those string checks.

`ECOSYSTEM.md` F5 still governs the whole change: leafOS owns the pixels,
FreeRTOS is the system OS, WASM is glue. This ADR creates a **protocol engine**,
not a second renderer and not a second UI.

## Proposed decision

Create `kin-engines/kdp` as a first-class engine (a row in `KIN_GATE_ENGINES`,
its own CMake root, version header, README, presets and gate). It owns the
protocol; gyrfalcon keeps every pixel verb and remains the only rasteriser.

**Versioning (owner decision 2026-11-19):** KDP engine version `0.0.1`, tag
`kdp-v0.0.1`. The wire header keeps byte 0 at `2`; bit 0 of the `flags` byte
selects the extension walk. `flags & 1 == 0` is today's CLOSED dialect (fixed
payloads from the table, unknown opcode MALFORMED). `flags & 1 == 1` is the
self-describing extension dialect. A flag-aware decoder understands both; an
older decoder refuses a flagged frame by name rather than guessing. The engine
version is the pin's identity; the flag is the frame's dialect marker.

**Frame header stays six bytes** (`version, frame_seq, chunk_index, chunk_count,
flags, reserved`). `reserved` stays `0`. CRC-16/CCITT-FALSE stays byte-wise with
init `0xFFFF` and the known answer `0x29B1`, covering every payload byte
including any extension length byte. The header is NOT inside that CRC: a
flipped flag is a residual risk, mitigated by validating the first known
extension's declared length against the table and refusing whole frames whose
flag is set but whose extension bytes cannot be table-validated. Unknown
extension ops under a flipped flag remain a named refusal, never a silent gap.

**Core range `0x00–0xBF`: fixed walk, unchanged bytes.** Payload length comes
from the generated table; unknown opcode is MALFORMED. All committed core
vectors and frames remain byte-identical. This is the part of the pin that
fifteen consumers already rely on.

**Extension range `0xC0–0xFF`, only when `flags & 1 == 1`: self-describing
walk.** An extension op is `opcode, u8 n, payload[n]`. `n` is emitted from the same table that declares the
op's fixed fields and blob; for a KNOWN opcode the decoder must verify
`n == table_payload_bytes`, counting and naming a malformed length if not. For
an UNKNOWN opcode the decoder can skip `n` bytes, count a named skip and
continue the frame. This keeps the closed-wire safety for ops we know (no
silent approximation, no hand-mirrored length) while gaining the template's
skippability for ops we do not.

**One table, both walks.** `kdp/ops/ops.json` declares for every row its opcode,
fields, blob rule and range. The generator emits both the fixed-length table
and the extension length constants, plus the host bindings and vectors. No
consumer hand-writes a KDP opcode length. The template's `kdp_op_payload_length`
becomes generated from the KDP table; transport constants stay in the template.

**Compatibility shim, then removal.** During the move, `gyrfalcon/ops/*` may
forward to `kdp/ops/*` so renderer includes keep resolving. The shim is removed
in the same commit that updates leafOS's op-surface paths, the site gate's
genops path, and the template's generated artefact paths. A shim that any path
check still names is stale debt, not compatibility.

## Why this is the best of both

- Fixed core preserves every shipped frame and every golden.
- Length-prefixed extensions stop a newer sketch from making an older mirror
  desynchronise — the original reason for the template rule.
- Table-validated lengths keep the closed-wire guarantee that a known op is
  never silently mis-decoded.
- A header flag removes the need to guess which rule applies to a frame, while
  leaving every shipped header byte untouched.

## Consequences

- The generator owns nine artefacts today plus the new extension-length column;
  `genops --check` must compare all of them byte-for-byte.
- Vectors split into flag-clear core (unchanged) and flag-set core + extension
  (new). Both are known-answer tests, not screenshots.
- Cross-engine proof: emit a flagged frame with `kdp`, execute it with gyrfalcon,
  compare work buffer, `gfx_stats`, touched pixels and frame hash against the
  same picture emitted directly.
- The pin cascade remains kin-engines → template → leafos → site → website. No
  push, tag, release or device flash is part of this ADR.

## Owner decisions (all resolved 2026-11-19)

1. **Dialect marker:** bit 0 of the header `flags` byte; wire version byte stays
   `2`.
2. **First pin:** names the kin-engines commit that introduces `kdp/`. The
   later move of every consumer off the compatibility shim is a separate
   cascade, not a precondition for the first pin.
3. **Mixing:** a flagged frame MAY mix fixed-walk core ops and length-prefixed
   extensions. The flag selects the extension walk, not the whole frame.

## What would invalidate this ADR

A measured frame where a flag-blind decoder must read a flagged extension op,
a core opcode whose bytes change, or a second rasteriser appearing under the
KDP name.
