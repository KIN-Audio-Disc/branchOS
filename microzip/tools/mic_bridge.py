#!/usr/bin/env python3
"""MicroZip ASR host bridge: MacBook microphone -> Apollo510D Lite -> transcript.

Streams 16 kHz mono PCM to the target over the J-Link RTT down-channel and
prints the transcript, endpoints and real-time factor the target sends back.

    # what the mic bridge sees
    microzip/tools/mic_bridge.py --list-mics

    # live microphone, 15 seconds
    microzip/tools/mic_bridge.py --seconds 15

    # a wav file instead of the mic (deterministic, good for regressions)
    microzip/tools/mic_bridge.py --wav note.wav

    # everything except the probe (no hardware needed)
    microzip/tools/mic_bridge.py --self-test

Requires the firmware built with -DAP510_ENABLE_MICROZIP_BRIDGE=ON, which boots
straight into mz_bridge_run() instead of the creative runtime.
"""

import argparse
import os
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
import wave

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_ELF = os.path.join(REPO, "build", "mzasr", "ap510dl_template")
SAMPLE_RATE = 16000
CHANNEL_PCM = 0
CHANNEL_CTL = 1

# Commands understood by the target (mz_rtt_cmd_t in rtt_bridge.h).
CMD_RESET, CMD_STATS, CMD_FLUSH, CMD_CALIB = b"R", b"S", b"F", b"C"

# Real back-pressure is momentary. Anything past this is a target that is not
# reading the channel at all -- wrong image, or a firmware stuck before its
# main loop.
STALL_TIMEOUT = 5.0


def die(msg, hint=None):
    print(f"error: {msg}", file=sys.stderr)
    if hint:
        print(f"       {hint}", file=sys.stderr)
    sys.exit(1)


# ------------------------------------------------------------------ symbols --


def control_block_address(elf):
    """Read `_mz_rtt_cb` from the ELF.

    Handing J-Link the exact address is more reliable than letting it scan RAM
    for the ID string, and it fails loudly if the ELF and the flashed image
    have drifted apart.
    """
    if not os.path.exists(elf):
        die(f"ELF not found: {elf}",
            "build it with: nsx build --app-dir . --build-dir build/mzasr")
    nm = shutil.which("arm-none-eabi-nm") or shutil.which("nm")
    out = subprocess.run([nm, elf], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == "_mz_rtt_cb":
            return int(parts[0], 16)
    die("symbol _mz_rtt_cb not found in the ELF",
        "the firmware was probably built without -DAP510_ENABLE_MICROZIP_BRIDGE=ON")


# -------------------------------------------------------------------- audio --


def list_mics():
    if not shutil.which("ffmpeg"):
        die("ffmpeg not found", "brew install ffmpeg")
    proc = subprocess.run(
        ["ffmpeg", "-hide_banner", "-f", "avfoundation", "-list_devices", "true", "-i", ""],
        capture_output=True, text=True,
    )
    audio = False
    for line in proc.stderr.splitlines():
        if "AVFoundation audio devices" in line:
            audio = True
            continue
        if "AVFoundation video devices" in line:
            audio = False
        if audio and "] [" in line:
            print(line.split("] ", 1)[-1])


def mic_stream(device, chunk_bytes):
    """ffmpeg avfoundation -> 16 kHz mono s16le on stdout.

    ffmpeg does the resampling: the MacBook mic runs at 48 kHz and the model's
    frontend is defined at 16 kHz (§5), so the rate conversion has to happen
    somewhere and the host is the cheap place for it.
    """
    cmd = [
        "ffmpeg", "-hide_banner", "-loglevel", "error",
        "-f", "avfoundation", "-i", f":{device}",
        "-ac", "1", "-ar", str(SAMPLE_RATE), "-f", "s16le", "-",
    ]
    return subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            bufsize=chunk_bytes)


def wav_stream(path):
    with wave.open(path, "rb") as w:
        if w.getframerate() != SAMPLE_RATE or w.getnchannels() != 1 or w.getsampwidth() != 2:
            # Re-encode rather than refuse: the point is to get audio in.
            if not shutil.which("ffmpeg"):
                die(f"{path} is not 16 kHz mono s16, and ffmpeg is unavailable to convert it")
            out = subprocess.run(
                ["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", path,
                 "-ac", "1", "-ar", str(SAMPLE_RATE), "-f", "s16le", "-"],
                capture_output=True, check=True).stdout
            return out
        return w.readframes(w.getnframes())


# --------------------------------------------------------------------- RTT --


