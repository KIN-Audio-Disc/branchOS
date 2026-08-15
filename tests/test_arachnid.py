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

import arachnid  # noqa: E402
import ble_host  # noqa: E402
import ble_probe  # noqa: E402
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

    def test_parse_mini_health_decodes_struct(self):
        # g_mini_ble_health: 8 x u32 LE = evt, cmpl, err, dropped, ltk, opens,
        # drops, adv. One open connection (opens=1, drops=0), one HCI error.
        raw = struct.pack("<8I", 100, 50, 1, 3, 2, 1, 0, 1)
        state = ble_radio_health.parse_mini_health(raw)
        self.assertEqual(state["advertising"], 1)
        self.assertEqual(state["connections"], 1)
        self.assertEqual(state["hci_err"], 1)
        self.assertEqual(state["cmd_cmpl"], 50)
        self.assertEqual(state["evt_dropped"], 3)
        self.assertEqual(state["host_kind"], "miniBLE")

    def test_parse_mini_health_clamps_closed_connections(self):
        raw = struct.pack("<8I", 0, 0, 0, 0, 0, 2, 5, 0)  # 2 opens, 5 drops
        state = ble_radio_health.parse_mini_health(raw)
        self.assertEqual(state["connections"], 0)

    def test_parse_mini_health_rejects_short_struct(self):
        with self.assertRaises(ValueError):
            ble_radio_health.parse_mini_health(b"\x00" * 16)

    def test_mini_health_flows_through_verdict(self):
        # adv_belief=1 on-air missing -> the classic invisible-advertising
        # wedge, now detected against the miniBLE host state.
        raw = struct.pack("<8I", 0, 0, 0, 0, 0, 0, 0, 1)
        state = ble_radio_health.parse_mini_health(raw)
        self.assertEqual(ble_radio_health.verdict(state["advertising"], False), "WEDGED")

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


def build_frame_payload(ops=b"\x10\x20\x30"):
    """A frame body the way the device encoder builds one: ops, END_FRAME, CRC."""
    crc = ble_probe.crc16_arc(ops)
    return ops + bytes([ble_probe.KDP_OP_END_FRAME, crc & 0xFF, (crc >> 8) & 0xFF])


def chunkify(payload, seq, flags=0, per_chunk=4, version=None):
    """Split a frame payload into chunks exactly as kdp_transport does."""
    version = ble_probe.KDP_VERSION if version is None else version
    pieces = [payload[i : i + per_chunk] for i in range(0, len(payload), per_chunk)] or [b""]
    count = len(pieces)
    chunks = []
    for index, piece in enumerate(pieces):
        final = ble_probe.KDP_CHUNK_FLAG_FINAL if index == count - 1 else 0
        header = bytes([version, seq & 0xFF, index, count, flags | final, 0])
        chunks.append(header + piece)
    return chunks


def feed_frame(audit, seq, flags=0, ops=b"\x10\x20\x30", per_chunk=4, drop_index=None):
    """Push one whole frame through the audit; drop_index omits a chunk."""
    last = None
    for index, chunk in enumerate(chunkify(build_frame_payload(ops), seq, flags, per_chunk)):
        if index == drop_index:
            continue
        last = audit.feed(chunk, now=0.0)
    return last


class CrcAndSequenceTests(unittest.TestCase):
    """The two wire primitives everything else is judged against."""

    def test_crc16_arc_check_value(self):
        # The value the protocol pins (src/kdp_protocol.h). If this moves, the
        # probe is verifying frames against a different CRC than the device.
        self.assertEqual(ble_probe.crc16_arc(b"123456789"), 0xBB3D)

    def test_crc16_of_empty_is_the_init_value(self):
        self.assertEqual(ble_probe.crc16_arc(b""), 0x0000)

    def test_seq_delta_is_wrap_aware(self):
        self.assertEqual(ble_probe.seq_delta(5, 4), 1)
        self.assertEqual(ble_probe.seq_delta(4, 5), -1)
        # The wrap that froze the mirror at 246: 0 follows 255, and must read
        # as one step FORWARD, not 255 steps back.
        self.assertEqual(ble_probe.seq_delta(0, 255), 1)
        self.assertEqual(ble_probe.seq_delta(255, 0), -1)

    def test_parse_chunk_header(self):
        header, payload = ble_probe.parse_chunk_header(bytes([2, 7, 0, 1, 0x01, 0]) + b"abc")
        self.assertEqual(header["version"], 2)
        self.assertEqual(header["frame_seq"], 7)
        self.assertEqual(header["chunk_count"], 1)
        self.assertEqual(payload, b"abc")

    def test_parse_rejects_a_runt(self):
        self.assertEqual(ble_probe.parse_chunk_header(b"\x02\x00"), (None, None))


