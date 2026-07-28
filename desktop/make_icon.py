#!/usr/bin/env python3
"""Generate KIN Sync app icon as .icns via PPM + sips + iconutil."""

import struct, sys, os, subprocess, tempfile, shutil

OUT_DIR = os.path.join(os.path.dirname(__file__), "build")
ICON_DIR = os.path.join(OUT_DIR, "AppIcon.iconset")
ICNS_PATH = os.path.join(OUT_DIR, "AppIcon.icns")
BASE = 1024

def write_ppm(path, w, h, pixels):
    with open(path, "wb") as f:
        f.write(f"P6\n{w} {h}\n255\n".encode())
        f.write(bytes(pixels))

def main():
    os.makedirs(ICON_DIR, exist_ok=True)

    # Generate a 1024x1024 icon with a rounded-rect design
    # Colors
    BG      = (44, 44, 46)     # dark gray background
    ACCENT  = (0, 122, 255)   # blue accent
    WHITE   = (255, 255, 255)
    DIM     = (142, 142, 147)

    cx, cy = BASE // 2, BASE // 2
    r_out  = BASE * 200 // 1024  # corner radius for outer rect
    r_in   = BASE * 160 // 1024

    pixels = []
    for y in range(BASE):
        for x in range(BASE):
            # Distance from corners for rounded rect
            dx = min(x, BASE - x)
            dy = min(y, BASE - y)
            corner_dist = int((dx**2 + dy**2)**0.5)

            # Outer rounded rect (the icon shape)
            in_outer = dx > r_out or dy > r_out
            if in_outer and corner_dist > r_out:
                pixels.extend(BG)
                continue

            # Inner rounded rect (accent area)
            inner_margin = BASE * 140 // 1024
            ix, iy = x - inner_margin, y - inner_margin
            iw = BASE - 2 * inner_margin
            idx = min(ix, iw - ix)
            idy = min(iy, iw - iy)
            inner_corner = int((max(idx, 0)**2 + max(idy, 0)**2)**0.5)
            in_inner = (ix < 0 or iy < 0 or ix >= iw or iy >= iw or
                       (idx > r_in or idy > r_in) and inner_corner > r_in)

            if not in_inner:
                pixels.extend(ACCENT)
                continue

            # Music note shape (simplified)
            nx = x - cx
            ny = y - cy
            # Note head: circle at (-80, 80)
            head_dx, head_dy = nx + 80, ny - 80
            head_dist = int((head_dx**2 + head_dy**2)**0.5)
            head_r = BASE * 100 // 1024
            # Stem: vertical bar at x=20
            stem_x, stem_y = nx, ny
            in_stem = abs(stem_x - 20) < 18 and -180 < stem_y < 100
            # Flag: small curve at top of stem
            flag_dx, flag_dy = nx - 20, ny + 180
            flag_dist = int((flag_dx**2 + flag_dy**2)**0.5)

            if head_dist < head_r:
                pixels.extend(WHITE)
            elif in_stem:
                pixels.extend(WHITE)
            elif flag_dist < head_r * 0.8 and ny < -100:
                pixels.extend(WHITE)
            else:
                pixels.extend(BG)

    ppm_path = os.path.join(ICON_DIR, "icon_1024x1024.ppm")
    write_ppm(ppm_path, BASE, BASE, pixels)

    # Use sips to convert to PNG
    png_path = os.path.join(ICON_DIR, "icon_1024x1024.png")
    subprocess.run(["sips", "-s", "format", "png", ppm_path, "--out", png_path], check=True,
                   capture_output=True)

    # Generate all required sizes
    sizes = [16, 32, 64, 128, 256, 512, 1024]
    for s in sizes:
        name = f"icon_{s}x{s}.png"
        out = os.path.join(ICON_DIR, name)
        subprocess.run(["sips", "-z", str(s), str(s), png_path, "--out", out], check=True,
                       capture_output=True)
        if s * 2 <= 1024:
            name2x = f"icon_{s}x{s}@2x.png"
            out2x = os.path.join(ICON_DIR, name2x)
            subprocess.run(["sips", "-z", str(s*2), str(s*2), png_path, "--out", out2x],
                           check=True, capture_output=True)

    # Clean up the PPM
    os.remove(ppm_path)

    # Build .icns with iconutil
    subprocess.run(["iconutil", "-c", "icns", ICON_DIR, "--output", ICNS_PATH], check=True)

    print(f"✅ AppIcon.icns created at {ICNS_PATH}")

if __name__ == "__main__":
    main()
