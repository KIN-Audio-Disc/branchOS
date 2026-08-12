"""Host-side tests for the ARACHNID debug framework (tools/arachnid.py).

Hardware-free: exercises the pure logic — symbol resolution from the linker
map, READ_MEM/READ_REG frame construction, reply parsing, and the BLE radio
wedge-detection verdict — against synthetic data. Live J-Link operations are
intentionally not part of the unit suite (they need the probe and board).

Run with: make test-python
"""

import pathlib
import struct
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import ble_radio_health  # noqa: E402
import cm4_readmem  # noqa: E402
import devtools  # noqa: E402
import kdp_ble_bridge  # noqa: E402


class SymbolAddressTests(unittest.TestCase):
    def test_resolves_from_map_without_subprocess(self):
        # Prove the map path never shells out: break subprocess entirely.
        def boom(*args, **kwargs):
            raise AssertionError("subprocess called — map path should not need nm")

        original = devtools.subprocess.run
        devtools.subprocess.run = boom
        try:
            with tempfile.TemporaryDirectory() as directory:
                elf = pathlib.Path(directory) / "fw"
                elf.write_bytes(b"")  # content irrelevant; map drives resolution
                map_file = elf.with_suffix(".map")
                map_file.write_text(
                    " .bss.s_advertising\n"
                    "                0x20020909        0x1 CMakeFiles/fw.c.obj\n"
                    " .text.hciEvtProcessMsg\n"
                    "                0x0043c5b4      0x8e8 lib.a(obj.c)\n"
                )
                self.assertEqual(devtools.symbol_address(elf, "s_advertising"), 0x20020909)
                self.assertEqual(devtools.symbol_address(elf, "hciEvtProcessMsg"), 0x0043C5B4)
        finally:
            devtools.subprocess.run = original

    def test_missing_symbol_raises(self):
        with tempfile.TemporaryDirectory() as directory:
            elf = pathlib.Path(directory) / "fw"
            elf.write_bytes(b"")
            map_file = elf.with_suffix(".map")
            map_file.write_text(" .bss.s_advertising\n                0x20020909 0x1 x.c.obj\n")
            with self.assertRaises(RuntimeError):
                devtools.symbol_address(elf, "no_such_symbol")


class ReadMemFrameTests(unittest.TestCase):
    def test_builds_canonical_readmem_frame(self):
        frame = cm4_readmem.build_readmem_frame(0x003C1552, 16)
        # e0 03 09 00 | deadbeef (LE: ef be ad de) | 52 15 3c 00 | 10
        self.assertEqual(
            frame,
            bytes([0xE0, 0x03, 0x09, 0x00, 0xEF, 0xBE, 0xAD, 0xDE, 0x52, 0x15, 0x3C, 0x00, 0x10]),
        )
        self.assertEqual(len(frame), 13)

    def test_builds_readreg_frame(self):
        frame = cm4_readmem.build_readreg_frame(0x48000540)
        self.assertEqual(frame[1], 0x01)  # READ_REG opcode
        self.assertEqual(struct.unpack("<I", frame[8:12])[0], 0x48000540)
        self.assertEqual(len(frame), 12)

    def test_rejects_oversize_readmem(self):
        with self.assertRaises(ValueError):
            cm4_readmem.build_readmem_frame(0x0, 0x81)


class ReadMemReplyTests(unittest.TestCase):
    def make_reply(self, addr, size, data):
        reply = bytearray([0xE1, 0x03])  # SYS_RSP + READ_MEM
        reply += struct.pack("<H", 0x86)  # len 134 (fixed)
        reply += b"\x00"  # status ok
        reply += struct.pack("<I", addr)
        reply += bytes([size])
        reply += data
        return bytes(reply)

    def test_parses_valid_reply(self):
        payload = bytes(range(16))
        reply = self.make_reply(0x003C1552, 16, payload)
        parsed = cm4_readmem.parse_readmem_reply(reply, 0x003C1552)
        self.assertEqual(parsed, payload)

    def test_rejects_status_error(self):
        reply = bytearray([0xE1, 0x03, 0x86, 0x00, 0x01])  # status 1 = error
        reply += b"\x00" * 16
        self.assertIsNone(cm4_readmem.parse_readmem_reply(bytes(reply), 0x0))

    def test_rejects_address_mismatch(self):
        reply = self.make_reply(0xAAAA, 4, b"\x01\x02\x03\x04")
        self.assertIsNone(cm4_readmem.parse_readmem_reply(reply, 0xBBBB))

    def test_rejects_wrong_type(self):
        reply = self.make_reply(0x0, 4, b"\x00\x00\x00\x00")
        reply = bytes([0xE0]) + reply[1:]  # wrong type byte
        self.assertIsNone(cm4_readmem.parse_readmem_reply(reply, 0x0))


