#!/usr/bin/env python3
"""
KDP fixture replay tool.

Decodes the shared KDP fixture corpus (tests/fixtures/kdp) with the *same C
decoder the desktop app uses* - desktop/kin_mirror.c is compiled into a tiny
shared object on the fly and driven through ctypes, so the replay is
byte-exact by construction: there is no second implementation to drift.

Two modes:

  headless (default)
      Decode every stream/frame fixture, render each frame into the mirror's
      offscreen 240x240 RGB565 canvas, compare the decoded op lists against
      each fixture's <name>.json oracle, and exit 0 iff everything matches.
      Deterministic: fixed order, no timing, no randomness.

  interactive (--interactive)
      Open a raylib window (the optional `raylib` PyPI binding) and play a
      fixture back: click to select, Space play/pause, Right step, R restart.

Fixture format (see docs/KDP_DESKTOP.md):

  frames/<name>.kdp      one raw KDP frame payload (opcodes incl. END_FRAME)
  streams/<name>.kdp     transport chunk stream: repeated
                         [u16 len][u8 version][u8 frame_seq][u8 chunk_index]
                         [u8 chunk_count][u8 flags (bit0 = DIALECT)][u8 reserved]
                         [payload]
  <name>.json            oracle: {"ops":[...], "decoded_payload_bytes":N,
                         "frames":[...], "chunk_payload":N}

Stream chunks are the output of src/kdp_transport.c: within a frame every
non-last chunk carries the fixture's payload capacity (the negotiated MTU
minus overhead), and the LAST chunk carries the remainder. Which chunk is last
is stated by chunk_index + 1 == chunk_count; the header has no FINAL flag, and
its flags byte carries the codec dialect (bit 0), never completeness. The
parser takes the capacity from the oracle's optional "chunk_payload" field, or
infers it from the first frame that spans multiple chunks; a single-record
stream (one frame, one chunk) needs no capacity at all.
"""

import argparse
import ctypes
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

WIDTH = 240
HEIGHT = 240
PIXELS = WIDTH * HEIGHT
JSON_CAP = 64 * 1024

# kin_mirror_event_t (must match desktop/kin_mirror.h)
EV_NONE = 0
EV_FRAME_RENDERED = 1
EV_FRAME_INCOMPLETE = 2
EV_FRAME_DECODE_ERR = 3
EV_FRAME_TOO_COMPLEX = 4
EV_STALE_DROPPED = 5
EV_BAD_INPUT = 6

FRAME_EVENTS = {EV_FRAME_RENDERED, EV_FRAME_INCOMPLETE, EV_FRAME_DECODE_ERR, EV_FRAME_TOO_COMPLEX}


class MirrorStats(ctypes.Structure):
    """kin_mirror_stats_t from desktop/kin_mirror.h - keep in sync."""

    _fields_ = [
        ("chunks_received", ctypes.c_uint64),
        ("frames_presented", ctypes.c_uint64),
        ("frames_incomplete", ctypes.c_uint64),
        ("frames_decode_err", ctypes.c_uint64),
        ("frames_too_complex", ctypes.c_uint64),
        ("stale_dropped", ctypes.c_uint64),
        ("bad_inputs", ctypes.c_uint64),
        ("ops_decoded", ctypes.c_uint64),
        ("ops_skipped_extension", ctypes.c_uint64),
        ("text_runs", ctypes.c_uint64),
        ("blits_drawn", ctypes.c_uint64),
        ("blits_missed", ctypes.c_uint64),
        ("blits_undecoded", ctypes.c_uint64),
        ("resources_committed", ctypes.c_uint64),
        ("crc_mismatches", ctypes.c_uint64),
        ("font_faces", ctypes.c_uint64),
    ]