class Bridge:
    def __init__(self, jlink, addr):
        self.jlink = jlink
        self.lines = queue.Queue()
        self.stop = threading.Event()
        self.jlink.rtt_start(addr)
        deadline = time.time() + 5.0
        while time.time() < deadline:
            try:
                if self.jlink.rtt_get_num_up_buffers() >= 1:
                    break
            except Exception:
                pass
            time.sleep(0.05)
        self.reader = threading.Thread(target=self._read_loop, daemon=True)
        self.reader.start()

    def _read_loop(self):
        buf = b""
        while not self.stop.is_set():
            try:
                data = bytes(self.jlink.rtt_read(0, 1024))
            except Exception:
                data = b""
            if data:
                buf += data
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    self.lines.put(line.decode("utf-8", "replace").strip())
            else:
                time.sleep(0.005)

    def command(self, cmd):
        self.jlink.rtt_write(CHANNEL_CTL, list(cmd))

    def feed(self, data, realtime=True):
        """Write PCM, respecting the target's flow control.

        rtt_write returns how many bytes actually fit. When the target falls
        behind, the ring fills and the write short-returns -- that back-pressure
        *is* the real-time measurement, so it is surfaced rather than hidden.

        A target that never drains is a different thing entirely: it means the
        firmware on the board is not reading the PCM channel. Waiting on that
        forever looks exactly like a hung script, so it is called out instead.
        """
        sent = 0
        stalls = 0
        blocked_since = None
        while sent < len(data):
            n = self.jlink.rtt_write(CHANNEL_PCM, list(data[sent:sent + 1024]))
            if n == 0:
                stalls += 1
                if blocked_since is None:
                    blocked_since = time.time()
                elif time.time() - blocked_since > STALL_TIMEOUT:
                    die(f"target accepted no PCM for {STALL_TIMEOUT:.0f} s -- it is not "
                        "draining the RTT channel",
                        "flash the MicroZip image, not the default app: "
                        ".venv/bin/python -u tools/ap510l_flash.py "
                        "build/mzasr/ap510dl_template.bin")
                time.sleep(0.002)
                continue
            blocked_since = None
            sent += n
        return stalls

    def drain(self, timeout=0.0):
        out = []
        deadline = time.time() + timeout
        while True:
            try:
                out.append(self.lines.get_nowait())
            except queue.Empty:
                if time.time() >= deadline:
                    break
                time.sleep(0.01)
        return out

    def close(self):
        self.stop.set()
        try:
            self.jlink.rtt_stop()
        except Exception:
            pass


def show(line):
    if line.startswith("EOT"):
        print(f"\n  [note] {line[4:]}")
    elif line.startswith("TXT"):
        print(f"{line[4:]}", end="", flush=True)
    elif line.startswith("STAT"):
        print(f"\n  {line}")
    elif line:
        print(f"  {line}")


# -------------------------------------------------------------------- main --


def self_test(args):
    print("host-side checks (no probe needed)")
    addr = control_block_address(args.elf)
    print(f"  ELF                 {args.elf}")
    print(f"  _mz_rtt_cb          0x{addr:08x}")
    print(f"  ffmpeg              {shutil.which('ffmpeg') or 'MISSING'}")
    try:
        import pylink
        print(f"  pylink              {pylink.__version__}")
        j = pylink.JLink()
        emus = j.connected_emulators()
        print(f"  probes connected    {len(emus)}")
        for e in emus:
            print(f"    - {e.acProduct.decode()} serial {e.SerialNumber}")
        if not emus:
            print("  NOTE: no J-Link on USB. Reconnect the probe, then re-run without --self-test.")
    except ImportError:
        print("  pylink              MISSING (pip install pylink-square)")
    print("\nmicrophones:")
    list_mics()
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--elf", default=DEFAULT_ELF)
    ap.add_argument("--device", default="Cortex-M55", help="J-Link target device name")
    ap.add_argument("--serial", type=int, default=None, help="J-Link probe serial")
    ap.add_argument("--speed", type=int, default=4000, help="SWD speed, kHz")
    ap.add_argument("--mic", default="0", help="avfoundation audio device index")
    ap.add_argument("--seconds", type=float, default=15.0)
    ap.add_argument("--wav", default=None, help="feed a wav file instead of the microphone")
    ap.add_argument("--list-mics", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()

    if args.list_mics:
        list_mics()
        return 0
    if args.self_test:
        return self_test(args)

    try:
        import pylink
    except ImportError:
        die("pylink is not installed", "pip install pylink-square")

    addr = control_block_address(args.elf)

    jlink = pylink.JLink()
    jlink.open(serial_no=args.serial)
    if not jlink.connected():
        die("J-Link opened but no probe is connected",
            "check the USB cable and that no other J-Link session holds the probe")
    jlink.set_tif(pylink.enums.JLinkInterfaces.SWD)
    jlink.connect(args.device, speed=args.speed)
    print(f"connected: {args.device}, RTT control block at 0x{addr:08x}")

    bridge = Bridge(jlink, addr)
    for line in bridge.drain(1.0):
        show(line)
    bridge.command(CMD_RESET)

    total_stalls = 0
    started = time.time()
    try:
        if args.wav:
            data = wav_stream(args.wav)
            print(f"feeding {len(data)/2/SAMPLE_RATE:.1f} s from {args.wav}")
            total_stalls += bridge.feed(data)
        else:
            proc = mic_stream(args.mic, 3200)
            print(f"listening for {args.seconds:.0f} s -- speak now")
            while time.time() - started < args.seconds:
                chunk = proc.stdout.read(3200)  # 100 ms
                if not chunk:
                    err = proc.stderr.read().decode("utf-8", "replace")
                    die("microphone capture ended early", err.strip() or "check --mic index")
                total_stalls += bridge.feed(chunk)
                for line in bridge.drain():
                    show(line)
            proc.terminate()
    except KeyboardInterrupt:
        print("\ninterrupted")

    bridge.command(CMD_FLUSH)
    bridge.command(CMD_STATS)
    time.sleep(0.5)
    for line in bridge.drain(1.0):
        show(line)

    print(f"\nhost: {total_stalls} write stalls "
          f"({'target kept up' if total_stalls == 0 else 'target applied back-pressure'})")
    bridge.close()
    jlink.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