class WedgeVerdictTests(unittest.TestCase):
    def test_healthy_when_host_and_air_agree(self):
        self.assertEqual(ble_radio_health.verdict(1, True), "HEALTHY")

    def test_wedged_when_host_says_but_no_air(self):
        self.assertEqual(ble_radio_health.verdict(1, False), "WEDGED")

    def test_conn_drop_when_on_air_but_connection_fails(self):
        self.assertEqual(ble_radio_health.verdict(1, True, False), "CONN_DROP")

    def test_healthy_when_connectable(self):
        self.assertEqual(ble_radio_health.verdict(1, True, True), "HEALTHY")

    def test_not_advertising_when_host_off(self):
        self.assertEqual(ble_radio_health.verdict(0, False), "NOT_ADVERTISING")
        self.assertEqual(ble_radio_health.verdict(0, True), "NOT_ADVERTISING")

    def test_half_open_when_invisible_with_a_connection_still_open(self):
        # The observed wedge: s_connections=1, s_advertising=1, nothing on air,
        # DM_CONN_CLOSE_IND never fired. Distinct from a plain silent radio
        # because the device-side stale watchdog recovers it on its own.
        self.assertEqual(ble_radio_health.verdict(1, False, None, 1), "HALF_OPEN")

    def test_half_open_outranks_not_advertising(self):
        # Advertising is legitimately off while connected, so the connection
        # count is what makes an invisible device diagnosable here.
        self.assertEqual(ble_radio_health.verdict(0, False, None, 1), "HALF_OPEN")

    def test_connection_open_and_on_air_is_not_half_open(self):
        # A second client can connect while the device still advertises; that
        # is a healthy multi-connection session, not a wedge.
        self.assertEqual(ble_radio_health.verdict(1, True, True, 1), "HEALTHY")

    def test_zero_connections_keeps_the_old_verdicts(self):
        self.assertEqual(ble_radio_health.verdict(1, False, None, 0), "WEDGED")
        self.assertEqual(ble_radio_health.verdict(1, True, None, 0), "HEALTHY")


class BridgeProtocolTests(unittest.TestCase):
    """The KIN Sync live-mirror wire protocol (tools/kdp_ble_bridge.py)."""

    def test_kdp_chunk_message(self):
        chunk = bytes([0x01, 0x02, 0x03, 0x00, 0xAA, 0xBB])
        msg = kdp_ble_bridge.encode_msg(kdp_ble_bridge.MSG_KDP, chunk)
        self.assertEqual(msg[0], ord("K"))
        self.assertEqual(msg[1:], chunk)

    def test_diag_message(self):
        msg = kdp_ble_bridge.encode_msg(kdp_ble_bridge.MSG_DIAG, b"STATE connected mtu=247")
        self.assertEqual(msg[0], ord("D"))
        self.assertEqual(msg[1:], b"STATE connected mtu=247")

    def test_decode_roundtrip(self):
        chunk = bytes([0x00, 0x01, 0x01, 0x01, 0x10, 0x20])
        msg = kdp_ble_bridge.encode_msg(kdp_ble_bridge.MSG_KDP, chunk)
        msg_type, payload, consumed = kdp_ble_bridge.decode_msg(msg)
        self.assertEqual(msg_type, kdp_ble_bridge.MSG_KDP)
        self.assertEqual(payload, chunk)
        self.assertEqual(consumed, len(msg))

    def test_decode_empty(self):
        self.assertEqual(kdp_ble_bridge.decode_msg(b""), (None, None, 0))


if __name__ == "__main__":
    unittest.main()
