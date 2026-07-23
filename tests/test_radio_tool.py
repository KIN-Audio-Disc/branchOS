"""Host-side tests for Apollo510L BLE controller provisioning."""

import pathlib
import sys
import unittest
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import ap510l_radio as radio  # noqa: E402


class RadioInfoTests(unittest.TestCase):
    def valid_info(self):
        return [
            radio.BLE_IMAGE_TYPE << 8,
            radio.BLE_MIN_VERSION,
            radio.BLE_IMAGE_START,
            radio.BLE_IMAGE_END,
        ]

    def test_accepts_ble_controller(self):
        info = radio.validate_radio_info(self.valid_info())
        self.assertEqual(info["type"], radio.BLE_IMAGE_TYPE)

    def test_rejects_wrong_type(self):
        words = self.valid_info()
        words[0] = 1 << 8
        with self.assertRaisesRegex(RuntimeError, "image type"):
            radio.validate_radio_info(words)

    def test_rejects_old_version(self):
        words = self.valid_info()
        words[1] = radio.BLE_MIN_VERSION - 1
        with self.assertRaisesRegex(RuntimeError, "version"):
            radio.validate_radio_info(words)

    def test_rejects_wrong_range(self):
        words = self.valid_info()
        words[2] += 4
        with self.assertRaisesRegex(RuntimeError, "range"):
            radio.validate_radio_info(words)


class OtaTests(unittest.TestCase):
    def test_accepts_nonempty_image_within_staging(self):
        radio.validate_ota(b"ota")

    def test_rejects_empty_image(self):
        with self.assertRaisesRegex(ValueError, "empty"):
            radio.validate_ota(b"")

    def test_rejects_oversized_image(self):
        capacity = radio.OTA_STAGE_END - radio.OTA_STAGE_BASE
        with self.assertRaisesRegex(ValueError, "capacity"):
            radio.validate_ota(b"x" * (capacity + 1))

    def test_small_image_does_not_overlap_bond_sector(self):
        self.assertFalse(radio.bond_backup_required(1024))

    def test_full_staging_image_overlaps_bond_sector(self):
        capacity = radio.OTA_STAGE_END - radio.OTA_STAGE_BASE
        self.assertTrue(radio.bond_backup_required(capacity))

    def test_program_payload_chunks_and_word_pads(self):
        jlink = mock.Mock()
        payload = bytes([0xA5]) * radio.flash.PROGRAM_CHUNK + b"\x42"
        symbols = {"ProgramPage": 0x80}
        with mock.patch.object(radio.flash, "invoke", return_value=0) as invoke:
            radio.program_payload(jlink, payload, 0x1000, 0x2000, symbols)

        self.assertEqual(jlink.memory_write.call_count, 2)
        self.assertEqual(jlink.memory_write.call_args_list[-1].args[1], [0x42, 0xFF, 0xFF, 0xFF])
        self.assertEqual(invoke.call_count, 2)
        self.assertEqual(invoke.call_args_list[-1].args[2][0], 0x1000 + radio.flash.PROGRAM_CHUNK)
        self.assertEqual(invoke.call_args_list[-1].args[2][1], 4)

    def test_staging_preserves_overlapping_bond_journal(self):
        jlink = mock.Mock()
        payload = b"P" * (radio.OTA_STAGE_END - radio.OTA_STAGE_BASE)
        bonds = bytes(range(256)) * 8
        symbols = {"Init": 0x10, "EraseSector": 0x20, "ProgramPage": 0x30, "UnInit": 0x40}
        with (
            mock.patch.object(radio.flash, "invoke", return_value=0) as invoke,
            mock.patch.object(radio.flash, "enable_bootrom"),
            mock.patch.object(radio.flash, "read_exact", side_effect=[bonds, bonds, payload]),
            mock.patch.object(radio, "program_payload") as program,
        ):
            radio.program_staging(jlink, payload, b"loader", symbols)

        self.assertEqual(
            program.call_args_list,
            [
                mock.call(jlink, payload, radio.OTA_STAGE_BASE, radio.flash.LOAD_BASE, symbols),
                mock.call(jlink, bonds, radio.BOND_STORE_BASE, radio.flash.LOAD_BASE, symbols),
            ],
        )
        erase_addresses = [
            call.args[2][0]
            for call in invoke.call_args_list
            if call.args[1] == radio.flash.LOAD_BASE + symbols["EraseSector"]
        ]
        self.assertEqual(erase_addresses[-1], radio.BOND_STORE_BASE & -radio.flash.SECTOR_SIZE)

    def test_staging_rejects_failed_bond_restoration(self):
        jlink = mock.Mock()
        payload = b"P" * (radio.OTA_STAGE_END - radio.OTA_STAGE_BASE)
        bonds = b"B" * (radio.BOND_STORE_END - radio.BOND_STORE_BASE)
        symbols = {"Init": 0x10, "EraseSector": 0x20, "ProgramPage": 0x30, "UnInit": 0x40}
        with (
            mock.patch.object(radio.flash, "invoke", return_value=0),
            mock.patch.object(radio.flash, "enable_bootrom"),
            mock.patch.object(radio.flash, "read_exact", side_effect=[bonds, b"X" * len(bonds)]),
            mock.patch.object(radio, "program_payload"),
            self.assertRaisesRegex(RuntimeError, "bond-store restoration"),
        ):
            radio.program_staging(jlink, payload, b"loader", symbols)


if __name__ == "__main__":
    unittest.main()
