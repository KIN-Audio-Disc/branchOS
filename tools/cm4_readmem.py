#!/usr/bin/env python3
"""Safe CM4 read via the on-firmware diagnostic service.

The CM4 system-request (READ_MEM/READ_REG) is performed BY THE FIRMWARE'S
BLE TASK from its running context (src/ble_mini_host.c,
ap510_ble_poll_cm4_probe) — exactly like normal HCI traffic. The host tool
only:
  1. writes a request into the g_ap510_cm4_probe mailbox (safe J-Link write),
  2. reads the [CM4RD] + data lines from RTT.

There is NO debugger halt and NO GDB call, so this cannot wedge the radio
(docs/BLE_RADIO_RECOVERY.md). This replaces the old GDB-call approach which
faulted the core (UsageFault from a halted-context legacy scheduler call).

Usage:
    tools/cm4_readmem.py --addr 0x3c1552 --size 16
    tools/cm4_readmem.py --addr 0x480103dc --size 64 --serial 1160003512
    tools/cm4_readmem.py --addr 0x3c1240 --size 32 --no-recover
"""

import argparse
import pathlib
import re
import struct
import sys
import time

import pylink

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from devtools import connect_debug, default_elf, find_jlink_library, symbol_address

AIRCR = 0xE000ED0C
SYSRESETREQ = 0x05FA0004
ELF = str(default_elf())

RE_CM4RD = re.compile(rb"\[CM4RD\] (.*)")
RE_READ_MEM_RSP = re.compile(rb"Read remote mem 0x([0-9a-fA-F]+), size (\d+), data:")


def find_probe_addr(elf):
    """g_ap510_cm4_probe resolved from the ELF symbol table."""
    return symbol_address(elf, "g_ap510_cm4_probe")


def build_readmem_frame(addr, size):
    """Build the 13-byte READ_MEM system-request frame (pure, testable).

    Wire format (docs/BLE_BRINGUP_INVESTIGATION.md section 3):
      [0]=e0 SYS_REQ, [1]=03 READ_MEM, [2..3]=09 00 (len),
      [4..7]=magic (ignored), [8..11]=addr LE, [12]=size
    """
    if size > 0x80:
        raise ValueError("READ_MEM max size is 0x80 (128) bytes")
    return struct.pack("<BBBBIIB", 0xE0, 0x03, 0x09, 0x00, 0xDEADBEEF, addr, size)


def build_readreg_frame(addr):
    """Build the 12-byte READ_REG system-request frame (pure, testable)."""
    return struct.pack("<BBBBII", 0xE0, 0x01, 0x04, 0x00, 0xDEADBEEF, addr)


def parse_readmem_reply(reply, addr):
    """Validate a READ_MEM reply and return the data payload (pure, testable).

    Reply layout: [0]=e1 SYS_RSP, [1]=03 READ_MEM, [2..3]=len LE,
    [4]=status, [5..8]=addr LE, [9]=size, [10..]=data. The length field is
    the whole frame (10-byte header + size data bytes); a short body or a
    length that disagrees with the declared size is not a reply we can trust.
    """
    if len(reply) < 10:
        return None
    if reply[0] != 0xE1 or reply[1] != 0x03:
        return None
    if reply[4] != 0:
        return None
    reply_addr = struct.unpack("<I", reply[5:9])[0]
    if reply_addr != addr:
        return None
    size = reply[9]
    if len(reply) < 10 + size:
        return None
    if struct.unpack("<H", reply[2:4])[0] != 10 + size:
        return None
    return reply[10 : 10 + size]


def read_rtt(jlink, timeout=3.0, block_address=None):
    """Read whatever RTT output is buffered; returns bytes."""
    if block_address is None:
        block_address = 0x2000186C  # legacy fallback
    jlink.rtt_start(block_address=block_address)
    time.sleep(0.2)
    chunks = []
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            data = jlink.rtt_read(0, 4096)
        except Exception:
            break
        if data:
            chunks.append(bytes(data))
        else:
            time.sleep(0.05)
    try:
        jlink.rtt_stop()
    except Exception:
        pass
    return b"".join(chunks)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--addr", type=lambda s: int(s, 0), required=True)
    parser.add_argument("--size", type=int, default=16)
    parser.add_argument("--serial", type=int, default=1160003512)
    parser.add_argument(
        "--elf", default=ELF, help="ELF of the flashed image (for symbol addresses)"
    )
    parser.add_argument("--no-recover", action="store_true")
    parser.add_argument("--raw", action="store_true", help="dump raw RTT tail too")
    args = parser.parse_args()

    if args.size > 0x80:
        parser.error("READ_MEM max size is 0x80 (128) bytes")

    probe_addr = find_probe_addr(args.elf)
    jlink = pylink.JLink(lib=pylink.library.Library(str(find_jlink_library())))
    try:
        connect_debug(jlink, args.serial)

        # Arm the request. seq must differ from the last completed value, so
        # alternate a counter the firmware clears; use monotonic-ish value.
        seq = int(time.time()) & 0xFFFFFFFF
        jlink.memory_write32(probe_addr, [seq, 0, args.addr, args.size])
        print(f"cm4_readmem: armed seq={seq} op=READ_MEM addr=0x{args.addr:x} size={args.size}")

        time.sleep(0.8)
        rtt_addr = symbol_address(args.elf, "s_rtt_cb")
        rtt = read_rtt(jlink, timeout=2.0, block_address=rtt_addr)
        text = rtt.decode(errors="replace")
        cm4rd = [ln for ln in text.splitlines() if "[CM4RD]" in ln]
        for line in cm4rd:
            print("  fw:", line.strip())

        # The driver's ipc_sys_rx_callback prints
        # "Read remote mem 0x..., size N, data:".
        data_lines = [
            ln
            for ln in text.splitlines()
            if "Read remote mem" in ln or re.match(r"^\s*[0-9a-f]{2}", ln.strip())
        ]
        if data_lines:
            print("  --- data from driver ---")
            for line in data_lines[-8:]:
                print(" ", line.strip())
        else:
            print("  (no data lines yet — the reply may need another poll; see --raw)")

        if args.raw:
            print("  --- raw RTT tail ---")
            print(text[-600:])

        if not args.no_recover:
            jlink.halt()
            jlink.memory_write32(AIRCR, [SYSRESETREQ])
            time.sleep(6)
            jlink.connect("Cortex-M55", speed=8000)
            try:
                adv = jlink.memory_read(symbol_address(args.elf, "s_advertising"), 1)[0]
                if adv == 1:
                    print("cm4_readmem: SYSRESETREQ issued; advertising after reset = YES")
                else:
                    msg = "cm4_readmem: SYSRESETREQ issued; "
                    msg += "advertising after reset = NO — power-cycle"
                    print(msg)
            except Exception:
                print("cm4_readmem: SYSRESETREQ issued; could not verify advertising")
        else:
            print("cm4_readmem: --no-recover — device left as-is")
    finally:
        if jlink.opened():
            jlink.close()


if __name__ == "__main__":
    main()