class ChunkAuditTests(unittest.TestCase):
    """The wire-integrity state machine, mirroring desktop/kdp_v2_client.c."""

    def test_clean_frame_is_counted_complete(self):
        audit = ble_probe.ChunkAudit()
        self.assertEqual(feed_frame(audit, seq=1), "frame")
        self.assertEqual(audit.frames_complete, 1)
        self.assertEqual(audit.frames_crc_mismatch, 0)
        self.assertEqual(ble_probe.packet_verdict(audit.summary()), "CLEAN")

    def test_corrupted_payload_fails_the_crc(self):
        audit = ble_probe.ChunkAudit()
        payload = bytearray(build_frame_payload())
        payload[0] ^= 0xFF  # flip a byte the CRC covers
        for chunk in chunkify(bytes(payload), seq=1):
            event = audit.feed(chunk, now=0.0)
        self.assertEqual(event, "crc")
        self.assertEqual(ble_probe.packet_verdict(audit.summary()), "CORRUPT")

    def test_a_missing_chunk_makes_the_frame_incomplete(self):
        # Drop a MIDDLE chunk: losing the last one takes the FINAL flag with it,
        # so the frame never completes at all rather than completing short.
        audit = ble_probe.ChunkAudit()
        self.assertEqual(feed_frame(audit, seq=1, per_chunk=2, drop_index=1), "incomplete")
        self.assertEqual(audit.frames_incomplete, 1)
        self.assertEqual(audit.chunk_gaps, 1)
        self.assertEqual(ble_probe.packet_verdict(audit.summary()), "LOSSY")

    def test_whole_frames_lost_are_reported_as_a_gap(self):
        audit = ble_probe.ChunkAudit()
        feed_frame(audit, seq=1)
        feed_frame(audit, seq=5)  # frames 2..4 never arrived
        self.assertEqual(audit.gaps_detected, 1)

    def test_the_stream_survives_the_seq_wrap(self):
        # The regression this whole audit exists for: a non-wrap-aware gate
        # drops everything after 255 forever, and every counter reads healthy.
        audit = ble_probe.ChunkAudit()
        for i in range(600):
            feed_frame(audit, seq=i & 0xFF)
        self.assertEqual(audit.frames_complete, 600)
        self.assertEqual(audit.stale_dropped, 0)

    def test_an_old_sequence_is_dropped_as_stale(self):
        audit = ble_probe.ChunkAudit()
        feed_frame(audit, seq=100)
        # Counted per chunk, like the client's gate: an old frame costs one
        # stale drop per chunk it still ships, which is what makes a long run
        # the signature of a real sequence disagreement.
        self.assertEqual(feed_frame(audit, seq=99), "stale")
        self.assertEqual(audit.stale_dropped, 2)
        self.assertEqual(audit.frames_complete, 1)

    def test_a_checkpoint_is_never_dropped_as_stale(self):
        # A checkpoint is absolute state and the only recovery path; discarding
        # one as "old" throws away the frame that would unstick the mirror.
        audit = ble_probe.ChunkAudit()
        feed_frame(audit, seq=200)
        event = feed_frame(audit, seq=3, flags=ble_probe.KDP_CHUNK_FLAG_CHECKPOINT)
        self.assertEqual(event, "checkpoint")
        self.assertEqual(audit.checkpoints, 1)
        self.assertEqual(audit.stale_dropped, 0)

    def test_a_long_stale_run_reads_as_a_stall(self):
        audit = ble_probe.ChunkAudit()
        feed_frame(audit, seq=200)
        for _ in range(200):
            feed_frame(audit, seq=150)
        self.assertGreaterEqual(audit.worst_stale_streak, 128)
        self.assertEqual(ble_probe.packet_verdict(audit.summary()), "STALLED")

    def test_a_foreign_protocol_version_is_malformed(self):
        audit = ble_probe.ChunkAudit()
        audit.feed(bytes([9, 0, 0, 1, 0x01, 0]) + b"xx", now=0.0)
        self.assertEqual(audit.bad_version, 1)
        self.assertEqual(ble_probe.packet_verdict(audit.summary()), "MALFORMED")

    def test_no_traffic_is_distinct_from_no_frames(self):
        self.assertEqual(ble_probe.packet_verdict(ble_probe.ChunkAudit().summary()), "NO_TRAFFIC")
        audit = ble_probe.ChunkAudit()
        audit.feed(chunkify(build_frame_payload(), seq=1)[0], now=0.0)  # first chunk only
        self.assertEqual(ble_probe.packet_verdict(audit.summary()), "NO_FRAMES")


