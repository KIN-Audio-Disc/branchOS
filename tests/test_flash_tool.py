"""Host-side safety tests for the Lite flash utility."""

import hashlib
import pathlib
import struct
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest import mock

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

    def test_rejects_misaligned_stack_pointer(self):
        payload = bytearray(valid_payload())
        struct.pack_into("<I", payload, 0, flash.DTCM_BASE + 4)
        with self.assertRaisesRegex(ValueError, "stack pointer"):
            flash.validate_payload(payload)

    def test_accepts_stack_pointer_in_linked_stack_region(self):
        # vendor/linker/apollo510l_ble.ld reserves STACK at
        # 0x2003D000..0x20040000; the .stack section top is 0x2003e000.
        payload = bytearray(valid_payload())
        struct.pack_into("<I", payload, 0, 0x2003E000)
        flash.validate_payload(payload)

    def test_rejects_stack_pointer_above_tcm_end(self):
        payload = bytearray(valid_payload())
        struct.pack_into("<I", payload, 0, 0x20040008)
        with self.assertRaisesRegex(ValueError, "stack pointer"):
            flash.validate_payload(payload)

    def test_rejects_non_thumb_reset_handler(self):
        payload = bytearray(valid_payload())
        struct.pack_into("<I", payload, 4, flash.FLASH_BASE + 0x20)
        with self.assertRaisesRegex(ValueError, "Thumb"):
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

    def test_rejects_wrong_part(self):
        target = self.supported_target()
        target.values[flash.MCUCTRL_CHIPPN] = 0
        with self.assertRaisesRegex(RuntimeError, "unsupported target"):
            flash.validate_target(target)

    def test_rejects_non_lite_device(self):
        target = self.supported_target()
        target.values[flash.MCUCTRL_CHIPPN] |= 1 << 23
        with self.assertRaisesRegex(RuntimeError, "unsupported target"):
            flash.validate_target(target)

    def test_rejects_wrong_mram_size(self):
        target = self.supported_target()
        target.values[flash.MCUCTRL_SKU] = 0
        with self.assertRaisesRegex(RuntimeError, "unsupported target"):
            flash.validate_target(target)

    def test_explicit_override_is_available(self):
        target = self.supported_target()
        target.values[flash.MCUCTRL_VENDORID] = 0
        flash.validate_target(target, allow_unsupported=True)


class ProbeTests(unittest.TestCase):
    class ProbeList:
        def __init__(self, *serials):
            self.serials = serials

        def connected_emulators(self):
            return [SimpleNamespace(SerialNumber=serial) for serial in self.serials]

    def test_selects_only_probe(self):
        self.assertEqual(flash.select_probe(self.ProbeList(1234), None), 1234)

    def test_requires_selection_with_multiple_probes(self):
        with self.assertRaisesRegex(RuntimeError, "multiple"):
            flash.select_probe(self.ProbeList(1234, 5678), None)

    def test_accepts_requested_connected_probe(self):
        self.assertEqual(flash.select_probe(self.ProbeList(1234, 5678), 5678), 5678)

    def test_rejects_missing_requested_probe(self):
        with self.assertRaisesRegex(RuntimeError, "not connected"):
            flash.select_probe(self.ProbeList(1234), 5678)

    def test_rejects_no_probes(self):
        with self.assertRaisesRegex(RuntimeError, "no USB"):
            flash.select_probe(self.ProbeList(), None)


