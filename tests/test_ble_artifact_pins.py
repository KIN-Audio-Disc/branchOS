"""Offline negative control for the BLE transport byte pins.

No hardware and no writes to the source tree: the test mutates an in-memory
copy of the generated manifest and proves one-byte drift is rejected.

Run with: make test-python
"""

import copy
import json
import pathlib
import re
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import check_ble_artifacts  # noqa: E402


class BleArtifactPins(unittest.TestCase):
    # The solved A870 handshake lives in this pinned transport source; the
    # buffer size it sends is pinned from the vendored rpmsg_config header.
    A870_SOURCE = "ports/miniBLE/transport/radio/am_devices_510L_radio.c"
    RPMSG_CONFIG = "ports/miniBLE/transport/open-amp/apps/ipc_service/include/ipc/rpmsg_config.h"
    A870_WORDS = (
        "AM_HAL_IPC_MBOX_SIGNAL_MSG_IPC_SHM_CONFIG_REQ",
        "3",
        "g_sIpcBackend.shm_addr",
        "g_sIpcBackend.shm_size",
        "RPMSG_BUFFER_SIZE",
    )

    def test_manifest_is_present_and_current(self):
        manifest = json.loads(check_ble_artifacts.MANIFEST_PATH.read_text())
        self.assertEqual(check_ble_artifacts.verify(manifest), [])
        self.assertGreater(len(manifest["files"]), 100)

    def test_one_byte_drift_is_rejected(self):
        manifest = copy.deepcopy(json.loads(check_ble_artifacts.MANIFEST_PATH.read_text()))
        path = sorted(manifest["files"])[0]
        manifest["files"][path] = "0" * 64
        problems = check_ble_artifacts.verify(manifest)
        self.assertTrue(any("drifted" in problem for problem in problems), problems)

    def test_controller_descriptor_drift_is_rejected(self):
        manifest = copy.deepcopy(json.loads(check_ble_artifacts.MANIFEST_PATH.read_text()))
        manifest["controller"]["sha256"] = "0" * 64
        problems = check_ble_artifacts.verify(manifest)
        self.assertTrue(any("controller sha256" in problem for problem in problems), problems)

    def test_a870_five_word_request_is_pinned(self):
        """The solved handshake sends five words ending in the 704-byte buffer
        size; the manifest must pin the exact bytes that send it. Read-only:
        no tool, source tree or hardware mutation."""
        manifest = json.loads(check_ble_artifacts.MANIFEST_PATH.read_text())
        for path in (self.A870_SOURCE, self.RPMSG_CONFIG):
            self.assertIn(path, manifest["files"], path)
        self.assertEqual(check_ble_artifacts.verify(manifest), [])

        source = (ROOT / self.A870_SOURCE).read_text()
        init = re.search(r"uint32_t ipcShmCfg\[\]\s*=\s*\{([^}]*)\}", source)
        self.assertIsNotNone(init, "five-word ipcShmCfg initializer not found")
        words = [token.strip() for token in init.group(1).split(",") if token.strip()]
        self.assertEqual(words, list(self.A870_WORDS))
        # The whole array is written, so the buffer-size word is on the wire,
        # not merely declared; the four-word form is gone.
        self.assertIn("sizeof(ipcShmCfg) / sizeof(uint32_t)", source)
        self.assertNotIn("static SHM config", source)
        self.assertRegex(
            (ROOT / self.RPMSG_CONFIG).read_text(),
            r"#define\s+RPMSG_BUFFER_SIZE\s+\(704\)",
        )

    def test_a870_source_byte_drift_is_rejected(self):
        """Negative control on the solved handshake specifically: a drift in
        the A870 source pin must fail with that file named."""
        manifest = copy.deepcopy(json.loads(check_ble_artifacts.MANIFEST_PATH.read_text()))
        manifest["files"][self.A870_SOURCE] = "0" * 64
        problems = check_ble_artifacts.verify(manifest)
        self.assertTrue(
            any(self.A870_SOURCE in problem and "drifted" in problem for problem in problems),
            problems,
        )

    def test_unpinned_transport_file_is_rejected(self):
        manifest = copy.deepcopy(json.loads(check_ble_artifacts.MANIFEST_PATH.read_text()))
        manifest["files"]["ports/miniBLE/transport/rogue.c"] = "0" * 64
        problems = check_ble_artifacts.verify(manifest)
        self.assertTrue(any("extra pinned file" in problem for problem in problems), problems)

    def test_missing_pin_is_rejected(self):
        manifest = copy.deepcopy(json.loads(check_ble_artifacts.MANIFEST_PATH.read_text()))
        del manifest["files"][self.A870_SOURCE]
        problems = check_ble_artifacts.verify(manifest)
        self.assertTrue(any("unpinned transport file" in problem for problem in problems), problems)

    def test_schema_drift_is_rejected(self):
        manifest = copy.deepcopy(json.loads(check_ble_artifacts.MANIFEST_PATH.read_text()))
        manifest["schema"] += 1
        problems = check_ble_artifacts.verify(manifest)
        self.assertTrue(any("schema" in problem for problem in problems), problems)

    def test_controller_image_bytes_drift_is_rejected(self):
        manifest = copy.deepcopy(json.loads(check_ble_artifacts.MANIFEST_PATH.read_text()))
        image = ROOT / "artifacts" / "radio" / manifest["controller"]["artifact"]
        if not image.is_file():
            self.skipTest("gitignored controller .bin is absent in this checkout")
        manifest["controller"]["observed_sha256"] = "0" * 64
        problems = check_ble_artifacts.verify(manifest)
        self.assertTrue(any("controller image bytes" in problem for problem in problems), problems)


if __name__ == "__main__":
    unittest.main()
