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


class HilTests(unittest.TestCase):
    def test_combined_heartbeat_satisfies_both_markers(self):
        seen = set()
        self.assertTrue(
            hil_test.update_pass_markers(
                "[HIL] CMSIS-NN=PASS; BLE advertising started as AP510DL-BLE (bare metal)",
                seen,
            )
        )

    def test_requires_application_and_bluetooth_markers(self):
        seen = set()
        self.assertFalse(hil_test.update_pass_markers("CMSIS-NN smoke test: PASS", seen))
        self.assertTrue(
            hil_test.update_pass_markers(
                "BLE advertising started as AP510DL-BLE (bare metal)", seen
            )
        )

    def test_rejects_failure_and_partial_success(self):
        seen = set()
        self.assertFalse(hil_test.update_pass_markers("CMSIS-NN smoke test: FAIL", seen))
        self.assertFalse(
            hil_test.update_pass_markers(
                "BLE advertising started as AP510DL-BLE (bare metal)", seen
            )
        )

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
            hil_test.process_output_line(
                "[INFO] BLE advertising started as AP510DL-BLE (bare metal)\n", seen
            )
        )


if __name__ == "__main__":
    unittest.main()
