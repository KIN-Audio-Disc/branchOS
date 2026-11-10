"""Host-side tests for developer-environment helpers."""

import hashlib
import json
import pathlib
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import check_memory  # noqa: E402
import check_stack_usage  # noqa: E402
import check_versions  # noqa: E402
import devtools  # noqa: E402
import hil_markers  # noqa: E402
import hil_test  # noqa: E402
import static_analysis  # noqa: E402


class VersionTests(unittest.TestCase):
    def test_version_tuple_ignores_release_labels(self):
        self.assertEqual(check_versions.version_tuple("15.2.Rel1"), (15, 2, 1))

    def test_shebang_command_preserves_interpreter_arguments(self):
        self.assertEqual(
            check_versions.shebang_command("#!/opt/pipx/venvs/neuralspotx/bin/python -E"),
            ["/opt/pipx/venvs/neuralspotx/bin/python", "-E"],
        )

    def test_shebang_command_supports_env_launcher(self):
        self.assertEqual(
            check_versions.shebang_command("#!/usr/bin/env python3"),
            ["/usr/bin/env", "python3"],
        )

    def test_loads_version_manifest_from_explicit_root(self):
        with tempfile.TemporaryDirectory() as directory:
            config = pathlib.Path(directory) / "config"
            config.mkdir()
            (config / "tool-versions.json").write_text(
                json.dumps({"apollo_dfp": "test"}), encoding="utf-8"
            )
            self.assertEqual(devtools.tool_versions(directory)["apollo_dfp"], "test")

    def test_streams_file_sha256(self):
        contents = b"flash loader" * 1000
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "loader.flm"
            path.write_bytes(contents)
            self.assertEqual(devtools.file_sha256(path), hashlib.sha256(contents).hexdigest())


class MemoryTests(unittest.TestCase):
    def test_section_parser_accumulates_duplicate_sections(self):
        output = "header\n.stack 100 0\n.stack 20 100\n.bss 30 120\n"
        sizes, addresses = check_memory.parse_section_sizes(output)
        self.assertEqual(sizes, {".stack": 120, ".bss": 30})
        self.assertEqual(addresses, {".stack": 100, ".bss": 120})

    def test_synthesize_missing_sources_clones_template_command(self):
        template = {
            "directory": "/repo",
            "command": (
                "arm-none-eabi-gcc -DMACRO=1 -c /repo/src/main.c -o /repo/CMakeFiles/main.c.obj"
            ),
            "file": "/repo/src/main.c",
        }
        missing = [pathlib.Path("/repo/src/aic3204.c")]
        entries = static_analysis.synthesize_missing_entries(missing, template)
        self.assertEqual(len(entries), 1)
        self.assertIn("/repo/src/aic3204.c", entries[0]["command"])
        self.assertIn("-DAP510_ENABLE_AIC3204=1", entries[0]["command"])
        self.assertNotIn("/repo/src/main.c", entries[0]["command"])
        self.assertEqual(entries[0]["file"], "/repo/src/aic3204.c")


class StackUsageTests(unittest.TestCase):
    def test_parses_gcc_stack_usage_record(self):
        record = "src/main.c:18:5:main\t48\tstatic\n"
        self.assertEqual(check_stack_usage.parse_record(record), ("main", 48, "static"))


class JLinkDiscoveryTests(unittest.TestCase):
    def test_accepts_macos_gdb_server_name(self):
        with tempfile.TemporaryDirectory() as directory:
            executable = pathlib.Path(directory) / "JLinkGDBServerCL"
            executable.touch(mode=0o755)
            self.assertEqual(
                devtools.find_jlink_executable("gdbserver", root=directory), executable
            )

    def test_reports_unknown_tool(self):
        with self.assertRaisesRegex(ValueError, "unknown J-Link tool: swo"):
            devtools.find_jlink_executable("swo", root="", which=lambda _: None)

    def test_accepts_explicit_runtime_library(self):
        with tempfile.TemporaryDirectory() as directory:
            library = pathlib.Path(directory) / "libjlinkarm.dylib"
            library.touch()
            self.assertEqual(devtools.find_jlink_library(override=library), library)