class FlmTests(unittest.TestCase):
    def test_program_chunk_matches_pinned_flm_page_size(self):
        self.assertEqual(flash.PROGRAM_CHUNK, flash.SECTOR_SIZE)
        self.assertEqual(flash.PROGRAM_CHUNK, 0x2000)

    def test_accepts_pinned_hash(self):
        contents = b"known FLM"
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "loader.flm"
            path.write_bytes(contents)
            expected = hashlib.sha256(contents).hexdigest()
            with mock.patch.object(flash, "SUPPORTED_FLM_SHA256", expected):
                flash.validate_flm(path)

    def test_rejects_unverified_hash(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "loader.flm"
            path.write_bytes(b"wrong FLM")
            with self.assertRaisesRegex(RuntimeError, "unverified flash algorithm"):
                flash.validate_flm(path)

    def test_explicit_unverified_override_is_available(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "loader.flm"
            path.write_bytes(b"wrong FLM")
            flash.validate_flm(path, allow_unverified=True)


class InvokeTests(unittest.TestCase):
    def test_clears_temporary_breakpoint_after_timeout(self):
        target = mock.Mock()
        target.hardware_breakpoint_set.return_value = 7
        # ensure_halted sees the core already halted (True) and skips the
        # redundant halt; invoke's own poll loop then sees a running core
        # (False) and hits the timeout path exactly as before.
        target.halted.side_effect = [True, False]
        target.register_read.return_value = flash.LOAD_BASE
        with (
            mock.patch.object(flash.time, "monotonic", side_effect=[0.0, 4.0]),
            mock.patch.object(flash.time, "sleep"),
        ):
            with self.assertRaisesRegex(TimeoutError, "timed out"):
                flash.invoke(
                    target,
                    flash.LOAD_BASE,
                    [],
                    timeout=3.0,
                    stop_address=flash.LOAD_BASE + flash.PROGRAM_RESULT_OFFSET,
                )
        target.breakpoint_clear.assert_called_once_with(7)

    def test_falls_back_to_individual_register_writes_when_batch_fails(self):
        target = mock.Mock()
        target.register_write_multiple.side_effect = RuntimeError("WriteRegs failed")
        # Same ensure_halted skip (True) then running-core poll (False) as
        # test_clears_temporary_breakpoint_after_timeout.
        target.halted.side_effect = [True, False]
        target.register_read.return_value = flash.LOAD_BASE
        with (
            mock.patch.object(flash.time, "monotonic", side_effect=[0.0, 4.0]),
            mock.patch.object(flash.time, "sleep"),
        ):
            with self.assertRaisesRegex(TimeoutError, "timed out"):
                flash.invoke(
                    target,
                    flash.LOAD_BASE,
                    [0x00410000, 0, 2],
                    timeout=3.0,
                    stop_address=flash.LOAD_BASE + flash.PROGRAM_RESULT_OFFSET,
                )
        target.register_write_multiple.assert_called_once()
        target.register_write.assert_any_call(13, flash.STACK_TOP)
        target.register_write.assert_any_call(15, flash.LOAD_BASE | 1)


class StartApplicationTests(unittest.TestCase):
    def test_restarts_with_sysresetreq(self):
        target = mock.Mock()
        # Core is running before restart, so ensure_halted() must issue a
        # real halt (pylink settle path) before SYSRESETREQ.
        target.halted.return_value = False

        flash.start_application(target)

        target.halt.assert_called_once_with()
        target.memory_write32.assert_called_once_with(
            flash.SCB_AIRCR, [flash.AIRCR_VECTKEY_SYSRESETREQ]
        )


class PartitionTests(unittest.TestCase):
    class Memory:
        def __init__(self, contents):
            self.contents = contents

        def memory_read(self, address, count, nbits):
            if nbits != 8:
                raise AssertionError(f"unexpected width {nbits}")
            offset = address - flash.FLASH_BASE
            return list(self.contents[offset : offset + count])

        def memory_read32(self, address, count):
            offset = address - flash.FLASH_BASE
            size = count * 4
            block = self.contents[offset : offset + size]
            word_bytes = len(block) & ~3
            return list(struct.unpack(f"<{word_bytes // 4}I", block[:word_bytes]))

    def test_finds_only_dirty_tail_sectors(self):
        contents = bytearray(b"\xff" * flash.APP_MAX_SIZE)
        dirty_address = flash.FLASH_BASE + 3 * flash.SECTOR_SIZE
        contents[dirty_address - flash.FLASH_BASE + 17] = 0
        reader = self.Memory(contents)
        self.assertEqual(
            flash.dirty_tail_sector_addresses(reader, flash.SECTOR_SIZE),
            [dirty_address],
        )

    def test_verifies_payload_and_erased_tail(self):
        payload = valid_payload(flash.PROGRAM_CHUNK + 17)
        contents = payload + b"\xff" * (flash.APP_MAX_SIZE - len(payload))
        flash.verify_partition(self.Memory(contents), payload, [])

    def test_rejects_dirty_pad_byte_in_last_page(self):
        payload = valid_payload(flash.PROGRAM_CHUNK - 1)
        contents = bytearray(payload + b"\xff" * (flash.APP_MAX_SIZE - len(payload)))
        contents[flash.PROGRAM_CHUNK - 1] = 0
        with self.assertRaisesRegex(RuntimeError, "partition verification failed"):
            flash.verify_partition(self.Memory(contents), payload, [])

    def test_rejects_stale_data_in_dirty_tail_sector(self):
        payload = valid_payload(flash.SECTOR_SIZE)
        contents = bytearray(payload + b"\xff" * (flash.APP_MAX_SIZE - len(payload)))
        contents[flash.SECTOR_SIZE + 5] = 0
        with self.assertRaisesRegex(RuntimeError, "stale tail verification failed"):
            flash.verify_partition(
                self.Memory(contents), payload, [flash.FLASH_BASE + flash.SECTOR_SIZE]
            )

    def test_rejects_stale_tail_data(self):
        payload = valid_payload()
        contents = bytearray(payload + b"\xff" * (flash.APP_MAX_SIZE - len(payload)))
        contents[flash.SECTOR_SIZE + 1] = 0
        with self.assertRaisesRegex(RuntimeError, "stale tail verification failed"):
            flash.verify_partition(
                self.Memory(contents), payload, [flash.FLASH_BASE + flash.SECTOR_SIZE]
            )

    def test_rejects_short_partition_read(self):
        payload = valid_payload()
        contents = payload + b"\xff" * (flash.VERIFY_CHUNK - len(payload) - 1)
        with self.assertRaisesRegex(RuntimeError, "short read"):
            flash.verify_partition(self.Memory(contents), payload, [])


class FlashSequenceTests(unittest.TestCase):
    class Target(FakeJLink):
        def __init__(self):
            chippn = flash.APOLLO330P_510L_PART << 24
            sku = flash.APOLLO510L_MRAM_2MB << 2
            super().__init__(chippn, flash.AMBIQ_VENDOR_ID, sku)
            self.halt_count = 0
            self.writes = []
            # Core starts halted (as after a connect/invoke), so
            # ensure_halted() skips the redundant top-of-flash halt.
            self.halted_state = True

        def halted(self):
            return self.halted_state

        def halt(self):
            self.halt_count += 1

        def memory_write(self, address, values, nbits):
            self.writes.append((address, bytes(values), nbits))

        def memory_write32(self, address, values):
            data = struct.pack(f"<{len(values)}I", *values)
            self.writes.append((address, data, 32))

    @staticmethod
    def symbols():
        return {"Init": 0, "UnInit": 4, "EraseSector": 0x120, "ProgramPage": 0x180}

    def test_runs_validated_erase_program_verify_start_sequence(self):
        target = self.Target()
        payload = valid_payload(17)
        with (
            mock.patch.object(flash, "dirty_tail_sector_addresses", return_value=[0x00414000]),
            mock.patch.object(flash, "invoke", return_value=0) as invoke,
            mock.patch.object(flash, "enable_bootrom") as enable_bootrom,
            mock.patch.object(flash, "verify_partition") as verify_partition,
            mock.patch.object(flash, "start_application") as start_application,
        ):
            flash.flash_target(target, payload, b"loader", self.symbols())

        erase_calls = [
            call
            for call in invoke.call_args_list
            if call.args[0] is target and call.args[1] == flash.LOAD_BASE + 0x120
        ]
        self.assertEqual([call.args[2][0] for call in erase_calls], [0x00410000, 0x00414000])
        program_calls = [
            call
            for call in invoke.call_args_list
            if call.args[0] is target and call.args[1] == flash.LOAD_BASE + 0x180
        ]
        self.assertEqual(
            [(call.args[2][0], call.args[2][1]) for call in program_calls],
            [
                (0x00414000, flash.SECTOR_SIZE),
                (flash.FLASH_BASE, flash.SECTOR_SIZE),
            ],
        )
        self.assertIn(
            (
                flash.PROGRAM_BUFFER,
                payload + b"\xff" * (flash.SECTOR_SIZE - len(payload)),
                32,
            ),
            target.writes,
        )
        self.assertIn(
            (flash.PROGRAM_BUFFER, b"\xff" * flash.SECTOR_SIZE, 32),
            target.writes,
        )
        enable_bootrom.assert_called_once_with(target)
        verify_partition.assert_called_once_with(target, payload, [0x00414000])
        start_application.assert_called_once_with(target)

    def test_halts_target_when_erase_fails(self):
        target = self.Target()
        with (
            mock.patch.object(flash, "dirty_tail_sector_addresses", return_value=[]),
            mock.patch.object(flash, "invoke", side_effect=[0, 1]),
            mock.patch.object(flash, "enable_bootrom"),
        ):
            with self.assertRaisesRegex(RuntimeError, "EraseSector"):
                flash.flash_target(target, valid_payload(), b"loader", self.symbols())
        # The top-of-flash halt is skipped when the core is already halted
        # (ensure_halted); the error path still halts once.
        self.assertGreaterEqual(target.halt_count, 1)


if __name__ == "__main__":
    unittest.main()
