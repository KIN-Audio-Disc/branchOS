"""Host-side tests for the ARACHNID debug framework (tools/arachnid.py).

Hardware-free: exercises the pure logic — symbol resolution from the linker
map, READ_MEM/READ_REG frame construction, reply parsing, and the BLE radio
wedge-detection verdict — against synthetic data. Live J-Link operations are
intentionally not part of the unit suite (they need the probe and board).

Run with: make test-python
"""

import builtins
import contextlib
import io
import os
import pathlib
import re
import struct
import subprocess
import sys
import tempfile
import types
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import arachnid  # noqa: E402
import ble_gatt_test  # noqa: E402
import ble_host  # noqa: E402
import ble_ids  # noqa: E402
import ble_probe  # noqa: E402
import ble_radio_health  # noqa: E402
import catalog_format  # noqa: E402
import cdc_protocol  # noqa: E402
import check_generated  # noqa: E402
import cm4_readmem  # noqa: E402
import devtools  # noqa: E402
import kdp_ble_bridge  # noqa: E402
import kdp_table  # noqa: E402
import kdp_v2_fixtures  # noqa: E402
import kin_sync  # noqa: E402
import run_jlink  # noqa: E402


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

    def test_parse_mini_health_decodes_recovery_counters(self):
        # Full 13 x u32: the 8 original counters plus unusable_conn_drops,
        # controller_resets, conn_stale_resets, hci_wedges, conn_drop_streak.
        raw = struct.pack("<13I", 100, 50, 0, 0, 0, 4, 4, 1, 3, 2, 1, 5, 1)
        state = ble_radio_health.parse_mini_health(raw)
        # conn_drops is the "closed before becoming usable" count, matching the
        # Cordio s_conn_drops semantics -- not the raw disconnect total.
        self.assertEqual(state["conn_drops"], 3)
        self.assertEqual(state["disconnects"], 4)
        self.assertEqual(state["conn_resets"], 2)
        self.assertEqual(state["stale_resets"], 1)
        self.assertEqual(state["hci_wedges"], 5)
        self.assertEqual(state["conn_streak"], 1)
        self.assertEqual(state["host_kind"], "miniBLE")

    def test_parse_mini_health_tolerates_pre_recovery_image(self):
        # A 32-byte image from before the recovery counters were appended:
        # the tool must still run, reporting the new counters as 0 rather
        # than raising or misreading adjacent memory.
        raw = struct.pack("<8I", 10, 5, 0, 0, 0, 2, 1, 1)
        state = ble_radio_health.parse_mini_health(raw)
        self.assertEqual(state["conn_resets"], 0)
        self.assertEqual(state["stale_resets"], 0)
        self.assertEqual(state["hci_wedges"], 0)
        self.assertEqual(state["conn_streak"], 0)
        self.assertEqual(state["connections"], 1)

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

    def test_the_launcher_execs_whatever_it_is_given(self):
        script = ble_host.launcher_script()
        self.assertIn('exec "$@"', script)
        self.assertTrue(script.startswith("#!/bin/sh"))

    def test_ensure_bundle_is_idempotent(self):
        with tempfile.TemporaryDirectory() as directory:
            first = ble_host.ensure_bundle(bundle_dir=directory)
            second = ble_host.ensure_bundle(bundle_dir=directory)
            self.assertTrue(first[1])  # built
            self.assertFalse(second[1])  # unchanged, so left alone
            self.assertEqual(
                ble_host.bluetooth_usage_description(first[0]), ble_host.USAGE_DESCRIPTION
            )
            self.assertTrue((first[0] / "Contents" / "MacOS" / "arachnid-ble").exists())

    def test_the_bundle_does_not_change_between_tools(self):
        """The TCC grant is the thing being protected here.

        macOS identifies an unsigned bundle by its code, so if running the GATT
        test rewrote the executable that ble_probe had established permission
        with, alternating the two would re-prompt the user for Bluetooth every
        single time. The command now travels as launch arguments precisely so
        this stays a no-op.
        """
        with tempfile.TemporaryDirectory() as directory:
            app, _ = ble_host.ensure_bundle(bundle_dir=directory)
            before = (app / "Contents" / "MacOS" / "arachnid-ble").read_bytes()
            _, rebuilt = ble_host.ensure_bundle(bundle_dir=directory)
            self.assertFalse(rebuilt)
            self.assertEqual((app / "Contents" / "MacOS" / "arachnid-ble").read_bytes(), before)

    def test_uv_command_is_fully_absolute(self):
        """Nothing in this command may depend on the environment or the cwd.

        The bundle is started by LaunchServices with neither: no HOME for uv to
        find its managed interpreters under, and cwd=/ so there is no ./.venv to
        fall back on. Unpinned, uv concludes the machine has no Python and
        starts downloading one from GitHub — the bundle then emits nothing for
        ~93 s until that request times out, which reads exactly like a hang.
        """
        command = ble_host.uv_command("/repo/tools/ble_gatt_test.py", "bleak==3.0.2")
        self.assertEqual(command[0], "/usr/bin/env")
        self.assertTrue(command[1].startswith("UV_CACHE_DIR="))
        self.assertIn("--python", command)
        self.assertTrue(pathlib.Path(command[command.index("--python") + 1]).is_absolute())
        self.assertIn("bleak==3.0.2", command)
        self.assertEqual(command[-1], "/repo/tools/ble_gatt_test.py")

    def test_run_via_bundle_rejects_an_underspecified_call(self):
        with self.assertRaises(ValueError):
            ble_host.run_via_bundle(["--mode", "scan"])

    def test_a_bundle_without_the_key_reads_as_none(self):
        with tempfile.TemporaryDirectory() as directory:
            app = pathlib.Path(directory) / "Bare.app" / "Contents"
            app.mkdir(parents=True)
            (app / "Info.plist").write_bytes(b"<plist><dict></dict></plist>")
            self.assertIsNone(ble_host.bluetooth_usage_description(app.parent))

    def test_gatt_stages_survive_the_round_trip_through_the_log(self):
        """What the bundle prints must equal what a direct run prints.

        The bundle has no stdout, so a bundled run is only readable because
        arachnid replays the events. If the emitted record and the replay drift
        apart, the HIL gate quietly starts reporting something other than what
        the test actually did.
        """
        with tempfile.TemporaryDirectory() as directory:
            log = pathlib.Path(directory) / "run.jsonl"
            report = ble_gatt_test.Reporter(ble_host.Emitter(log))

            printed = []
            original = builtins.print
            builtins.print = lambda *a, **k: printed.append(" ".join(str(x) for x in a))
            try:
                report.stage("scan", "found AA:BB", address="AA:BB")
                report.stage("connect", "mtu=247", mtu=247)
                report.summary("BLE GATT test: PASS device=KIN Media mtu=247")
            finally:
                builtins.print = original

            replayed = [
                line
                for event in ble_host.read_events(log)
                if (line := arachnid.format_gatt_event(event)) is not None
            ]
            self.assertEqual(replayed, printed)
            self.assertEqual(replayed[0], "stage=scan: PASS found AA:BB")

    def test_a_gatt_failure_still_terminates_the_tail(self):
        """A failing run must emit `done`, or run_via_bundle waits out its whole
        timeout and reports a hang instead of the error it was handed."""

        async def explode(*_args, **_kwargs):
            raise RuntimeError("stage=scan: did not discover 'KIN Media'")

        with tempfile.TemporaryDirectory() as directory:
            log = pathlib.Path(directory) / "run.jsonl"
            original = ble_gatt_test.exercise
            ble_gatt_test.exercise = explode
            try:
                with contextlib.redirect_stderr(io.StringIO()):
                    code = ble_gatt_test.main(["--jsonl", str(log)])
            finally:
                ble_gatt_test.exercise = original

            events = ble_host.read_events(log)
            self.assertEqual(code, 1)
            self.assertTrue(ble_host.is_terminal_event(events[-1]))
            self.assertEqual(events[-1]["rc"], 1)
            self.assertIn("did not discover", ble_host.find_event(events, "error")["message"])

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