class RttSyncDecisionTests(unittest.TestCase):
    """Pure decision logic of the RTT up-ring unblock (devtools.rtt_sync_rd_off).

    The probe-facing wrapper (rtt_unblock_up0) is tested below with a fake
    J-Link; these pin the argument handling — out-of-range offsets or a bogus
    buffer size must yield None so the caller leaves the control block
    untouched (never crash the streamer).
    """

    def test_mirrors_wroff_into_rdoff(self):
        # The live-failure snapshot: WrOff frozen at 16312, RdOff=0, 16 KiB ring.
        self.assertEqual(devtools.rtt_sync_rd_off(16312, 0, 16384), 16312)

    def test_mirrors_wroff_when_ring_is_wrapped(self):
        # A wrapped full ring has WrOff < RdOff; the mirror still applies.
        self.assertEqual(devtools.rtt_sync_rd_off(3, 9, 10), 3)

    def test_returns_value_when_already_synced(self):
        # wr == rd already: the helper still returns the mirror value; the
        # caller compares against rd and skips the (cheap) write.
        self.assertEqual(devtools.rtt_sync_rd_off(7, 7, 16384), 7)

    def test_rejects_out_of_range_wroff(self):
        self.assertIsNone(devtools.rtt_sync_rd_off(16384, 0, 16384))  # wr == size
        self.assertIsNone(devtools.rtt_sync_rd_off(1 << 31, 0, 16384))
        self.assertIsNone(devtools.rtt_sync_rd_off(-1, 0, 16384))

    def test_rejects_out_of_range_rdoff(self):
        self.assertIsNone(devtools.rtt_sync_rd_off(100, 16384, 16384))
        self.assertIsNone(devtools.rtt_sync_rd_off(100, -1, 16384))

    def test_rejects_bogus_buffer_size(self):
        self.assertIsNone(devtools.rtt_sync_rd_off(0, 0, 0))
        self.assertIsNone(devtools.rtt_sync_rd_off(0, 0, -16))


class _FakeJLink:
    """Minimal pylink stand-in: memory_read32/memory_write32 only."""

    def __init__(self, fields=(16384, 1200, 0), fail_read=False, fail_write=False):
        self.fields = list(fields)  # (SizeOfBuffer, WrOff, RdOff)
        self.fail_read = fail_read
        self.fail_write = fail_write
        self.writes = []

    def memory_read32(self, addr, count):
        if self.fail_read:
            raise RuntimeError("probe gone")
        assert count == 3
        assert addr == devtools.RTT_UP0_SIZE_OFFSET + 0x20001618
        return list(self.fields)

    def memory_write32(self, addr, values):
        if self.fail_write:
            raise RuntimeError("probe gone")
        assert addr == devtools.RTT_UP0_RDOFF_OFFSET + 0x20001618
        self.writes.append((addr, list(values)))


class RttUnblockUp0Tests(unittest.TestCase):
    """The probe-facing wrapper (devtools.rtt_unblock_up0): argument handling
    and failure guarding against a fake J-Link (no live probe)."""

    CB = 0x20001618

    def test_writes_rdoff_equal_to_wroff(self):
        jlink = _FakeJLink(fields=(16384, 16312, 0))
        self.assertTrue(devtools.rtt_unblock_up0(jlink, self.CB))
        self.assertEqual(jlink.writes, [(devtools.RTT_UP0_RDOFF_OFFSET + self.CB, [16312])])

    def test_skips_write_when_ring_already_synced(self):
        jlink = _FakeJLink(fields=(16384, 7, 7))
        self.assertFalse(devtools.rtt_unblock_up0(jlink, self.CB))
        self.assertEqual(jlink.writes, [])

    def test_read_failure_degrades_to_current_behavior(self):
        jlink = _FakeJLink(fail_read=True)
        self.assertFalse(devtools.rtt_unblock_up0(jlink, self.CB))
        self.assertEqual(jlink.writes, [])

    def test_write_failure_degrades_to_current_behavior(self):
        jlink = _FakeJLink(fields=(16384, 100, 0), fail_write=True)
        self.assertFalse(devtools.rtt_unblock_up0(jlink, self.CB))

    def test_inconsistent_cb_bytes_leave_device_untouched(self):
        # wr == SizeOfBuffer is out of range: nothing may be written back.
        jlink = _FakeJLink(fields=(16384, 16384, 0))
        self.assertFalse(devtools.rtt_unblock_up0(jlink, self.CB))
        self.assertEqual(jlink.writes, [])


