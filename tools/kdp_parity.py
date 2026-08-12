#!/usr/bin/env python3
"""KDP v2 pixel-parity runner (tests/fixtures/kdp_v2/ parity gate).

Takes a KDP v2 fixture plus two renderer executables, runs both against the
fixture, and compares their 240x240 PPM output byte-for-byte. This is the
ground-truth gate that pins the Gyrfalcon parity bar (docs/GYRFALCON.md
section 8): software rasteriser == NemaP backend == desktop decoder == iOS
decoder, per fixture.

Renderer contract
-----------------
Each --render-* value is a shell command. The runner appends the fixture path
as the final argument and executes it. The renderer MUST:

  * render the fixture's LAST renderable frame -- the last frame that
    completes (FINAL chunk, valid END_FRAME CRC-16/ARC, survives
    drop-stale reassembly) -- or, for fixtures with no renderable frame,
    emit the 240x240 black canvas;
  * write exactly one P6 binary PPM (240x240, maxval 255, RGB565 -> RGB888
    via bit replication) to stdout;
  * send any logging to stderr (stdout is reserved for the PPM).

Example (after the desktop replay tool and a host Gyrfalcon renderer exist):

    python3 tools/kdp_parity.py \\
        --fixture tests/fixtures/kdp_v2/frames_basic.bin \\
        --render-a ./desktop/kdp_replay \\
        --render-b ./build/host_gyrfalcon_render \\
        --mask-round

Exit status: 0 = identical pixels, 1 = pixel diff, 2 = usage/runtime error.

`--mask-round` applies the compositor's inscribed-circle mask (KDP_V2.md
section 3.2 note 6) to BOTH images before comparing: pixels whose centers lie
outside the circle inscribed in the 240x240 canvas are zeroed. The circle is
radius 120 centered at the canvas center (119.5, 119.5); the test is
integer-only for determinism (pixel centers are doubled to avoid halves):

    dx = 2*x - 238, dy = 2*y - 238; inside iff dx*dx + dy*dy <= 240*240

`--golden <ppm>` additionally compares renderer A's output against a checked-
in golden PPM (tests/fixtures/kdp_v2/golden/), so a brand-new renderer can be
verified against the ground truth without needing a second renderer.
"""

import argparse
import pathlib
import shlex
import subprocess
import sys

CANVAS_W = 240
CANVAS_H = 240
PPM_HEADER = b"P6\n%d %d\n255\n" % (CANVAS_W, CANVAS_H)
PIXEL_BYTES = CANVAS_W * CANVAS_H * 3


def run_renderer(command: str, fixture: str) -> bytes:
    argv = shlex.split(command) + [fixture]
    try:
        proc = subprocess.run(argv, capture_output=True, check=False)
    except OSError as exc:
        sys.exit("error: cannot run renderer %r: %s" % (command, exc))
    if proc.returncode != 0:
        sys.exit(
            "error: renderer %r exited %d\n%s"
            % (command, proc.returncode, proc.stderr.decode(errors="replace"))
        )
    return proc.stdout


def parse_ppm(data: bytes, what: str) -> bytes:
    if not data.startswith(PPM_HEADER):
        raise ValueError(
            "%s: expected P6 PPM header %r, got %r"
            % (what, PPM_HEADER, data[:32])
        )
    pixels = data[len(PPM_HEADER):]
    if len(pixels) != PIXEL_BYTES:
        raise ValueError(
            "%s: %d pixel bytes, expected %d" % (what, len(pixels), PIXEL_BYTES)
        )
    return pixels


def round_mask(pixels: bytes) -> bytes:
    """Zero pixels whose centers fall outside the inscribed circle.

    The mask is applied to BOTH images before comparison so the compositor's
    round-panel clipping (KDP_V2.md section 3.2 note 6) cannot hide a
    difference in the corners.
    """
    out = bytearray(pixels)
    for y in range(CANVAS_H):
        for x in range(CANVAS_W):
            dx = 2 * x - (CANVAS_W - 2)
            dy = 2 * y - (CANVAS_H - 2)
            if dx * dx + dy * dy > CANVAS_W * CANVAS_H:
                i = (y * CANVAS_W + x) * 3
                out[i] = out[i + 1] = out[i + 2] = 0
    return bytes(out)


def first_diff(a: bytes, b: bytes):
    n = min(len(a), len(b))
    for i in range(n):
        if a[i] != b[i]:
            px = i // 3
            x = px % CANVAS_W
            y = px // CANVAS_W
            channel = i % 3
            return x, y, channel, a[i], b[i]
    if len(a) != len(b):
        return -1, -1, 0, len(a), len(b)
    return None


def compare(pixels_a: bytes, pixels_b: bytes, label: str) -> bool:
    diff = first_diff(pixels_a, pixels_b)
    if diff is None:
        return True
    x, y, channel, va, vb = diff
    names = ("R", "G", "B")
    if x < 0:
        print("FAIL %s: byte lengths differ (%d vs %d)" % (label, va, vb))
    else:
        print(
            "FAIL %s: first diff at (%d,%d) channel %s: %d vs %d"
            % (label, x, y, names[channel], va, vb)
        )
    return False


def main() -> int:
    parser = argparse.ArgumentParser(
        description="KDP v2 pixel-parity runner (byte-exact PPM comparison).",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Renderer contract: the command is run with the fixture path "
            "appended as the final argument and must write one 240x240 P6 PPM "
            "(maxval 255, RGB565->RGB888 bit replication) to stdout."
        ),
    )
    parser.add_argument("--fixture", required=True, help="KDP v2 fixture (.bin)")
    parser.add_argument("--render-a", required=True, help="renderer A shell command")
    parser.add_argument("--render-b", required=True, help="renderer B shell command")
    parser.add_argument(
        "--mask-round",
        action="store_true",
        help="apply the inscribed-circle compositor mask before comparing",
    )
    parser.add_argument(
        "--golden",
        metavar="PPM",
        help="also compare renderer A against this golden PPM (ground truth)",
    )
    args = parser.parse_args()

    fixture = args.fixture
    if not pathlib.Path(fixture).is_file():
        parser.error("fixture not found: %s" % fixture)

    stdout_a = run_renderer(args.render_a, fixture)
    stdout_b = run_renderer(args.render_b, fixture)
    try:
        pixels_a = parse_ppm(stdout_a, "renderer A")
        pixels_b = parse_ppm(stdout_b, "renderer B")
    except ValueError as exc:
        sys.exit("error: %s" % exc)

    if args.mask_round:
        pixels_a = round_mask(pixels_a)
        pixels_b = round_mask(pixels_b)

    ok = True
    if not compare(pixels_a, pixels_b, "A vs B"):
        ok = False

    if args.golden:
        try:
            golden = parse_ppm(pathlib.Path(args.golden).read_bytes(), "golden %s" % args.golden)
        except OSError as exc:
            sys.exit("error: cannot read golden %s: %s" % (args.golden, exc))
        except ValueError as exc:
            sys.exit("error: %s" % exc)
        if args.mask_round:
            golden = round_mask(golden)
        if not compare(pixels_a, golden, "A vs golden"):
            ok = False

    if not ok:
        print("parity FAILED for %s" % fixture)
        return 1
    print(
        "parity OK: renderers A and B pixel-identical%s on %s"
        % (" (round-masked)" if args.mask_round else "", fixture)
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