class ProbeSelectionTests(unittest.TestCase):
    """Unique-probe auto-detection with explicit ambiguity/absence errors.

    arachnid dropped its hardcoded probe serial; selection now goes through
    devtools.select_probe (the same logic rtt_log uses) — the unique probe is
    auto-detected, zero/multiple probes fail with the available serials.
    """

    class _Emu:
        def __init__(self, serial):
            self.SerialNumber = serial

    def _fake(self, *serials):
        return types.SimpleNamespace(connected_emulators=lambda: [self._Emu(s) for s in serials])

    def test_unique_probe_is_selected(self):
        self.assertEqual(devtools.select_probe(self._fake(12345), None), 12345)

    def test_zero_probes_raise_listing_none(self):
        with self.assertRaisesRegex(RuntimeError, "no USB J-Link probe"):
            devtools.select_probe(self._fake(), None)

    def test_multiple_probes_raise_listing_serials(self):
        with self.assertRaisesRegex(RuntimeError, "111.*222"):
            devtools.select_probe(self._fake(111, 222), None)

    def test_explicit_serial_override_wins(self):
        self.assertEqual(devtools.select_probe(self._fake(111, 222), 222), 222)

    def test_missing_explicit_serial_lists_available(self):
        with self.assertRaisesRegex(RuntimeError, "999.*available.*111"):
            devtools.select_probe(self._fake(111), 999)


class CaptureEventClassificationTests(unittest.TestCase):
    """NDJSON kind inference for `arachnid capture --json`."""

    def test_heartbeat_line(self):
        line = "[INFO] frame 42: tick 123456 ms, kdp drop 0 / complete 5 / ..."
        self.assertEqual(arachnid.classify_capture_line(line), "heartbeat")

    def test_cm4rd_probe_line(self):
        line = "[CM4RD] seq=7 READ_MEM addr=0x20000000 size=16"
        self.assertEqual(arachnid.classify_capture_line(line), "[CM4RD]")

    def test_rtt_console_line(self):
        self.assertEqual(arachnid.classify_capture_line("[RTT-CONSOLE] help"), "[RTT-CONSOLE]")

    def test_everything_else_is_log(self):
        self.assertEqual(arachnid.classify_capture_line("boot: hello world"), "log")


class TickRebootDetectionTests(unittest.TestCase):
    """Capture's reboot events: tick regression beyond the reset margin.

    Mirrors rtt_log's --reboots semantics (kept inline there; no importable
    function exists, so capture replays the exact state machine).
    """

    def test_reboot_when_tick_regresses_beyond_margin(self):
        detector = arachnid.TickRebootDetector(reset_margin_ms=3000)
        self.assertIsNone(detector.feed("[INFO] frame 1: tick 1000 ms, ..."))
        self.assertIsNone(detector.feed("[INFO] frame 2: tick 5000 ms, ..."))
        self.assertEqual(detector.feed("[INFO] frame 3: tick 100 ms, ..."), (5000, 100))

    def test_normal_progression_is_not_a_reboot(self):
        detector = arachnid.TickRebootDetector(reset_margin_ms=3000)
        detector.feed("tick 1000 ms")
        detector.feed("tick 2000 ms")
        self.assertIsNone(detector.feed("tick 3000 ms"))

    def test_regression_within_margin_is_not_a_reboot(self):
        detector = arachnid.TickRebootDetector(reset_margin_ms=3000)
        detector.feed("tick 5000 ms")
        detector.feed("tick 4800 ms")  # 200 ms back: a wrap/resync, not a reset
        self.assertIsNone(detector.feed("tick 4600 ms"))

    def test_single_tick_cannot_prove_a_reboot(self):
        detector = arachnid.TickRebootDetector(reset_margin_ms=3000)
        self.assertIsNone(detector.feed("tick 100 ms"))

    def test_non_tick_lines_are_ignored(self):
        detector = arachnid.TickRebootDetector()
        self.assertIsNone(detector.feed("boot complete"))
        self.assertIsNone(detector.feed("[CM4RD] seq=1 READ_MEM addr=0x0 size=4"))