class RateMeterTests(unittest.TestCase):
    """Throughput, and the stalls the average hides."""

    def test_rate_and_worst_gap(self):
        meter = ble_probe.RateMeter()
        for i in range(100):
            meter.mark(20, i * 0.004)  # a chunk every 4 ms
        summary = meter.summary(0.4)
        self.assertEqual(summary["notifications"], 100)
        self.assertEqual(summary["notifications_per_s"], 250.0)
        self.assertLess(summary["gap_max_ms"], 5.0)
        self.assertEqual(ble_probe.speed_verdict(summary), "AT_CEILING")

    def test_a_long_freeze_is_visible_even_at_a_healthy_average(self):
        # 400 ms of nothing inside an otherwise fast second: the average looks
        # fine and the mirror is visibly frozen. Only the gap shows it.
        meter = ble_probe.RateMeter()
        stamp = 0.0
        for _ in range(150):
            meter.mark(20, stamp)
            stamp += 0.004
        stamp += 0.4
        for _ in range(50):
            meter.mark(20, stamp)
            stamp += 0.004
        summary = meter.summary(stamp)
        self.assertGreater(summary["gap_max_ms"], 250.0)
        self.assertGreater(summary["stalled_fraction"], 0.3)
        self.assertEqual(ble_probe.speed_verdict(summary), "STALLING")

    def test_a_silent_link_is_not_a_speed_measurement(self):
        meter = ble_probe.RateMeter()
        self.assertEqual(ble_probe.speed_verdict(meter.summary(5.0)), "NO_STREAM")

    def test_an_idle_source_is_not_a_slow_link(self):
        # The live regression: 30 chunks/s against a 250/s ceiling reads as 12%
        # of capacity, but the device only had 30 frames to send and every one
        # of them arrived. Nothing was held up, so nothing is slow.
        meter = ble_probe.RateMeter()
        for i in range(180):
            meter.mark(150, i / 30.0)
        summary = meter.summary(6.0)
        packets = {"frames_complete": 173, "frames_superseded": 0, "stale_dropped": 0}
        self.assertEqual(ble_probe.speed_verdict(summary, packets), "SOURCE_LIMITED")
        # Same cadence, but now the device was dropping frames to keep up: the
        # link genuinely is the bottleneck.
        packets["gaps_detected"] = 12
        self.assertEqual(ble_probe.speed_verdict(summary, packets), "SLOW")

    def test_ordinary_30hz_pacing_is_not_counted_as_stalled(self):
        # A 33 ms inter-frame gap is the source's period, not a freeze; a
        # threshold below it would report a healthy mirror as stalling.
        meter = ble_probe.RateMeter()
        for i in range(180):
            meter.mark(150, i / 30.0)
        self.assertEqual(meter.summary(6.0)["stalled_fraction"], 0.0)


