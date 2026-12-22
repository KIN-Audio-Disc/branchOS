#!/usr/bin/env python3
"""Focused regression tests for the check_generated.py derivation split.

Proves every generated artefact still matches the pin byte-for-byte against the
pure-WAMR pin baseline (the split must not move a derived byte), that the CLI
verifies all 11 artefacts (10 derivations + the 28-file fixture corpus) with no
skipped checks or lowered counts, and that the extracted modules are the
derivation authority while tools/check_generated.py remains the sole
orchestration/CLI authority.

Run: python3 -m unittest discover -s tools/check_generated -p 'test_*.py' -v
"""

import contextlib
import hashlib
import io
import pathlib
import subprocess
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import check_generated as cg  # noqa: E402
import check_generated_lib  # noqa: E402
from check_generated_lib import guest, pins, record_machinery  # noqa: E402

# SHA-256 of every derivation's UTF-8 output at the pure-WAMR leafOS v0.41.0
# pin baseline (python3 tools/check_generated.py, derivations() in table order);
# the generated-checker split must not move any of these bytes.
PRE_SPLIT_SHA256 = dict(
    line.split()
    for line in """
src/kdp_protocol_table.inc 56f3694f4ab147031696a1a7d217398c0636bd49842a1e5138fc74ff22d60a01
platform/wasm/player_api.h bddba9574dca17f7ff3e0d13bc355947742e4a9e566d12640fbcc4d8e5624fc5
tests/vectors/kdp_v8_core.hex 78c266068314c4fcf2aebacb9fb0e244e7916f5660f6d71e32151ff5a0de1903
tests/vectors/kdp_v8_scene.hex 87315e25d084302cdd31a747660f922649ba02aad05d2c8c5ee2b921f90f2f9d
src/generated/guest_wasm.inc 44bf8ff56ac9df49915e6ef60fe8c530afd738fdec9a45a7f21be853521a1574
src/generated/leafos_core_wasm.inc 9a5ffa66c6ae31b9e72f5bb4c283cf984749abc80e0fac312c53df6f6ecf4409
src/generated/leafos_symbols.c d2d2ac14742233aaadd8cec539f151862c6214a6b7b22ef46bcc31984b393b5a
src/generated/albatross_symbols.c 63e772c2df8e0048e06f9293fc5905370a72d4e2282db76d6a7803e714fa0ef5
docs/power_budget.csv a9a0a732b9f588957720f806c723e750d58cefb950db5344afe0ed98b46481b7
docs/power_budget.json 28f4beb3c27b1ceeae42d02bcf8c1cdc66d15bdd12b5671dc8bdb78622c92a89
""".splitlines()
    if line.strip()
)


class SplitRegressionTests(unittest.TestCase):
    def test_derivations_match_committed_and_pre_split_bytes(self):
        table = cg.derivations()
        self.assertEqual(len(table), len(PRE_SPLIT_SHA256))
        for path, derive in table:
            relative = path.relative_to(cg.REPO_ROOT).as_posix()
            with self.subTest(artefact=relative):
                wanted = derive().encode("utf-8")
                committed = path.read_bytes()
                self.assertEqual(wanted, committed, f"{relative}: drifted from pin")
                self.assertEqual(
                    hashlib.sha256(wanted).hexdigest(),
                    PRE_SPLIT_SHA256[relative],
                    f"{relative}: split changed the derived bytes",
                )

    def test_orchestration_counts_and_fixtures_are_unchanged(self):
        self.assertEqual(cg.check_encoder_source(), [])
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ok = cg.check_kdp_fixtures(False)
        self.assertTrue(ok)
        expected_files = len(cg.kdp_fixtures.SCENARIOS) * 4
        self.assertEqual(expected_files, 28)
        self.assertIn(
            f"[OK]   tests/fixtures/kdp/ {expected_files} generated files", out.getvalue()
        )

    def test_cli_default_and_check_match_pin_without_skips(self):
        outputs = {}
        for arg in ([], ["--check"]):
            result = subprocess.run(
                [sys.executable, str(ROOT / "tools" / "check_generated.py"), *arg],
                cwd=ROOT,
                text=True,
                capture_output=True,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertNotIn("[FAIL]", result.stdout + result.stderr)
            self.assertNotIn("[SKIP]", result.stdout + result.stderr)
            self.assertIn(
                f"check_generated: {len(cg.derivations()) + 1} artefact(s) match the pin",
                result.stdout,
            )
            # The fixture generator reports its own random temp dir; normalise it.
            import re

            outputs[tuple(arg)] = re.sub(
                r"kdp-fixtures-check-[A-Za-z0-9_]+",
                "kdp-fixtures-check-XXX",
                result.stdout,
            )
        self.assertEqual(outputs[()], outputs[("--check",)])

    def test_module_boundaries_and_shared_pin_authority(self):
        for name in (
            "_guest_wasm_facts",
            "_adopted_guest",
            "_adopted_core",
            "_leafos_door_table",
            "derive_guest_wasm",
            "derive_core_wasm",
            "derive_leafos_symbols",
            "derive_albatross_symbols",
        ):
            self.assertIs(getattr(cg, name), getattr(guest, name))
            self.assertEqual(getattr(guest, name).__module__, guest.__name__)
        self.assertIs(cg.RECORD_MACHINERY, record_machinery.RECORD_MACHINERY)
        self.assertEqual(
            record_machinery.RECORD_MACHINERY,
            (
                record_machinery.pathlib.Path(record_machinery.__file__)
                .with_name("record_machinery.inc")
                .read_text(encoding="utf-8")
            ),
        )
        self.assertTrue(cg._emit_record_machinery()[0].startswith("/* ---- TLV records"))
        self.assertIs(cg.PinUnusable, pins.PinUnusable)
        self.assertIs(cg.pin_identity, pins.pin_identity)
        self.assertIs(cg.pin_text, pins.pin_text)
        self.assertEqual(check_generated_lib.REPO_ROOT, ROOT)
        # The CLI/orchestration authority itself stays in tools/check_generated.py.
        for name in ("derivations", "check", "check_kdp_fixtures", "main"):
            self.assertEqual(getattr(cg, name).__module__, cg.__name__)


if __name__ == "__main__":
    unittest.main()