class MirrorShim:
    """The C mirror compiled to a shared object, driven via ctypes."""

    def __init__(self, so_path: str):
        self.lib = ctypes.CDLL(so_path)
        self.lib.kin_mirror_init.argtypes = [ctypes.c_void_p]
        self.lib.kin_mirror_feed_chunk.argtypes = [
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        self.lib.kin_mirror_feed_chunk.restype = ctypes.c_int
        self.lib.kin_mirror_feed_frame.argtypes = [
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        self.lib.kin_mirror_feed_frame.restype = ctypes.c_int
        self.lib.kin_mirror_canvas.argtypes = [ctypes.c_void_p]
        self.lib.kin_mirror_canvas.restype = ctypes.c_void_p
        self.lib.kin_mirror_ops_to_json.argtypes = [
            ctypes.c_void_p,
            ctypes.c_char_p,
            ctypes.c_size_t,
        ]
        self.lib.kin_mirror_ops_to_json.restype = ctypes.c_size_t
        self.lib.kin_mirror_stats.argtypes = [ctypes.c_void_p]
        self.lib.kin_mirror_stats.restype = ctypes.POINTER(MirrorStats)
        self.lib.kin_mirror_sizeof.restype = ctypes.c_size_t
        self.lib.kin_mirror_frame_index.argtypes = [ctypes.c_void_p]
        self.lib.kin_mirror_frame_index.restype = ctypes.c_uint64
        self._size = self.lib.kin_mirror_sizeof()
        self.mirror = ctypes.create_string_buffer(self._size)

    def init(self) -> None:
        self.lib.kin_mirror_init(ctypes.byref(self.mirror))

    def feed_chunk(self, chunk: bytes) -> int:
        buf = ctypes.create_string_buffer(chunk, len(chunk))
        return self.lib.kin_mirror_feed_chunk(
            ctypes.byref(self.mirror), ctypes.byref(buf), len(chunk)
        )

    def feed_frame(self, frame: bytes) -> int:
        buf = ctypes.create_string_buffer(frame, len(frame))
        return self.lib.kin_mirror_feed_frame(
            ctypes.byref(self.mirror), ctypes.byref(buf), len(frame)
        )

    def frame_json(self) -> dict:
        buf = ctypes.create_string_buffer(JSON_CAP)
        self.lib.kin_mirror_ops_to_json(ctypes.byref(self.mirror), buf, JSON_CAP)
        return json.loads(buf.value.decode("ascii"))

    def stats(self) -> dict:
        ptr = self.lib.kin_mirror_stats(ctypes.byref(self.mirror))
        if not ptr:
            return {}
        return {name: getattr(ptr.contents, name) for name, _ in MirrorStats._fields_}

    def canvas_rgb(self) -> bytes:
        """The presented canvas as RGB888 bytes (row-major, 240x240)."""
        ptr = self.lib.kin_mirror_canvas(ctypes.byref(self.mirror))
        if not ptr:
            return b""
        raw = ctypes.string_at(ptr, PIXELS * 2)
        out = bytearray(PIXELS * 3)
        for i in range(PIXELS):
            p = raw[2 * i] | (raw[2 * i + 1] << 8)
            out[3 * i + 0] = ((p >> 11) & 0x1F) * 255 // 31
            out[3 * i + 1] = ((p >> 5) & 0x3F) * 255 // 63
            out[3 * i + 2] = (p & 0x1F) * 255 // 31
        return bytes(out)


def build_shim(repo_root: pathlib.Path, build_dir: pathlib.Path) -> pathlib.Path:
    """Compile desktop/kin_mirror.c (which includes the src/ wire sources)
    into a shared object with the same strict flags the desktop build uses."""
    cc = shutil.which("cc") or shutil.which("clang")
    if not cc:
        sys.exit("kdp_replay: no C compiler found; cannot build the decoder shim")
    build_dir.mkdir(parents=True, exist_ok=True)
    so_path = build_dir / ("kin_mirror.dylib" if sys.platform == "darwin" else "kin_mirror.so")
    src = repo_root / "desktop" / "kin_mirror.c"
    cmd = [
        cc,
        "-O2",
        "-std=c11",
        "-fPIC",
        "-shared",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
        "-Werror",
        f"-I{repo_root / 'src'}",
        f"-I{repo_root / 'desktop'}",
        str(src),
        "-o",
        str(so_path),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        sys.exit(f"kdp_replay: failed to build decoder shim:\n{proc.stderr}")
    return so_path


# ---------------------------------------------------------------------------
# Stream parsing (frozen container format, tests/fixtures/kdp/README.md):
#
#   u16 LE chunk length   (wire header + payload, i.e. 4 + payload)
#   u8 seq | u8 index | u8 count | u8 flags   <- the chunk exactly as shipped
#   u8[payload]                               <- chunk payload
#
# Chunks are concatenated in arrival order; the length prefix makes the
# container self-describing (the wire bytes inside each record are
# untouched). This is the format produced by `make kdp-fixtures`.
# ---------------------------------------------------------------------------


def parse_stream(data: bytes, capacity: int | None) -> list:
    """Split a streams/*.kdp file into (seq, index, count, flags, payload).

    The `capacity` argument is accepted for compatibility; the container is
    self-describing, so it is not needed.
    """
    del capacity
    records: list = []
    pos = 0
    while pos < len(data):
        if pos + 2 > len(data):
            raise ValueError("truncated stream length prefix")
        chunk_len = data[pos] | (data[pos + 1] << 8)
        pos += 2
        if chunk_len < 4 or pos + chunk_len > len(data):
            raise ValueError("chunk runs past end of stream")
        seq, index, count, flags = data[pos], data[pos + 1], data[pos + 2], data[pos + 3]
        payload = data[pos + 4 : pos + chunk_len]
        if count == 0 or index >= count:
            raise ValueError("chunk header is not structurally valid")
        records.append((seq, index, count, flags, payload))
        pos += chunk_len
    return records


def find_oracle(fixture: pathlib.Path, fixtures_dir: pathlib.Path) -> pathlib.Path | None:
    """The oracle is <name>.json next to the fixture, or in the fixture root."""
    sidecar = fixture.with_suffix(".json")
    if sidecar.is_file():
        return sidecar
    root = fixtures_dir / f"{fixture.stem}.json"
    if root.is_file():
        return root
    return None


def op_counts(ops: list) -> dict:
    counts: dict = {}
    for op in ops:
        counts[op["name"]] = counts.get(op["name"], 0) + 1
    return counts


def dump_escape(data: bytes) -> str:
    """Canonical text form used by the fixture dumps: printable ASCII
    verbatim (backslash escaped), every other byte as \\xNN."""
    out = []
    for b in data:
        if 0x20 <= b <= 0x7E and b != 0x5C:
            out.append(chr(b))
        else:
            out.append(f"\\x{b:02x}")
    return "".join(out)


def normalize_text(value: str) -> str:
    """The C mirror escapes each raw text byte as \\u00XX, so json.loads
    yields one latin-1 code unit per byte; re-encode to recover the bytes
    and render them in the dump's canonical form."""
    try:
        return dump_escape(value.encode("latin-1"))
    except UnicodeEncodeError:
        return value


def compare_op(ours: dict, theirs: dict, path: str) -> list:
    """Compare one decoded op against one oracle op. Returns problems.

    Oracle schema (frozen, tests/fixtures/kdp/README.md): `op` is the human
    name, `name` is the "0xNN" hex form, `opcode` is the numeric value, and
    byte-ish string fields use the dump's \\xNN escaping.
    """
    problems = []
    oracle_opcode = theirs.get("opcode")
    if oracle_opcode is None:
        raw = theirs.get("name", theirs.get("op", ""))
        try:
            oracle_opcode = int(raw, 16) if isinstance(raw, str) else int(raw)
        except (TypeError, ValueError):
            oracle_opcode = None
    if oracle_opcode is not None and ours.get("op") != oracle_opcode:
        problems.append(f"{path}: opcode {ours['op']} != oracle {oracle_opcode}")
    oracle_name = theirs.get("op")
    if oracle_name is not None and ours.get("name") != oracle_name:
        problems.append(f"{path}: name {ours['name']!r} != oracle {oracle_name!r}")
    if "payload_bytes" in theirs and theirs["payload_bytes"] != ours.get("payload_bytes"):
        problems.append(
            f"{path}: payload_bytes {ours.get('payload_bytes')} != oracle {theirs['payload_bytes']}"
        )
    if "fields" in theirs:
        for key, want in theirs["fields"].items():
            got = ours.get("fields", {}).get(key)
            if isinstance(want, str) and isinstance(got, str):
                # The oracle keeps the dump's canonical \\xNN escaping;
                # normalize the decoder's latin-1-recovered text to it.
                got = normalize_text(got)
            if got != want:
                problems.append(f"{path}: field {key!r} = {got!r} != oracle {want!r}")
    return problems


def run_fixture(shim: MirrorShim, fixture: pathlib.Path, oracle: dict | None) -> dict:
    """Feed one fixture through the C mirror. Returns the audit."""
    data = fixture.read_bytes()
    is_stream = fixture.parent.name == "streams"
    capacity = oracle.get("chunk_payload") if oracle else None

    shim.init()
    frames = []
    stale_dropped = 0
    bad_input = 0
    chunks = 0

    if is_stream:
        records = parse_stream(data, capacity)
        for seq, index, count, flags, payload in records:
            chunks += 1
            chunk = bytes((seq, index, count, flags)) + payload
            event = shim.feed_chunk(chunk)
            if event == EV_STALE_DROPPED:
                stale_dropped += 1
            elif event == EV_BAD_INPUT:
                bad_input += 1
            if event in FRAME_EVENTS:
                frames.append(shim.frame_json())
    else:
        event = shim.feed_frame(data)
        if event in FRAME_EVENTS:
            frames.append(shim.frame_json())
        elif event == EV_BAD_INPUT:
            bad_input += 1

    # The authoritative counters live in the mirror itself: a stale drop whose
    # replacement frame completes on the same chunk is only visible there.
    stats = shim.stats()
    if stats.get("stale_dropped", 0) > stale_dropped:
        stale_dropped = stats["stale_dropped"]
    if stats.get("bad_inputs", 0) > bad_input:
        bad_input = stats["bad_inputs"]

    return {
        "fixture": str(fixture.relative_to(fixture.parents[2])),
        "is_stream": is_stream,
        "chunks": chunks,
        "stale_dropped": stale_dropped,
        "bad_input": bad_input,
        "frames": frames,
        "canvas_rgb": shim.canvas_rgb(),
        "stats": stats,
    }


def audit_fixture(result: dict, oracle: dict | None, verbose: bool) -> tuple[bool, str]:
    """Compare the decoded frames against the oracle. Returns (match, report)."""
    lines = []
    problems = []
    frames = result["frames"]
    ops = [op for frame in frames for op in frame["ops"]]

    header = (
        f"{result['fixture']}: {len(frames)} decoded frame(s), "
        f"{result['stale_dropped']} stale drop(s), ops {dict(sorted(op_counts(ops).items()))}"
    )

    if oracle is None:
        return False, f"{header}\n  MISSING ORACLE (<name>.json next to the fixture)"

    if "chunk_payload" in oracle and oracle["chunk_payload"] is not None:
        header += f", chunk_payload {oracle['chunk_payload']}"

    oracle_frames = oracle.get("frames")
    if oracle_frames is not None:
        # Oracle records are per transport stream (seq/chunks/complete);
        # the mirror decodes exactly the frames whose record completed.
        expected_frames = sum(1 for r in oracle_frames if r.get("complete"))
        if expected_frames != len(frames):
            problems.append(f"frame count {len(frames)} != oracle completed {expected_frames}")
        for i, ours in enumerate(frames):
            where = f"frame[{i}]"
            if "decoded_payload_length" in oracle and oracle["decoded_payload_length"] != ours.get(
                "frame_bytes"
            ):
                problems.append(
                    f"{where}: frame_bytes {ours.get('frame_bytes')}"
                    f" != oracle decoded_payload_length {oracle['decoded_payload_length']}"
                )
            if "ops" in oracle:
                if len(oracle["ops"]) != len(ours["ops"]):
                    problems.append(f"{where}: op count {len(ours['ops'])} != oracle")
                for j, want in enumerate(oracle["ops"]):
                    if j < len(ours["ops"]):
                        problems.extend(compare_op(ours["ops"][j], want, f"{where}.ops[{j}]"))
                    else:
                        problems.append(f"{where}.ops[{j}]: oracle op missing from decode")

    if "ops" in oracle:
        if len(oracle["ops"]) != len(ops):
            problems.append(f"flattened op count {len(ops)} != oracle {len(oracle['ops'])}")
        for j, want in enumerate(oracle["ops"]):
            if j < len(ops):
                problems.extend(compare_op(ops[j], want, f"ops[{j}]"))
            else:
                problems.append(f"ops[{j}]: oracle op missing from decode")

    if verbose:
        for frame in frames:
            lines.append(f"  {frame['event']} payload={frame['decoded_payload_bytes']}:")
            for op in frame["ops"]:
                lines.append(f"    {op['name']} {op['fields']}")

    if problems:
        lines.append(header)
        lines.extend(f"  MISMATCH: {p}" for p in problems)
        return False, "\n".join(lines)

    lines.append(f"{header} -> MATCH")
    return True, "\n".join(lines)


def write_ppm(path: pathlib.Path, rgb: bytes) -> None:
    """Write the canvas as a P6 PPM (upside-down so it reads top-first)."""
    rows = b"".join(rgb[y * WIDTH * 3 : (y + 1) * WIDTH * 3] for y in range(HEIGHT - 1, -1, -1))
    path.write_bytes(b"P6\n%d %d\n255\n" % (WIDTH, HEIGHT) + rows)


def collect_fixtures(fixtures_dir: pathlib.Path, streams: list, frames: list) -> list:
    """All fixtures in deterministic order, or exactly the ones requested."""
    if streams or frames:
        picked = [pathlib.Path(p) for p in streams + frames]
        return picked
    found = []
    streams_dir = fixtures_dir / "streams"
    if streams_dir.is_dir():
        found += sorted(streams_dir.glob("*.kdp"))
    frames_dir = fixtures_dir / "frames"
    if frames_dir.is_dir():
        found += sorted(frames_dir.glob("*.kdp"))
    return found


def cmd_headless(args: argparse.Namespace, shim: MirrorShim, fixtures: list) -> int:
    ok = True
    for fixture in fixtures:
        oracle_path = find_oracle(fixture, args.fixtures_dir)
        oracle = None
        if oracle_path:
            oracle = json.loads(oracle_path.read_text(encoding="utf-8"))
        elif not args.allow_missing_oracle:
            oracle = None
        result = run_fixture(shim, fixture, oracle)
        match, report = audit_fixture(result, oracle, args.verbose)
        ok = ok and match
        print(report)
        if args.dump_dir:
            dump = pathlib.Path(args.dump_dir)
            dump.mkdir(parents=True, exist_ok=True)
            name = fixture.parent.name + "_" + fixture.stem
            write_ppm(dump / f"{name}.ppm", result["canvas_rgb"])
    print(f"\n{'ALL FIXTURES MATCH' if ok else 'MISMATCHES FOUND'}")
    return 0 if ok else 1


def cmd_interactive(args: argparse.Namespace, shim: MirrorShim, fixtures: list) -> int:
    try:
        from raylib import (  # type: ignore
            KEY_DOWN,
            KEY_R,
            KEY_RIGHT,
            KEY_SPACE,
            KEY_UP,
            BeginDrawing,
            CheckCollisionPointRec,
            ClearBackground,
            CloseWindow,
            DrawRectangle,
            DrawRectangleLines,
            DrawText,
            DrawTextureEx,
            EndDrawing,
            GetMousePosition,
            GetMouseWheelMove,
            GetTime,
            InitWindow,
            IsKeyPressed,
            IsMouseButtonPressed,
            IsTextureValid,
            LoadTextureFromImage,
            SetTargetFPS,
            UnloadTexture,
            UpdateTexture,
            WindowShouldClose,
            ffi,
        )
    except ImportError:
        sys.exit(
            "kdp_replay: interactive mode needs the optional raylib Python binding.\n"
            "  pip install raylib\n"
            "(headless mode has no dependencies.)"
        )

    sel = 0
    next_frame_time = 0.0
    scroll = 0

    InitWindow(960, 660, b"KDP replay")
    SetTargetFPS(60)

    state = {
        "records": None,
        "data": None,
        "is_stream": False,
        "presented": 0,
        "play_pos": 0,
        "playing": False,
        "texture": None,
        "last_json": "",
    }

    def load_index(i: int) -> None:
        oracle_path = find_oracle(fixtures[i], args.fixtures_dir)
        oracle = json.loads(oracle_path.read_text(encoding="utf-8")) if oracle_path else None
        data = fixtures[i].read_bytes()
        is_stream = fixtures[i].parent.name == "streams"
        capacity = oracle.get("chunk_payload") if oracle else None
        if is_stream:
            try:
                state["records"] = parse_stream(data, capacity)
            except ValueError as err:
                print(f"cannot parse {fixtures[i]}: {err}")
                return
        else:
            state["records"] = None
        state["data"] = data
        state["is_stream"] = is_stream
        state["play_pos"] = 0
        state["presented"] = 0
        state["playing"] = False
        state["last_json"] = ""
        shim.init()
        if state["texture"] is not None and IsTextureValid(state["texture"]):
            UnloadTexture(state["texture"])
        black = bytearray(PIXELS * 4)
        buf = ffi.from_buffer(black)
        img = ffi.new(
            "struct Image *",
            {"data": buf, "width": WIDTH, "height": HEIGHT, "mipmaps": 1, "format": 7},
        )[0]
        state["texture"] = LoadTextureFromImage(img)

    def step_frame() -> bool:
        """Feed until one frame completes; False when the fixture is done."""
        records = state["records"]
        guard = 0
        while guard < 65536:
            if records is not None:
                if state["play_pos"] >= len(records):
                    return False
                seq, index, count, flags, payload = records[state["play_pos"]]
                chunk = bytes((seq, index, count, flags)) + payload
                event = shim.feed_chunk(chunk)
                state["play_pos"] += 1
            else:
                event = shim.feed_frame(state["data"])
                state["play_pos"] = 1
            if event in FRAME_EVENTS:
                state["last_json"] = json.dumps(shim.frame_json())
                if event == EV_FRAME_RENDERED:
                    rgb = shim.canvas_rgb()
                    rgba = bytearray(PIXELS * 4)
                    for i in range(PIXELS):
                        rgba[4 * i + 0] = rgb[3 * i + 0]
                        rgba[4 * i + 1] = rgb[3 * i + 1]
                        rgba[4 * i + 2] = rgb[3 * i + 2]
                        rgba[4 * i + 3] = 255
                    buf = ffi.from_buffer(rgba)
                    img = ffi.new(
                        "struct Image *",
                        {"data": buf, "width": WIDTH, "height": HEIGHT, "mipmaps": 1, "format": 7},
                    )[0]
                    if state["texture"] is not None and IsTextureValid(state["texture"]):
                        UpdateTexture(state["texture"], buf)
                    else:
                        state["texture"] = LoadTextureFromImage(img)
                    state["presented"] += 1
                return True
            if state["play_pos"] >= (len(records) if records is not None else 1):
                return False
            guard += 1
        return False

    load_index(0)
    while not WindowShouldClose():
        if IsKeyPressed(KEY_SPACE):
            state["playing"] = not state["playing"]
        if IsKeyPressed(KEY_R):
            shim.init()
            state["play_pos"] = 0
            state["presented"] = 0
        if IsKeyPressed(KEY_RIGHT):
            state["playing"] = False
            step_frame()
        if IsKeyPressed(KEY_UP):
            sel = (sel - 1) % len(fixtures)
            load_index(sel)
        if IsKeyPressed(KEY_DOWN):
            sel = (sel + 1) % len(fixtures)
            load_index(sel)
        wheel = GetMouseWheelMove()
        if wheel:
            scroll -= int(wheel) * 20
            scroll = max(0, min(scroll, max(0, len(fixtures) * 20 - 480)))
        mouse = GetMousePosition()
        for i in range(len(fixtures)):
            rect = (24.0, 80.0 + i * 20 - scroll, 240.0, 19.0)
            if CheckCollisionPointRec(mouse, rect) and IsMouseButtonPressed(0):
                sel = i
                load_index(i)
        if state["playing"] and GetTime() >= next_frame_time:
            if not step_frame():
                state["playing"] = False
            next_frame_time = GetTime() + 1.0 / 30.0

        BeginDrawing()
        ClearBackground((248, 248, 252, 255))
        DrawText(b"KDP replay - fixtures", 24, 24, 22, (30, 30, 32, 255))
        for i in range(len(fixtures)):
            rect = (24.0, 80.0 + i * 20 - scroll, 240.0, 19.0)
            if i == sel:
                DrawRectangle(
                    int(rect[0]), int(rect[1]), int(rect[2]), int(rect[3]), (230, 230, 235, 255)
                )
            name = fixtures[i].relative_to(args.fixtures_dir).as_posix().encode()
            DrawText(
                name + (b"  <" if i == sel else b""),
                30,
                int(rect[1]) + 3,
                12,
                (30, 30, 32, 255) if i == sel else (142, 142, 147, 255),
            )
        DrawText(
            b"Space play/pause  |  Right step  |  R restart  |  Up/Down select",
            24,
            620,
            13,
            (142, 142, 147, 255),
        )
        if state["texture"] is not None and IsTextureValid(state["texture"]):
            DrawRectangle(316, 76, 488, 488, (255, 255, 255, 255))
            DrawRectangleLines(316, 76, 488, 488, (220, 220, 225, 255))
            DrawTextureEx(state["texture"], (320.0, 80.0), 0.0, 2.0, (255, 255, 255, 255))
        status = (
            f"{'playing' if state['playing'] else 'paused'}  |  presented "
            f"{state['presented']}  |  {'stream' if state['is_stream'] else 'frame'}"
        ).encode()
        DrawText(status, 320, 580, 13, (30, 30, 32, 255))
        DrawText(state["last_json"][:160].encode(), 320, 600, 11, (142, 142, 147, 255))
        EndDrawing()

    if state["texture"] is not None and IsTextureValid(state["texture"]):
        UnloadTexture(state["texture"])
    CloseWindow()
    return 0


def main(argv: list | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Replay KDP fixtures through the shared C decoder (byte-exact)."
    )
    parser.add_argument(
        "--fixtures-dir",
        type=pathlib.Path,
        default=None,
        help="fixture root (default: <repo>/tests/fixtures/kdp, or $KDP_FIXTURES_DIR)",
    )
    parser.add_argument("-s", "--stream", action="append", default=[], help="a streams/*.kdp path")
    parser.add_argument("-f", "--frame", action="append", default=[], help="a frames/*.kdp path")
    parser.add_argument("-i", "--interactive", action="store_true", help="raylib window")
    parser.add_argument("--list", action="store_true", help="list fixtures and exit")
    parser.add_argument(
        "--dump-dir", type=pathlib.Path, default=None, help="write PPM of final canvas"
    )
    parser.add_argument(
        "--allow-missing-oracle", action="store_true", help="don't fail on missing .json"
    )
    parser.add_argument("--verbose", action="store_true", help="print per-frame op lists")
    parser.add_argument(
        "--build-dir", type=pathlib.Path, default=None, help="keep the built shim here"
    )
    parser.add_argument("--keep-build", action="store_true", help="keep the temporary build dir")
    args = parser.parse_args(argv)

    repo_root = pathlib.Path(__file__).resolve().parent.parent
    if args.fixtures_dir is None:
        env_dir = os.environ.get("KDP_FIXTURES_DIR")
        args.fixtures_dir = (
            pathlib.Path(env_dir) if env_dir else repo_root / "tests" / "fixtures" / "kdp"
        )

    if not args.fixtures_dir.is_dir():
        sys.exit(f"kdp_replay: fixtures dir not found: {args.fixtures_dir}")

    fixtures = collect_fixtures(args.fixtures_dir, args.stream, args.frame)
    if not fixtures:
        sys.exit(f"kdp_replay: no fixtures under {args.fixtures_dir}")

    if args.list:
        for fixture in fixtures:
            oracle = find_oracle(fixture, args.fixtures_dir)
            kind = "stream" if fixture.parent.name == "streams" else "frame"
            print(
                f"{fixture.relative_to(args.fixtures_dir)}  [{kind}]  oracle: "
                f"{'yes' if oracle else 'MISSING'}"
            )
        return 0

    build_dir = args.build_dir
    if build_dir is None:
        if args.keep_build:
            build_dir = repo_root / "build" / "kdp-replay"
            build_dir.mkdir(parents=True, exist_ok=True)
        else:
            build_dir = pathlib.Path(tempfile.mkdtemp(prefix="kdp_replay_"))
    so_path = build_shim(repo_root, build_dir)
    shim = MirrorShim(str(so_path))

    if args.interactive:
        return cmd_interactive(args, shim, fixtures)
    return cmd_headless(args, shim, fixtures)


if __name__ == "__main__":
    sys.exit(main())