class TimestampPrefixTests(unittest.TestCase):
    def test_prefix_has_the_hh_mm_ss_mmm_shape(self):
        # F-13: the shared prefix is "[HH:MM:SS.mmm] " — the .mmm suffix is
        # load-bearing for rtt_log.py / arachnid.py line-matchers and must
        # never be dropped (ble_radio_health.py used to emit no ms at all).
        prefix = devtools.timestamp_prefix(1234.5678)
        self.assertRegex(prefix, r"^\[\d{2}:\d{2}:\d{2}\.\d{3}\] $")

    def test_prefix_is_deterministic_for_a_given_timestamp(self):
        self.assertEqual(devtools.timestamp_prefix(1234.5678), devtools.timestamp_prefix(1234.5678))

    def test_default_prefix_uses_the_current_wall_clock(self):
        before = devtools.timestamp_prefix()
        after = devtools.timestamp_prefix()
        self.assertRegex(before, r"^\[\d{2}:\d{2}:\d{2}\.\d{3}\] $")
        self.assertRegex(after, r"^\[\d{2}:\d{2}:\d{2}\.\d{3}\] $")


class HilMarkerTests(unittest.TestCase):
    def test_c_header_macros_equal_the_python_module_strings(self):
        # F-16: tools/hil_markers.py is the python single source and
        # src/hil_markers.h the C single source; the emitted bytes are a wire
        # contract for tools/hil_test.py, so the two must stay identical.
        header = (ROOT / "src" / "hil_markers.h").read_text(encoding="utf-8")
        self.assertIn(f'#define HIL_MARKER_CMSIS_NN_PASS "{hil_markers.CMSIS_NN_PASS}"', header)
        self.assertIn(f'#define HIL_MARKER_BLE_ADV_STARTED "{hil_markers.BLE_ADV_STARTED}"', header)


class HilTests(unittest.TestCase):
    def test_combined_heartbeat_satisfies_both_markers(self):
        seen = set()
        self.assertTrue(
            hil_test.update_pass_markers(
                f"[HIL] {hil_markers.CMSIS_NN_PASS}; {hil_markers.BLE_ADV_STARTED}",
                seen,
            )
        )

    def test_requires_application_and_bluetooth_markers(self):
        seen = set()
        self.assertFalse(hil_test.update_pass_markers("CMSIS-NN smoke test: PASS", seen))
        self.assertTrue(hil_test.update_pass_markers(hil_markers.BLE_ADV_STARTED, seen))

    def test_rejects_failure_and_partial_success(self):
        seen = set()
        self.assertFalse(hil_test.update_pass_markers("CMSIS-NN smoke test: FAIL", seen))
        self.assertFalse(hil_test.update_pass_markers(hil_markers.BLE_ADV_STARTED, seen))

    def test_reports_explicit_firmware_failure(self):
        self.assertEqual(
            hil_test.failure_from_line(
                "[HIL] FAIL: BLE initialization status=1 radio_boot_status=2\r\n"
            ),
            "BLE initialization status=1 radio_boot_status=2",
        )
        self.assertIsNone(hil_test.failure_from_line("[INFO] BLE initialized"))

    def test_processes_complete_output_lines(self):
        seen = set()
        self.assertFalse(hil_test.process_output_line("[INFO] CMSIS-NN smoke test: PASS\n", seen))
        self.assertTrue(
            hil_test.process_output_line(f"[INFO] {hil_markers.BLE_ADV_STARTED}\n", seen)
        )


if __name__ == "__main__":
    unittest.main()
