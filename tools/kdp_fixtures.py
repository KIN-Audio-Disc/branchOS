#!/usr/bin/env python3
"""Regenerate the KDP conformance fixture corpus.

Builds tools/kdp_fixture_builder.c against the real encoder and length
table (src/kdp_encoder.c, src/kdp_transport.c, src/kdp_protocol.h), runs
it, and derives the JSON oracles that non-C KDP clients (Swift, desktop)
must reproduce. Run from the repo root:

    python3 tools/kdp_fixtures.py

Output (all under tests/fixtures/kdp/):
  frames/<name>.kdp     raw display list (opcodes incl. END_FRAME)
  streams/<name>.kdp    the frame re-chunked per KDP §3.3 (240-byte capacity)
  <name>.dump           canonical text dump from the C reference walk
  <name>.json           the same dump as a machine-readable oracle

The .dump files are the single source of truth: a client port compares its own
walk against them, and the .json files are derived from them so every client
shares one oracle (tools/kdp_replay.py is that comparison for the desktop).
"""

import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
BUILD_DIR = ROOT / "build" / "kdp-fixtures"
BUILDER = BUILD_DIR / "kdp_fixture_builder"
FIXTURES = ROOT / "tests" / "fixtures" / "kdp"

SCENARIOS = (
    "shapes",
    "text_fallback",
    "multi_chunk",
    "progressive",
    "checkpoint",
    "extension_skip",
    "drop_stale",
)


def field_line(line: str) -> dict:
    """Parse 'name=value' tokens from a dump line into JSON values.

    The final field of TEXT/FONT_FACE carries the payload (may contain
    spaces in the escaped dump), so tokens without '=' continue the
    previous field's value.
    """
    fields = {}
    current_key = None
    for token in line.split():
        if "=" in token:
            key, value = token.split("=", 1)
            current_key = key
            try:
                fields[key] = int(value, 0)
            except ValueError:
                fields[key] = value
        elif current_key is not None:
            fields[current_key] += " " + token
    return fields


def dump_line_to_op(line: str) -> dict:
    parts = line.split(None, 2)
    name_hex = parts[0]
    op_name = parts[1] if len(parts) > 1 else "?"
    fields = field_line(line) if len(parts) > 2 else {}
    return {
        "op": op_name,
        "name": f"0x{name_hex}",
        "opcode": int(name_hex, 16),
        "fields": fields,
    }


def dump_to_json(dump_text: str, scenario: str, frame_bytes: bytes) -> dict:
    ops = []
    frames = []
    for line in dump_text.splitlines():
        line = line.strip()
        if line.startswith("# stream "):
            meta = dict(
                part.split("=", 1) for part in line[len("# stream ") :].split() if "=" in part
            )
            frames.append(
                {
                    "seq": int(meta["seq"]),
                    "chunks": int(meta["chunks"]),
                    "complete": int(meta["complete"]),
                }
            )
        elif line.startswith("#"):
            continue
        elif line:
            ops.append(dump_line_to_op(line))
    return {
        "scenario": scenario,
        # Byte-exact raw display list (the completed frame); every client
        # decoder must reproduce exactly this byte sequence.
        "decoded_payload_bytes": list(frame_bytes),
        "decoded_payload_length": len(frame_bytes),
        "ops": ops,
        "frames": frames,
    }


def build_builder() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    engines = ROOT / "third_party" / "kin-engines" / "gyrfalcon"
    sources = [
        ROOT / "tools" / "kdp_fixture_builder.c",
        ROOT / "src" / "kdp_encoder.c",
        ROOT / "src" / "kdp_transport.c",
        # The encoder is a thin caller of the pinned generated emitters. Link
        # the same two TUs the host CMake `kdp_generated_wire` object links,
        # or the corpus would be built from a different wire implementation.
        engines / "src" / "ops_wire.c",
        engines / "ops" / "generated" / "ops_emit.c",
    ]
    cmd = [
        "cc",
        "-std=gnu11",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
        "-Werror",
        "-Isrc",
        f"-I{engines / 'include'}",
        f"-I{engines / 'ops' / 'generated'}",
        "-o",
        str(BUILDER),
        *map(str, sources),
    ]
    subprocess.run(cmd, check=True, cwd=ROOT)


def main() -> int:
    build_builder()
    for d in (FIXTURES / "frames", FIXTURES / "streams"):
        d.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(BUILDER), str(FIXTURES)], check=True, cwd=ROOT)

    for scenario in SCENARIOS:
        dump_path = FIXTURES / f"{scenario}.dump"
        if not dump_path.exists():
            print(f"missing dump for {scenario}")
            return 1
        # The oracle's byte-exact payload is the COMPLETED frame: for
        # drop_stale that is the flagged frame as it ships at seq 2, which the
        # builder writes to its own frames file (a flagged frame's CRC covers
        # the header, frame_seq included, so it is bound to the seq it ships at).
        frame_path = FIXTURES / "frames" / f"{scenario}.kdp"
        frame_bytes = frame_path.read_bytes()
        oracle = dump_to_json(dump_path.read_text(encoding="utf-8"), scenario, frame_bytes)
        json_path = FIXTURES / f"{scenario}.json"
        json_path.write_text(json.dumps(oracle, indent=2) + "\n", encoding="utf-8")
        print(f"{scenario}: {len(oracle['ops'])} ops -> {json_path.name}")

    return 0


if __name__ == "__main__":
    sys.exit(main())