class BleHostBundleTests(unittest.TestCase):
    """The TCC escape hatch (tools/ble_host.py).

    macOS decides Bluetooth access against the responsible app bundle, and
    aborts the process outright when that bundle has no usage description —
    there is no permission to grant. These tests pin the one property that
    makes the generated bundle work at all.
    """

    def test_the_plist_carries_the_usage_description(self):
        plist = ble_host.bundle_info_plist()
        self.assertTrue(plist["NSBluetoothAlwaysUsageDescription"])
        self.assertEqual(plist["CFBundleExecutable"], ble_host.BUNDLE_EXECUTABLE)

    def test_the_launcher_execs_with_absolute_paths(self):
        script = ble_host.launcher_script("/venv/bin/python", "/repo/tools/ble_probe.py")
        # LaunchServices gives the bundle a bare environment: no PATH we chose
        # and no cwd we chose, so anything relative silently fails to start.
        self.assertIn('exec "/venv/bin/python" "/repo/tools/ble_probe.py" "$@"', script)
        self.assertTrue(script.startswith("#!/bin/sh"))

    def test_ensure_bundle_is_idempotent(self):
        with tempfile.TemporaryDirectory() as directory:
            first = ble_host.ensure_bundle("/py", "/probe.py", bundle_dir=directory)
            second = ble_host.ensure_bundle("/py", "/probe.py", bundle_dir=directory)
            self.assertTrue(first[1])  # built
            self.assertFalse(second[1])  # unchanged, so left alone
            self.assertEqual(
                ble_host.bluetooth_usage_description(first[0]), ble_host.USAGE_DESCRIPTION
            )
            self.assertTrue((first[0] / "Contents" / "MacOS" / "arachnid-ble").exists())

    def test_a_changed_interpreter_rewrites_the_bundle(self):
        with tempfile.TemporaryDirectory() as directory:
            ble_host.ensure_bundle("/py", "/probe.py", bundle_dir=directory)
            _, rebuilt = ble_host.ensure_bundle("/other", "/probe.py", bundle_dir=directory)
            self.assertTrue(rebuilt)

    def test_a_bundle_without_the_key_reads_as_none(self):
        with tempfile.TemporaryDirectory() as directory:
            app = pathlib.Path(directory) / "Bare.app" / "Contents"
            app.mkdir(parents=True)
            (app / "Info.plist").write_bytes(b"<plist><dict></dict></plist>")
            self.assertIsNone(ble_host.bluetooth_usage_description(app.parent))

    def test_events_are_parsed_and_bad_lines_surface(self):
        with tempfile.TemporaryDirectory() as directory:
            log = pathlib.Path(directory) / "run.jsonl"
            log.write_text('{"event": "scan", "found": true}\nnot json\n\n{"event": "done"}\n')
            events = ble_host.read_events(log)
            self.assertEqual(len(events), 3)
            self.assertEqual(events[1]["event"], "unparsed")
            self.assertTrue(ble_host.is_terminal_event(events[-1]))
            self.assertTrue(ble_host.find_event(events, "scan")["found"])
            self.assertIsNone(ble_host.find_event(events, "speed"))


class BleReportTests(unittest.TestCase):
    """The human-readable report arachnid prints from probe events."""

    def test_a_failed_scan_explains_itself(self):
        line = arachnid.format_ble_event(
            {"event": "scan", "found": False, "elapsed_ms": 12000.0, "hint": "quit KIN Sync"}
        )
        self.assertIn("NOT FOUND", line)
        self.assertIn("quit KIN Sync", line)

    def test_a_connect_failure_keeps_the_error(self):
        line = arachnid.format_ble_event(
            {"event": "connect", "ok": False, "elapsed_ms": 10946.0, "error": "CBError 15"}
        )
        self.assertIn("FAILED", line)
        self.assertIn("CBError 15", line)

    def test_unknown_events_stay_quiet(self):
        self.assertIsNone(arachnid.format_ble_event({"event": "heartbeat"}))


if __name__ == "__main__":
    unittest.main()