class BleImageGuardTests(unittest.TestCase):
    """Safe-SWD guard: halt-y commands refused on the BLE image."""

    def test_ble_build_path_is_detected(self):
        self.assertTrue(arachnid.is_ble_image("/repo/build/gcc-release-ble/ap510dl_template"))
        self.assertTrue(arachnid.is_ble_image("/repo/build-ble/ap510dl_template"))
        # Per-host build trees (BLE_BUILD_DIR is suffixed with BLE_HOST).
        self.assertTrue(
            arachnid.is_ble_image("/repo/build/gcc-release-ble-miniBLE/ap510dl_template")
        )
        self.assertTrue(arachnid.is_ble_image("/repo/build/gcc-release-ble/ap510dl_template"))

    def test_creative_path_is_not_ble(self):
        self.assertFalse(arachnid.is_ble_image("/repo/build/gcc-release/ap510dl_template"))

    def test_minible_symbol_flags_an_unknown_path(self):
        with tempfile.TemporaryDirectory() as directory:
            elf = pathlib.Path(directory) / "fw"
            elf.write_bytes(b"")
            elf.with_suffix(".map").write_text(
                " .bss.g_mini_ble_health\n"
                "                0x20030000        0x20 CMakeFiles/fw.c.obj\n"
            )
            self.assertTrue(arachnid.is_ble_image(elf))

    def test_creative_symbols_are_not_ble(self):
        with tempfile.TemporaryDirectory() as directory:
            elf = pathlib.Path(directory) / "fw"
            elf.write_bytes(b"")
            elf.with_suffix(".map").write_text(
                " .bss.s_advertising\n                0x20020909 0x1 x.c.obj\n"
            )
            self.assertFalse(arachnid.is_ble_image(elf))

    def test_missing_elf_is_not_ble(self):
        self.assertFalse(arachnid.is_ble_image("/nonexistent/fw"))

    def test_refuses_halt_on_ble_without_flags(self):
        refused, reason = arachnid.guard_decision("halt", None, "/x/build-ble/fw", False, False)
        self.assertTrue(refused)
        self.assertIn("health", reason)
        self.assertIn("ARACHNID-HEALTH: OK", reason)

    def test_force_overrides_the_guard(self):
        refused, _ = arachnid.guard_decision("halt", None, "/x/build-ble/fw", True, False)
        self.assertFalse(refused)

    def test_health_checked_overrides_the_guard(self):
        refused, _ = arachnid.guard_decision("halt", None, "/x/build-ble/fw", False, True)
        self.assertFalse(refused)

    def test_step_and_vcatch_are_guarded(self):
        self.assertTrue(arachnid.guard_decision("step", None, "/x/build-ble/fw", False, False)[0])
        self.assertTrue(arachnid.guard_decision("vcatch", None, "/x/build-ble/fw", False, False)[0])

    def test_bp_set_actions_guarded_but_bookkeeping_is_not(self):
        for action in ("set", "soft", "cond"):
            self.assertTrue(
                arachnid.guard_decision("bp", action, "/x/build-ble/fw", False, False)[0],
                f"bp {action} should be guarded",
            )
        for action in ("list", "clear", "clearall"):
            self.assertFalse(
                arachnid.guard_decision("bp", action, "/x/build-ble/fw", False, False)[0]
            )

    def test_wp_set_guarded_but_list_is_not(self):
        self.assertTrue(arachnid.guard_decision("wp", "set", "/x/build-ble/fw", False, False)[0])
        self.assertFalse(arachnid.guard_decision("wp", "list", "/x/build-ble/fw", False, False)[0])

    def test_creative_image_passes_through(self):
        for cmd, action in (
            ("halt", None),
            ("step", None),
            ("vcatch", None),
            ("bp", "set"),
            ("wp", "set"),
        ):
            self.assertFalse(
                arachnid.guard_decision(
                    cmd, action, "/repo/build/gcc-release/ap510dl_template", False, False
                )[0]
            )


class HealthVerdictLineTests(unittest.TestCase):
    """The machine-readable OK/FAIL line `arachnid health` feeds back."""

    def test_healthy_prints_ok(self):
        output = "[12:00:01] HEALTHY (KIN Media, rssi=-45) | host=miniBLE host_adv=1 ...\n"
        self.assertEqual(arachnid.health_verdict_line(output), "ARACHNID-HEALTH: OK")

    def test_wedged_prints_fail(self):
        output = "[12:00:01] WEDGED | host=miniBLE host_adv=1 ...\n"
        self.assertEqual(arachnid.health_verdict_line(output), "ARACHNID-HEALTH: FAIL")

    def test_other_verdicts_print_fail(self):
        for verdict in ("CONN_DROP", "HALF_OPEN", "NOT_ADVERTISING"):
            self.assertEqual(
                arachnid.health_verdict_line(f"[12:00:01] {verdict} | host=...\n"),
                "ARACHNID-HEALTH: FAIL",
            )

    def test_no_output_prints_fail(self):
        self.assertEqual(arachnid.health_verdict_line(""), "ARACHNID-HEALTH: FAIL")


