"""Host-side safety tests for the Lite flash utility."""

import pathlib
import struct
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import ap510l_flash as flash  # noqa: E402


def valid_payload(size=64):
    payload = bytearray(b"\xff" * size)
    struct.pack_into(
        "<II",
        payload,
        0,
        flash.DTCM_BASE + 0x1000,
        flash.FLASH_BASE + 0x21,
    )
    return bytes(payload)


class FakeJLink:
    def __init__(self, chippn, vendor_id, sku):
        self.values = {
            flash.MCUCTRL_CHIPPN: chippn,
            flash.MCUCTRL_VENDORID: vendor_id,
            flash.MCUCTRL_SKU: sku,
        }

    def memory_read32(self, address, count):
        self.assert_count(count)
        return [self.values[address]]

    @staticmethod
    def assert_count(count):
        if count != 1:
            raise AssertionError(f"unexpected read count {count}")


class PayloadTests(unittest.TestCase):
    def test_accepts_valid_vector_table(self):
        flash.validate_payload(valid_payload())

    def test_rejects_short_binary(self):
        with self.assertRaisesRegex(ValueError, "vector table"):
            flash.validate_payload(b"\0" * 7)

    def test_rejects_partition_overflow(self):
        with self.assertRaisesRegex(ValueError, "partition"):
            flash.validate_payload(valid_payload(flash.APP_MAX_SIZE + 1))

    def test_rejects_bad_stack_pointer(self):
        payload = bytearray(valid_payload())
        struct.pack_into("<I", payload, 0, 0x1000)
        with self.assertRaisesRegex(ValueError, "stack pointer"):
            flash.validate_payload(payload)

    def test_rejects_reset_handler_outside_image(self):
        payload = bytearray(valid_payload())
        struct.pack_into("<I", payload, 4, flash.FLASH_BASE + len(payload) + 1)
        with self.assertRaisesRegex(ValueError, "outside"):
            flash.validate_payload(payload)

    def test_sector_addresses_cover_payload(self):
        self.assertEqual(flash.erase_sector_addresses(1), [flash.FLASH_BASE])
        self.assertEqual(
            flash.erase_sector_addresses(flash.SECTOR_SIZE + 1),
            [flash.FLASH_BASE, flash.FLASH_BASE + flash.SECTOR_SIZE],
        )


class TargetTests(unittest.TestCase):
    def supported_target(self):
        chippn = flash.APOLLO330P_510L_PART << 24
        sku = flash.APOLLO510L_MRAM_2MB << 2
        return FakeJLink(chippn, flash.AMBIQ_VENDOR_ID, sku)

    def test_accepts_apollo510l(self):
        flash.validate_target(self.supported_target())

    def test_rejects_wrong_vendor(self):
        target = self.supported_target()
        target.values[flash.MCUCTRL_VENDORID] = 0
        with self.assertRaisesRegex(RuntimeError, "unsupported target"):
            flash.validate_target(target)

    def test_explicit_override_is_available(self):
        target = self.supported_target()
        target.values[flash.MCUCTRL_VENDORID] = 0
        flash.validate_target(target, allow_unsupported=True)


class VerifyTests(unittest.TestCase):
    class Reader:
        def __init__(self, payload):
            self.payload = payload

        def memory_read(self, address, count, nbits):
            if nbits != 8:
                raise AssertionError(f"unexpected width {nbits}")
            offset = address - flash.FLASH_BASE
            return list(self.payload[offset : offset + count])

    def test_accepts_matching_readback(self):
        payload = valid_payload(flash.PROGRAM_CHUNK + 17)
        flash.verify_payload(self.Reader(payload), payload)

    def test_rejects_readback_mismatch(self):
        payload = valid_payload()
        readback = bytearray(payload)
        readback[-1] ^= 1
        with self.assertRaisesRegex(RuntimeError, "verification failed"):
            flash.verify_payload(self.Reader(readback), payload)

    def test_rejects_short_readback(self):
        payload = valid_payload()
        with self.assertRaisesRegex(RuntimeError, "short verification read"):
            flash.verify_payload(self.Reader(payload[:-1]), payload)


if __name__ == "__main__":
    unittest.main()
