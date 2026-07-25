#!/usr/bin/env python3
"""Serve the live 240x240 RGB565 framebuffer through a J-Link connection."""

import argparse
import http.server
import json
import pathlib
import socket
import struct
import threading

import ap510l_flash as flash
import pylink
from devtools import find_jlink_library
from elftools.elf.elffile import ELFFile

WIDTH = 240
HEIGHT = 240


def symbol_address(elf_path, name):
    with elf_path.open("rb") as stream:
        elf = ELFFile(stream)
        symbols = elf.get_section_by_name(".symtab")
        matches = symbols.get_symbol_by_name(name) if symbols else None
        if not matches:
            raise RuntimeError(f"{name} is missing from {elf_path}")
        return int(matches[0]["st_value"])


def rgb565_to_bmp(pixels):
    row_bytes = WIDTH * 3
    pixel_bytes = bytearray(row_bytes * HEIGHT)
    output = 0
    for row in range(HEIGHT - 1, -1, -1):
        base = row * WIDTH
        for column in range(WIDTH):
            value = pixels[base + column]
            red = ((value >> 11) & 0x1F) * 255 // 31
            green = ((value >> 5) & 0x3F) * 255 // 63
            blue = (value & 0x1F) * 255 // 31
            pixel_bytes[output : output + 3] = bytes((blue, green, red))
            output += 3

    offset = 54
    size = offset + len(pixel_bytes)
    header = struct.pack("<2sIHHI", b"BM", size, 0, 0, offset)
    dib = struct.pack(
        "<IIIHHIIIIII",
        40,
        WIDTH,
        HEIGHT,
        1,
        24,
        0,
        len(pixel_bytes),
        2835,
        2835,
        0,
        0,
    )
    return header + dib + pixel_bytes


class FrameState:
    def __init__(self):
        self.lock = threading.Lock()
        self.bmp = b""
        self.number = 0
        self.error = None


def page():
    return b"""<!doctype html>
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Apollo510 UI Preview</title>
<style>
html,body{height:100%;margin:0;background:#10141c;color:#eee;font:14px system-ui}
main{height:100%;display:grid;place-content:center;text-align:center;gap:12px}
img{width:min(80vw,720px);height:min(80vw,720px);image-rendering:pixelated;
border-radius:18px;box-shadow:0 20px 70px #0009}
</style>
<main><img id="screen" width="240" height="240"><div id="status">connecting...</div></main>
<script>
const screen=document.querySelector('#screen'), status=document.querySelector('#status');
async function tick(){
  try {
    const info=await (await fetch('/status')).json();
    screen.src='/frame.bmp?n='+info.frame;
    status.textContent='frame '+info.frame+' - J-Link live mirror';
  } catch(e){status.textContent=e}
  setTimeout(tick,100);
}
tick();
</script>"""


def make_handler(state):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path == "/" or self.path.startswith("/index"):
                payload = page()
                content_type = "text/html"
            elif self.path.startswith("/frame.bmp"):
                with state.lock:
                    payload = state.bmp
                content_type = "image/bmp"
            elif self.path.startswith("/status"):
                with state.lock:
                    payload = json.dumps({"frame": state.number, "error": state.error}).encode()
                content_type = "application/json"
            else:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(payload)

        def log_message(self, format_string, *args):
            del format_string, args

    return Handler


def capture_loop(jlink, framebuffer_symbol, frame_symbol, state, stop):
    previous = -1
    while not stop.is_set():
        try:
            frame = jlink.memory_read32(frame_symbol, 1)[0]
            if frame != previous:
                address = jlink.memory_read32(framebuffer_symbol, 1)[0]
                pixels = jlink.memory_read16(address, WIDTH * HEIGHT)
                bmp = rgb565_to_bmp(pixels)
                with state.lock:
                    state.bmp = bmp
                    state.number = frame
                    state.error = None
                previous = frame
        except Exception as error:  # Keep serving the last good frame.
            with state.lock:
                state.error = str(error)
        stop.wait(0.05)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--elf",
        type=pathlib.Path,
        default=pathlib.Path("build/gcc-debug/ap510dl_template"),
    )
    parser.add_argument("--serial", type=int)
    parser.add_argument("--jlink-lib", type=pathlib.Path)
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8510)
    args = parser.parse_args()

    framebuffer = symbol_address(args.elf, "g_display_framebuffer_address")
    frame_number = symbol_address(args.elf, "g_display_frame_number")
    library = args.jlink_lib or find_jlink_library()
    jlink = pylink.JLink(lib=pylink.library.Library(str(library)))
    stop = threading.Event()
    try:
        flash.connect(jlink, args.serial)
        flash.validate_target(jlink)
        state = FrameState()
        capture = threading.Thread(
            target=capture_loop,
            args=(jlink, framebuffer, frame_number, state, stop),
            daemon=True,
        )
        capture.start()
        server = http.server.ThreadingHTTPServer((args.bind, args.port), make_handler(state))
        host = socket.gethostbyname(socket.gethostname())
        print(f"UI preview: http://127.0.0.1:{args.port}")
        print(f"Phone/LAN:  http://{host}:{args.port}")
        server.serve_forever()
    finally:
        stop.set()
        if jlink.opened():
            jlink.close()


if __name__ == "__main__":
    main()
