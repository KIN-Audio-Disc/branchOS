#!/usr/bin/env python3
"""Arachnid Speak bridge: board RTT <-> a line-oriented stdio transport.

stdout carries only Speak lines (A0 header, S state, #facts, =replies, !errors)
so a Pi extension or any line reader can consume the device's state language.
stdin lines starting with '?' are written to the RTT down channel; the image
answers them from the running state/history ring with `=...` lines and `=.`.

Usage:
    tools/arachnid_speak_bridge.py --elf build/gcc-debug/branchos
    tools/arachnid_speak_bridge.py --replay saved_rtt.log   # offline test

Hardware note: this is a read/query probe session (RTT attach, no halt/reset).
The owner runs it outside the sandbox; unit tests use --replay and fakes.
"""

import argparse
import pathlib
import re
import sys
import threading
import time

SPEAK_LINE = re.compile(r"^(?:A0 |S |#\d+[+@]|=|!)")


def is_speak_line(line):
    """True for a Speak wire line after stripping trailing CR/LF."""
    return bool(SPEAK_LINE.match(line))


class LineFramer:
    """Split an arbitrary byte/str stream into complete lines."""

    def __init__(self):
        self._pending = ""

    def feed(self, data):
        if isinstance(data, (bytes, bytearray)):
            text = bytes(data).decode(errors="replace")
        else:
            text = str(data)
        self._pending += text
        lines = []
        while "\n" in self._pending:
            line, self._pending = self._pending.split("\n", 1)
            lines.append(line.rstrip("\r"))
        return lines

    def flush(self):
        if not self._pending:
            return []
        line = self._pending.rstrip("\r")
        self._pending = ""
        return [line]


class SpeakRelay:
    """Filter Speak lines from a target and forward '?' queries to it."""

    def __init__(self, target, out=None):
        self.target = target
        self.out = out if out is not None else sys.stdout
        self.framer = LineFramer()

    def _emit(self, line):
        self.out.write(line + "\n")
        self.out.flush()

    def handle_line(self, line):
        if is_speak_line(line):
            self._emit(line)
            return True
        return False

    def handle_bytes(self, data):
        count = 0
        for line in self.framer.feed(data):
            if self.handle_line(line):
                count += 1
        return count

    def send_query(self, line):
        text = str(line).strip()
        if not text.startswith("?"):
            return False
        self.target.write((text + "\n").encode())
        return True


class ReplayTarget:
    """Offline target used by --replay and tests; records writes."""

    def __init__(self, lines):
        self.lines = list(lines)
        self.writes = []
        self.closed = False

    def read_all(self):
        return [line.rstrip("\r\n") for line in self.lines]

    def read(self, timeout=0.0):
        time.sleep(timeout)
        return b""

    def write(self, data):
        self.writes.append(bytes(data))

    def close(self):
        self.closed = True


class RttTarget:
    """Live SEGGER RTT channel-0 reader/writer using the shared devtools helper."""

    def __init__(self, elf=None, probe_serial=None, device="Cortex-M55"):
        import pylink
        from pylink.enums import JLinkInterfaces

        tools = pathlib.Path(__file__).resolve().parent
        if str(tools) not in sys.path:
            sys.path.insert(0, str(tools))
        import devtools

        if elf is None:
            debug_elf = tools.parent / "build/gcc-debug/branchos"
            elf = debug_elf if debug_elf.exists() else devtools.default_elf()
        self.elf = pathlib.Path(elf)
        self.jlink = pylink.JLink()
        jlink = self.jlink
        serials = sorted(int(info.SerialNumber) for info in jlink.connected_emulators())
        if probe_serial is None:
            if not serials:
                raise RuntimeError("no USB J-Link probe is connected")
            if len(serials) > 1:
                raise RuntimeError(
                    f"multiple J-Link probes connected ({serials}); pass --probe-serial"
                )
            probe_serial = serials[0]
        elif int(probe_serial) not in serials:
            raise RuntimeError(f"probe {probe_serial} not connected; available: {serials}")
        jlink.open(int(probe_serial))
        jlink.set_tif(JLinkInterfaces.SWD)
        jlink.connect(device, speed=8000)
        self.cb_addr = devtools.rtt_cb_address(self.elf, jlink)
        jlink.rtt_start(block_address=self.cb_addr)
        time.sleep(0.2)
        # Drain the existing up-ring bytes once so a late attach still sees
        # the boot Speak lines, and unblock the device's write path.
        stale_bytes = bytearray()
        for _ in range(16):
            try:
                stale = jlink.rtt_read(0, num_bytes=4096)
            except Exception:
                break
            if not stale:
                break
            stale_bytes.extend(stale)
        self.initial = bytes(stale_bytes)
        self._sync()
        self._devtools = devtools

    def _sync(self):
        try:
            self._devtools.rtt_unblock_up0(self.jlink, self.cb_addr)
        except Exception:
            pass

    def read(self, timeout=0.05):
        try:
            data = self.jlink.rtt_read(0, num_bytes=4096)
        except Exception:
            data = b""
        self._sync()
        if not data:
            time.sleep(timeout)
        return bytes(data)

    def write(self, data):
        written = self.jlink.rtt_write(0, bytes(data))
        return int(written)

    def close(self):
        try:
            self.jlink.rtt_stop()
        except Exception:
            pass


def replay(path, out=None):
    """Print only the Speak lines from a saved RTT log (offline)."""
    target = ReplayTarget(
        pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines()
    )
    relay = SpeakRelay(target, out=out)
    count = 0
    for line in target.read_all():
        if relay.handle_line(line):
            count += 1
    return count


def serve(target, instream=None, out=None):
    """Relay a live target: read thread loop, stdin lines -> '?' queries."""
    instream = instream if instream is not None else sys.stdin
    relay = SpeakRelay(target, out=out)
    done = threading.Event()

    def pump_stdin():
        try:
            for line in instream:
                relay.send_query(line)
        except Exception as error:  # pragma: no cover - I/O shutdown path
            sys.stderr.write(f"arachnid_speak_bridge: stdin: {error}\n")
        finally:
            done.set()

    reader = threading.Thread(target=pump_stdin, daemon=True)
    reader.start()
    initial = getattr(target, "initial", None)
    if initial:
        relay.handle_bytes(initial)
    try:
        while not done.is_set():
            data = target.read()
            if data:
                relay.handle_bytes(data)
    except KeyboardInterrupt:
        pass
    finally:
        for line in relay.framer.flush():
            relay.handle_line(line)
        target.close()
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description="Arachnid Speak bridge")
    parser.add_argument("--elf", help="firmware ELF for RTT control-block symbol lookup")
    parser.add_argument("--probe-serial", help="J-Link probe serial (default: the only one)")
    parser.add_argument("--device", default="Cortex-M55", help="target device name")
    parser.add_argument(
        "--replay", metavar="FILE", help="print Speak lines from a saved log and exit"
    )
    args = parser.parse_args(argv)

    if args.replay:
        count = replay(args.replay)
        sys.stderr.write(f"arachnid_speak_bridge: replay {count} Speak lines\n")
        return 0

    try:
        target = RttTarget(elf=args.elf, probe_serial=args.probe_serial, device=args.device)
    except Exception as error:
        sys.stderr.write(f"arachnid_speak_bridge: {error}\n")
        return 2
    sys.stderr.write("arachnid_speak_bridge: attached over RTT (stdin '?' lines -> down channel)\n")
    sys.stderr.flush()
    return serve(target)


if __name__ == "__main__":
    raise SystemExit(main())