class GdbserverLockTests(unittest.TestCase):
    """run_jlink.py gdbserver lifecycle: /tmp lockfile, stale-lock port
    auto-increment, clear second-client error (no probe involved)."""

    def test_no_lock_uses_default_port(self):
        port, message, code = run_jlink.choose_gdb_port(None, None)
        self.assertEqual(port, 2331)
        self.assertIsNone(message)
        self.assertIsNone(code)

    def test_explicit_port_wins(self):
        port, _, _ = run_jlink.choose_gdb_port(None, 2400)
        self.assertEqual(port, 2400)

    def test_live_lock_fails_the_second_client(self):
        port, message, code = run_jlink.choose_gdb_port((1234, 2331), None, alive=lambda pid: True)
        self.assertEqual(port, 2331)
        self.assertEqual(code, 1)
        self.assertIn("already running on port 2331 (pid 1234)", message)
        self.assertIn("pkill -f JLinkGDBServer", message)

    def test_stale_lock_auto_increments_past_the_dead_port(self):
        port, message, code = run_jlink.choose_gdb_port((9999, 2331), None, alive=lambda pid: False)
        self.assertEqual(port, 2332)
        self.assertIsNone(message)
        self.assertIsNone(code)

    def test_stale_lock_on_another_port_keeps_the_requested_port(self):
        port, _, _ = run_jlink.choose_gdb_port((9999, 2340), 2331, alive=lambda pid: False)
        self.assertEqual(port, 2331)

    def test_lockfile_roundtrip(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "kin-gdbserver.lock"
            run_jlink.write_gdb_lock(4242, 2332, path=path)
            self.assertEqual(run_jlink.read_gdb_lock(path=path), (4242, 2332))

    def test_corrupt_lockfile_reads_as_none(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "kin-gdbserver.lock"
            path.write_text("not json")
            self.assertIsNone(run_jlink.read_gdb_lock(path=path))

    def test_extract_port_handles_both_spellings(self):
        self.assertEqual(run_jlink.extract_port(["-device", "Cortex-M55", "-port", "2331"]), 2331)
        self.assertEqual(run_jlink.extract_port(["-port2331"]), 2331)
        self.assertIsNone(run_jlink.extract_port(["-device", "Cortex-M55"]))

    def test_set_port_replaces_and_appends(self):
        self.assertEqual(
            run_jlink.set_port(["-device", "Cortex-M55", "-if", "SWD", "-port", "2331"], 2332),
            ["-device", "Cortex-M55", "-if", "SWD", "-port", "2332"],
        )
        self.assertEqual(
            run_jlink.set_port(["-device", "Cortex-M55"], 2332),
            ["-device", "Cortex-M55", "-port", "2332"],
        )

    def test_pid_alive(self):
        self.assertTrue(run_jlink.pid_alive(os.getpid()))
        self.assertFalse(run_jlink.pid_alive(2**31 - 1))  # impossibly large PID


class KdpTableGeneratorTests(unittest.TestCase):
    """Single-source wire tables (the pinned op table, tools/kdp_table.py).

    The KDP v2 opcode/length table has ONE definition and it is not in this
    repository: it is the vendored kin-engines `gyrfalcon/ops/ops.json` at the
    commit third_party/PINS.json records. src/kdp_protocol_table.inc, the guest
    ABI header and both conformance vectors are DERIVED from that pin by
    tools/check_generated.py; tools/kdp_table.py keeps only the legacy alias
    surface (desktop KDP_V2_* names, the iOS enum, the fixture encoder) and may
    not contradict the pin. The KINCAT catalog layout still has one definition
    (tools/catalog_format.py). Regeneration must be a fixed point (idempotent)
    and every generated artifact must carry the GENERATED marker, so a hand-edit
    anywhere is caught by the dry-runs below or by the byte-for-byte fixture
    regeneration.
    """

    GENERATED_FILES = (
        "src/kdp_protocol_table.inc",
        "src/kdp_protocol.h",
        "desktop/kdp_v2_decoder.h",
        "ios/KDPKit/Sources/KDPKit/KDPProtocol.swift",
        "src/kin_catalog_format.h",
    )

    @staticmethod
    def _run_generator(*args):
        return subprocess.run(
            [sys.executable, "tools/gen_kdp_tables.py", *args],
            cwd=ROOT,
            capture_output=True,
            text=True,
        )

    def test_regeneration_is_idempotent(self):
        # A fresh checkout must regenerate to a zero diff: --dry-run exits 0
        # only when every generated artifact already matches the table. A
        # hand-edit of any generated file makes this fail (drift tooth).
        result = self._run_generator("--dry-run")
        self.assertEqual(result.returncode, 0, msg=result.stdout + result.stderr)
        self.assertNotIn("would regenerate", result.stdout)

    def test_every_generated_artifact_carries_the_marker(self):
        for rel in self.GENERATED_FILES:
            text = (ROOT / rel).read_text(encoding="utf-8")
            self.assertIn("GENERATED from tools/", text, msg=rel)

    def test_c_enum_matches_the_pinned_table(self):
        # Every op the PIN carries must be in the C table at the pinned value,
        # and this repository's two historical spellings must alias the pinned
        # name rather than restate the number (a restated value is how the two
        # tables drifted apart in the first place).
        text = (ROOT / "src" / "kdp_protocol_table.inc").read_text(encoding="utf-8")
        pinned = check_generated.rows()
        self.assertTrue(pinned)
        for row in pinned:
            self.assertIn(f"KDP_OP_{row.name.upper()} = 0x{row.opcode:02X}", text, msg=row.name)
        self.assertIn(f"KDP_OP_EXTENSION_FIRST = 0x{check_generated.EXTENSION_FIRST:02X}", text)
        for legacy, pinned_name in check_generated.LEGACY_NAMES.items():
            self.assertIn(f"#define KDP_OP_{legacy} KDP_OP_{pinned_name}", text, msg=legacy)

    def test_generated_copies_match_the_pin(self):
        # The wire table, the guest ABI header and both conformance vectors are
        # re-derived from the pin and compared: a hand-edit of any of them, or a
        # re-pin whose copies were not re-derived, fails here by name.
        result = subprocess.run(
            [sys.executable, "tools/check_generated.py"],
            cwd=ROOT,
            capture_output=True,
            text=True,
        )
        self.assertEqual(result.returncode, 0, msg=result.stdout + result.stderr)
        self.assertIn("match the pin", result.stdout)

    def test_fixture_tree_regenerates_to_zero_diff(self):
        # The fixture encoder imports the same table the C/Swift sides are
        # generated from, so re-running it must reproduce the committed
        # fixture tree byte-for-byte (idempotency + drift tooth together).
        def snapshot():
            tree = {}
            for path in sorted((ROOT / "tests" / "fixtures" / "kdp_v2").rglob("*")):
                if path.is_file():
                    tree[str(path.relative_to(ROOT))] = path.read_bytes()
            return tree

        before = snapshot()
        try:
            self.assertEqual(kdp_v2_fixtures.main(), 0)
        finally:
            after = snapshot()
        self.assertEqual(after, before)

    def test_payload_length_matches_the_fixture_walk(self):
        # kdp_v2_fixtures.kdp_v2_op_length() delegates to
        # kdp_table.payload_length(); a hand-edit of the wrapper signature or
        # return contract shows up here as a mismatch at every probe.
        payload = bytes(range(40))
        for opcode, start in [(kdp_table.OP_TEXT, 1), (kdp_table.OP_RES_CHUNK, 0)]:
            fixed, ok = kdp_v2_fixtures.kdp_v2_op_length(opcode, payload, start, len(payload))
            self.assertTrue(ok)
            self.assertEqual((fixed, ok), kdp_table.payload_length(opcode, payload[start:]))
        unknown, ok = kdp_v2_fixtures.kdp_v2_op_length(0x20, payload, 0, len(payload))
        self.assertFalse(ok)
        self.assertEqual((unknown, ok), kdp_table.payload_length(0x20, payload))


class BleIdsGeneratorTests(unittest.TestCase):
    """BLE device identity single source (tools/ble_ids.py).

    The advertised device names and the KDP / Device Information UUIDs have
    one definition (tools/ble_ids.py); the C header (src/ble_ids.h) and the
    Swift client constants (KDPDeviceIdentity.swift) are generated from it
    and the host tools import it directly (docs/AUDIT_ARCH_DRAFT.md findings
    F-06/F-07). The byte order is the load-bearing contract: the 16-byte
    arrays are the little-endian wire reverse of the canonical strings, and
    a byte-order bug here is exactly what made KINView invisible. These tests
    pin the string<->byte-array equivalence for every UUID, the name-set
    equality across header/python, and the idempotency of regeneration.
    """

    GENERATED_FILES = (
        "src/ble_ids.h",
        "ios/KDPKit/Sources/KDPKit/KDPDeviceIdentity.swift",
    )

    @staticmethod
    def _run_generator(*args):
        return subprocess.run(
            [sys.executable, "tools/gen_ble_ids.py", *args],
            cwd=ROOT,
            capture_output=True,
            text=True,
        )

    def test_regeneration_is_idempotent(self):
        # A fresh checkout must regenerate to a zero diff: --dry-run exits 0
        # only when every generated artifact already matches the table.
        result = self._run_generator("--dry-run")
        self.assertEqual(result.returncode, 0, msg=result.stdout + result.stderr)
        self.assertNotIn("would regenerate", result.stdout)

    def test_every_generated_artifact_carries_the_marker(self):
        for rel in self.GENERATED_FILES:
            text = (ROOT / rel).read_text(encoding="utf-8")
            self.assertIn("GENERATED from tools/ble_ids.py", text, msg=rel)

    def test_uuid_string_matches_le_byte_array(self):
        # The 16-byte arrays the firmware advertises are the byte-reverse of
        # the canonical hex string (BT Core Spec Vol 3 Part C §11.1). Pin the
        # derivation and the emitted C/Swift copies against it for every row.
        for name, canonical, _prose in ble_ids.UUID_TABLE:
            expected = bytes.fromhex(canonical.replace("-", ""))[::-1]
            self.assertEqual(len(expected), 16, msg=name)
            self.assertEqual(ble_ids.uuid_bytes_le(canonical), expected, msg=name)
            self.assertEqual(ble_ids.uuid_hex(canonical), canonical.replace("-", ""), msg=name)

            header = (ROOT / "src" / "ble_ids.h").read_text(encoding="utf-8")
            self.assertIn(f'AP510_BLE_UUID_STR_{name} "{canonical}"', header, msg=name)
            self.assertIn(
                f'AP510_BLE_UUID_HEX_{name} "{ble_ids.uuid_hex(canonical)}"', header, msg=name
            )
            c_bytes = ", ".join(f"0x{b:02X}" for b in expected)
            self.assertIn(f"{{{c_bytes}}}", header, msg=name)

            swift = (
                ROOT / "ios" / "KDPKit" / "Sources" / "KDPKit" / "KDPDeviceIdentity.swift"
            ).read_text(encoding="utf-8")
            self.assertIn(f'UUIDString = "{canonical}"', swift, msg=name)
            self.assertIn(f"UUIDBytes: [UInt8] = [{c_bytes}]", swift, msg=name)

    def test_kdp_service_adv_bytes_are_frozen(self):
        # The P0 advertising data carries the KDP service UUID in this exact
        # little-endian order — the bytes ports/miniBLE/miniBLE.c has always
        # advertised and ns_ble_char2uuid() produces on the Cordio side. A
        # byte-order change here would be a wire change, which is forbidden.
        self.assertEqual(
            ble_ids.uuid_bytes_le(ble_ids.KDP_SERVICE_UUID),
            bytes(
                (
                    0x14,
                    0x12,
                    0x8A,
                    0x76,
                    0x04,
                    0xD1,
                    0x6C,
                    0x4F,
                    0x7E,
                    0x53,
                    0x00,
                    0x00,
                    0x00,
                    0x00,
                    0xB1,
                    0x19,
                )
            ),
        )

    def test_name_set_equality_across_header_and_python(self):
        header = (ROOT / "src" / "ble_ids.h").read_text(encoding="utf-8")
        swift = (
            ROOT / "ios" / "KDPKit" / "Sources" / "KDPKit" / "KDPDeviceIdentity.swift"
        ).read_text(encoding="utf-8")
        self.assertEqual(set(ble_ids.DEVICE_NAMES), {ble_ids.DEVICE_NAME, ble_ids.DEVICE_NAME_ALT})
        for name in ble_ids.DEVICE_NAMES:
            self.assertIn(f'"{name}"', header, msg=name)
            self.assertIn(f'"{name}"', swift, msg=name)
        # No stray name literal in the header's device-name defines.
        defines = re.findall(r'#define AP510_BLE_DEVICE_NAME(?:_ALT)? "([^"]+)"', header)
        self.assertEqual(set(defines), set(ble_ids.DEVICE_NAMES))

    def test_tools_alias_the_single_source(self):
        # Every host tool reads the names/UUIDs from tools/ble_ids.py; a tool
        # that drifted back to its own literal breaks here.
        self.assertEqual(ble_gatt_test.DEVICE_NAME, ble_ids.DEVICE_NAME)
        self.assertEqual(ble_gatt_test.SERVICE_UUID, ble_ids.KDP_SERVICE_UUID)
        self.assertEqual(ble_gatt_test.STATUS_UUID, ble_ids.STATUS_UUID)
        self.assertEqual(ble_gatt_test.COMMAND_UUID, ble_ids.COMMAND_UUID)
        self.assertEqual(ble_gatt_test.KDP_UUID, ble_ids.KDP_UUID)
        self.assertEqual(ble_gatt_test.DIS_SERVICE_UUID, ble_ids.DIS_SERVICE_UUID)
        self.assertEqual(ble_probe.DEVICE_NAMES, ble_ids.DEVICE_NAMES)
        self.assertEqual(ble_probe.KDP_UUID, ble_ids.KDP_UUID)
        self.assertEqual(ble_probe.UPLINK_UUID, ble_ids.UPLINK_UUID)
        self.assertEqual(ble_radio_health.DEVICE_NAMES, ble_ids.DEVICE_NAMES)
        self.assertEqual(ble_radio_health.SERVICE_UUID, ble_ids.KDP_SERVICE_UUID)
        self.assertEqual(kdp_ble_bridge.DEVICE_NAMES, ble_ids.DEVICE_NAMES)
        self.assertEqual(kdp_ble_bridge.UPLINK_UUID, ble_ids.UPLINK_UUID)
        # arachnid.py's gatt --name default is built in main(); pin the source
        # text so it cannot drift back to a literal.
        arachnid_text = (ROOT / "tools" / "arachnid.py").read_text(encoding="utf-8")
        self.assertIn('gt.add_argument("--name", default=ble_ids.DEVICE_NAME)', arachnid_text)

    def test_kinview_scan_filter_accepts_both_names(self):
        # F-06 regression tooth: KINView filters on the identity set, not on
        # the "AP510DL-BLE" literal no firmware advertises.
        text = (ROOT / "ios" / "KINView" / "KINView.swift").read_text(encoding="utf-8")
        self.assertIn("KDPDeviceIdentity.deviceNames.contains(name)", text)
        self.assertNotIn("guard peripheral.name == Self.deviceName", text)
        self.assertNotIn('deviceName = "AP510DL-BLE"', text)


class BleHostFixedTests(unittest.TestCase):
    """F-09, restated 2026-11-13: miniBLE is the transport, Cordio is a REFERENCE driver.

    The rule this class pins is not "Cordio is absent" — the owner decided on
    2026-11-13 to KEEP the Cordio host as a reference BLE driver, because it is the
    stack the installed CM4 controller's own firmware documents and the thing to
    compare miniBLE against. The merged tree had already re-framed it: the CMake
    option reads "Build the preserved Cordio BLE application path" and defaults OFF.

    So the invariant worth pinning is narrower and actually true:

      1. there is no host-SELECTION knob — you cannot flip a variable to change
         which BLE host ships (BLE_HOST in the Makefile, AP510_BLE_HOST in CMake);
      2. the reference host is opt-in and OFF by default, so it can never silently
         become the shipped transport;
      3. the shipped transport is miniBLE, and the architecture doc says so.

    This assertion used to read `assertNotIn("cordio", bluetooth.lower())` and had
    been failing since the 2026-11-09 merge restored that file. It was not a code
    defect and not a documentation defect: the test encoded a decision the owner has
    now reversed, which is why the fix is here and not in cmake/Bluetooth.cmake.
    """

    def test_no_ble_host_selection_knob(self):
        makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertNotRegex(
            makefile,
            r"^BLE_HOST",
            "no host-selection knob: the transport is decided, not configured",
        )
        self.assertNotIn("AP510_BLE_HOST", cmake, "no host-selection option in CMake")

    def test_cordio_is_a_reference_driver_behind_an_off_option(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertRegex(
            cmake,
            r'option\(AP510_ENABLE_BLE\s+"[^"]*"\s+OFF\s*\)',
            "the reference Cordio host stays opt-in, default OFF (owner, 2026-11-13)",
        )

    def test_the_shipped_transport_is_minible(self):
        for rel in ("src/ble_mini_host.c", "src/ble_mini_kdp.c"):
            self.assertTrue((ROOT / rel).exists(), f"{rel} is the shipped transport")
        architecture = (ROOT / "docs" / "ARCHITECTURE.md").read_text(encoding="utf-8")
        self.assertIn("miniBLE", architecture, "the architecture doc must name the transport")


class MiniBLEConnectionParameterTests(unittest.TestCase):
    """F-15 (post-Cordio): miniBLE connection parameters match the spec.

    The parity partner (src/ble_peripheral.c s_connection_config) was removed
    with the Cordio host (P3, 2026-08-16); conn_mini.h is the only definition
    now, so this pins it against the documented targets (BLE_MIGRATION §2.7:
    15-30 ms preferred interval = 12-24 x 1.25 ms, slave latency 0,
    supervision timeout 600).
    """

    def _assert_define(self, source, name, expected):
        match = re.search(rf"#define\s+{name}\s+(\d+)", source)
        self.assertIsNotNone(match, f"#define {name} not found")
        self.assertEqual(int(match.group(1)), expected, name)

    def test_mini_conn_parameters_are_on_target(self):
        source = (ROOT / "ports" / "miniBLE" / "conn_mini.h").read_text(encoding="utf-8")
        self._assert_define(source, "CONN_MINI_INTERVAL_MIN", 12)
        self._assert_define(source, "CONN_MINI_INTERVAL_MAX", 24)
        self._assert_define(source, "CONN_MINI_SLAVE_LATENCY", 0)
        self._assert_define(source, "CONN_MINI_SUP_TIMEOUT", 600)


class CdcProtocolTests(unittest.TestCase):
    """CDC line protocol single source (tools/cdc_protocol.py, F-08).

    The protocol version, the INFO reply header and every command name the
    firmware dispatches live once, in tools/cdc_protocol.py; the C header
    (src/cdc_protocol_ids.h) is generated from it, and tools/kin_sync.py
    plus the desktop app import/include it. Regeneration must be a fixed
    point, the header must carry the GENERATED marker, and the PUT/GET
    grammar golden must be byte-identical on the Python and C sides
    (tests/test_cdc_protocol.c feeds the same line through handle_put).
    """

    # The golden record + wire line cross-pinned with tests/test_cdc_protocol.c:
    # the C host test feeds exactly GOLDEN_PUT through the real handle_put
    # parser and asserts OK, then re-emits the identical fields via GET.
    GOLDEN_RECORD = {
        "id": 305441741,
        "path": "/MUSIC/Rock|Mix\\Vol.mp3",
        "title": "Line1\nLine2",
        "artist": "A & B",
        "album": "Self\rTitled",
        "duration_ms": 183000,
        "year": 1971,
        "track_number": 7,
    }
    GOLDEN_PUT = (
        "PUT 305441741|/MUSIC/Rock\\|Mix\\\\Vol.mp3|Line1\\nLine2|A & B|Self\\rTitled|183000|1971|7"
    )

    @staticmethod
    def _run_generator(*args):
        return subprocess.run(
            [sys.executable, "tools/cdc_protocol.py", *args],
            cwd=ROOT,
            capture_output=True,
            text=True,
        )

    def test_regeneration_is_idempotent(self):
        # A fresh checkout must regenerate to a zero diff: --dry-run exits 0
        # only when src/cdc_protocol_ids.h already matches the table.
        result = self._run_generator("--dry-run")
        self.assertEqual(result.returncode, 0, msg=result.stdout + result.stderr)
        self.assertNotIn("would regenerate", result.stdout)

    def test_every_generated_artifact_carries_the_marker(self):
        text = (ROOT / "src" / "cdc_protocol_ids.h").read_text(encoding="utf-8")
        self.assertIn("GENERATED from tools/cdc_protocol.py", text)

    def test_header_matches_the_python_table(self):
        header = (ROOT / "src" / "cdc_protocol_ids.h").read_text(encoding="utf-8")
        self.assertIn(f'#define CDC_PROTOCOL_VERSION "{cdc_protocol.CDC_PROTOCOL_VERSION}"', header)
        self.assertIn(f'#define CDC_REPLY_PREFIX "{cdc_protocol.REPLY_PREFIX}"', header)
        self.assertIn(f'#define CDC_REPLY_INFO "{cdc_protocol.REPLY_INFO}"', header)
        self.assertEqual(
            cdc_protocol.REPLY_INFO,
            f"{cdc_protocol.REPLY_PREFIX}|{cdc_protocol.CDC_PROTOCOL_VERSION}",
        )
        for name, wire, mode, _prose in cdc_protocol.COMMAND_TABLE:
            self.assertIn(f'#define CDC_CMD_{name} "{wire}"', header, msg=name)
            if mode == cdc_protocol.PREFIX:
                self.assertIn(f"#define CDC_CMD_{name}_LEN {len(wire)}U", header, msg=name)
            else:
                self.assertNotIn(f"#define CDC_CMD_{name}_LEN", header, msg=name)

    def test_command_table_covers_the_full_dispatch(self):
        # Every command in the cdc_protocol.c dispatch wall must be in the
        # single-source table (the audit's 19+ command list, plus aliases).
        names = {name for name, _w, _m, _p in cdc_protocol.COMMAND_TABLE}
        for required in (
            "PING",
            "INFO",
            "STORAGE",
            "STATUS",
            "PAUSE",
            "STOP",
            "NEXT",
            "PREV",
            "PLAY",
            "SEEK",
            "VOLUME",
            "PUT",
            "DEL",
            "LIST",
            "GET",
            "TRACKS",
            "COUNT",
            "SCAN",
            "RESCAN",
            "MIXTAPE_LIST",
            "MIXTAPE_GET",
            "MIXTAPE_CREATE",
            "MIXTAPE_DELETE",
            "MIXTAPE_RENAME",
            "MIXTAPE_NOTE",
            "MIXTAPE_ENTRY_ADD",
            "MIXTAPE_ENTRY_REMOVE",
            "MIXTAPE_ENTRY_MOVE",
            "MIXTAPE_ENTRY_TRIM",
            "MIXTAPE_PLAY",
            "MIXTAPE_STOP",
        ):
            self.assertIn(required, names, msg=required)

    def test_firmware_dispatch_consumes_the_single_source(self):
        text = (ROOT / "src" / "cdc_protocol.c").read_text(encoding="utf-8")
        self.assertIn("send_str(CDC_REPLY_INFO)", text)
        self.assertIn("strcmp(line, CDC_CMD_PING)", text)
        self.assertIn("strncmp(line, CDC_CMD_PUT, CDC_CMD_PUT_LEN)", text)
        self.assertIn(
            "strncmp(line, CDC_CMD_MIXTAPE_ENTRY_ADD, CDC_CMD_MIXTAPE_ENTRY_ADD_LEN)",
            text,
        )
        # No hand-mirrored literal may return to the dispatch wall / INFO reply.
        self.assertNotIn('"KIN|AP510DL|1.0.0|"', text)
        self.assertNotIn('strcmp(line, "PING")', text)
        self.assertNotIn('strncmp(line, "MIXTAPE-ENTRY-ADD ', text)

    def test_parse_info_reply_accepts_the_frozen_header(self):
        self.assertEqual(
            cdc_protocol.parse_info_reply("KIN|AP510DL|1.0.0|2.0"),
            cdc_protocol.CDC_PROTOCOL_VERSION,
        )
        self.assertEqual(
            cdc_protocol.parse_info_reply(b"KIN|AP510DL|1.0.0|2.0\n"),
            cdc_protocol.CDC_PROTOCOL_VERSION,
        )

    def test_parse_info_reply_fails_loudly_on_drift(self):
        # The F-08 drift tooth: any header/version mismatch raises instead of
        # being guessed past.
        for reply in (
            "KIN|AP510DL|1.0.0|9.9",  # version drift
            "KIN|OTHER|1.0.0|2.0",  # model drift
            "NOPE|AP510DL|1.0.0|2.0",  # prefix drift
            "",  # empty reply
            b"KIN|AP510DL|1.0.0",  # truncated
        ):
            with self.assertRaises(cdc_protocol.CdcProtocolError, msg=reply):
                cdc_protocol.parse_info_reply(reply)

    def test_build_put_command_matches_the_c_golden(self):
        self.assertEqual(cdc_protocol.build_put_command(self.GOLDEN_RECORD), self.GOLDEN_PUT)
        # The C host test embeds the same wire line and feeds it through the
        # real handle_put parser; if the grammars drift, one side fails. The
        # C source doubles every backslash inside the string literal, so the
        # wire form must be re-escaped before searching the C text.
        c_test = (ROOT / "tests" / "test_cdc_protocol.c").read_text(encoding="utf-8")
        self.assertIn(self.GOLDEN_PUT.replace("\\", "\\\\"), c_test)
        self.assertIn('capture_equals(CDC_REPLY_INFO "\\n")', c_test)

    def test_escape_field_matches_c_buf_put_str_escaped(self):
        # Escaping order: backslash first, then |, \n, \r (the C encoder
        # buf_put_str_escaped uses the same rule; GET round-trip pins it).
        self.assertEqual(cdc_protocol.escape_field("a|b\\c\nd\r"), "a\\|b\\\\c\\nd\\r")
        escaped = cdc_protocol.escape_field("x|y\nz\r")
        self.assertNotIn("\n", escaped)
        self.assertNotIn("\r", escaped)

    def test_build_put_command_rejects_incomplete_records(self):
        with self.assertRaises(ValueError):
            cdc_protocol.build_put_command({"id": 1, "path": "/x"})

    def test_kin_sync_consumes_the_single_source_and_asserts_version(self):
        text = (ROOT / "tools" / "kin_sync.py").read_text(encoding="utf-8")
        self.assertIn("import cdc_protocol", text)
        self.assertIn("parse_info_reply(info)", text)
        self.assertIn("build_put_command(r)", text)
        self.assertIn("CMD_PING", text)
        self.assertIn("CMD_DEL", text)
        self.assertIn("CdcProtocolError", text)
        self.assertNotIn('cmd("PING")', text)
        self.assertNotIn('cmd("INFO")', text)
        self.assertNotIn('cmd("COUNT")', text)
        self.assertNotIn('f"PUT {rid}|', text)

    def test_desktop_consumes_the_single_source_and_asserts_version(self):
        kin_sync_c = (ROOT / "desktop" / "kin_sync.c").read_text(encoding="utf-8")
        self.assertIn('#include "../src/cdc_protocol_ids.h"', kin_sync_c)
        self.assertIn("strcmp(info, CDC_REPLY_INFO)", kin_sync_c)
        self.assertIn("kin_device_send(dev, CDC_CMD_INFO)", kin_sync_c)
        self.assertIn("kin_device_send(dev, CDC_CMD_PING)", kin_sync_c)
        self.assertNotIn('kin_device_send(dev, "PING")', kin_sync_c)
        main_c = (ROOT / "desktop" / "main.c").read_text(encoding="utf-8")
        self.assertIn('#include "../src/cdc_protocol_ids.h"', main_c)
        self.assertIn("CDC_CMD_LIST", main_c)
        self.assertIn("CDC_CMD_RESCAN", main_c)
        self.assertIn('CDC_CMD_PUT "%u|%s|%s|%s|%s|%u|%u|%u"', main_c)
        self.assertIn("CDC_PROTOCOL_VERSION", main_c)
        self.assertNotIn('kin_device_send(&s_device, "LIST")', main_c)

    def test_negative_grammar_corpus_is_pinned_on_both_sides(self):
        # The malformed PUT/GET lines the C host test feeds and expects ERR
        # from are pinned here so they cannot silently disappear (the audit
        # noted no negative tests existed on either side).
        text = (ROOT / "tests" / "test_cdc_protocol.c").read_text(encoding="utf-8")
        for line in (
            "PUT 1",
            "PUT abc|p|t|a|b|1|2|3",
            "PUT 1|p|t|a",
            "PUT 1|p|t|a|b|1000|1999",
            "GET 999",
            "GET abc",
        ):
            self.assertIn(line, text, msg=line)


class CatalogFormatTests(unittest.TestCase):
    """KINCAT on-disk layout (tools/catalog_format.py) single source.

    The magic, header/record sizes and field offsets live in
    tools/catalog_format.py; the C header block is generated from it and
    tools/kin_sync.py imports the constants directly. These tests pin the
    generated header and the python reader against that one definition.
    """

    def test_constants_match_the_generated_header(self):
        text = (ROOT / "src" / "kin_catalog_format.h").read_text(encoding="utf-8")
        self.assertIn(f'#define KIN_CATALOG_MAGIC "{catalog_format.MAGIC.decode("ascii")}"', text)
        self.assertIn(f"#define KIN_CATALOG_MAGIC_BYTES {catalog_format.MAGIC_BYTES}U", text)
        self.assertIn(f"#define KIN_CATALOG_HEADER_BYTES {catalog_format.HEADER_BYTES}U", text)
        self.assertIn(f"#define KIN_CATALOG_RECORD_BYTES {catalog_format.RECORD_BYTES}U", text)
        self.assertIn(f"#define KIN_CATALOG_PATH_BYTES {catalog_format.PATH_BYTES}U", text)
        self.assertIn(f"#define KIN_CATALOG_TEXT_BYTES {catalog_format.TEXT_BYTES}U", text)
        for suffix, value in (
            ("HDR_VERSION_OFFSET", catalog_format.HDR_VERSION_OFFSET),
            ("HDR_RECORD_BYTES_OFFSET", catalog_format.HDR_RECORD_BYTES_OFFSET),
            ("HDR_RECORD_COUNT_OFFSET", catalog_format.HDR_RECORD_COUNT_OFFSET),
            ("HDR_GENERATION_OFFSET", catalog_format.HDR_GENERATION_OFFSET),
            ("REC_ID_OFFSET", catalog_format.REC_ID_OFFSET),
            ("REC_DURATION_MS_OFFSET", catalog_format.REC_DURATION_MS_OFFSET),
            ("REC_PATH_OFFSET", catalog_format.REC_PATH_OFFSET),
            ("REC_TITLE_OFFSET", catalog_format.REC_TITLE_OFFSET),
            ("REC_ARTIST_OFFSET", catalog_format.REC_ARTIST_OFFSET),
            ("REC_ALBUM_OFFSET", catalog_format.REC_ALBUM_OFFSET),
        ):
            self.assertIn(f"#define KIN_CATALOG_{suffix} {value}U", text, msg=suffix)

    def test_kin_sync_reads_a_catalog_written_with_the_shared_layout(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            catalog_dir = root / ".kin"
            catalog_dir.mkdir()

            header = bytearray(catalog_format.HEADER_BYTES)
            header[: catalog_format.MAGIC_BYTES] = catalog_format.MAGIC
            struct.pack_into(
                "<H", header, catalog_format.HDR_VERSION_OFFSET, catalog_format.VERSION
            )
            struct.pack_into(
                "<H", header, catalog_format.HDR_RECORD_BYTES_OFFSET, catalog_format.RECORD_BYTES
            )
            struct.pack_into("<I", header, catalog_format.HDR_RECORD_COUNT_OFFSET, 1)

            record = bytearray(catalog_format.RECORD_BYTES)
            track_id = 0x1234ABCD
            struct.pack_into("<I", record, catalog_format.REC_ID_OFFSET, track_id)
            struct.pack_into("<I", record, catalog_format.REC_DURATION_MS_OFFSET, 183_000)
            struct.pack_into("<H", record, catalog_format.REC_YEAR_OFFSET, 1971)
            struct.pack_into("<H", record, catalog_format.REC_TRACK_NUMBER_OFFSET, 7)
            path = b"/MUSIC/song.mp3"
            path_end = catalog_format.REC_PATH_OFFSET + len(path)
            record[catalog_format.REC_PATH_OFFSET : path_end] = path
            title = b"A Title"
            title_end = catalog_format.REC_TITLE_OFFSET + len(title)
            record[catalog_format.REC_TITLE_OFFSET : title_end] = title

            (catalog_dir / "catalog.bin").write_bytes(bytes(header) + bytes(record))

            records = kin_sync.read_catalog(root)
            self.assertIn(track_id, records)
            entry = records[track_id]
            self.assertEqual(entry["path"], "/MUSIC/song.mp3")
            self.assertEqual(entry["title"], "A Title")
            self.assertEqual(entry["duration_ms"], 183_000)
            self.assertEqual(entry["year"], 1971)
            self.assertEqual(entry["track_number"], 7)


if __name__ == "__main__":
    unittest.main()
