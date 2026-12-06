"""Hardware-free tests for tools/power_report.py and the power schema.

Run with: python3 -m unittest tests/test_power_report.py -v
The fixture is synthetic arithmetic data, never bench evidence.
"""

import csv
import hashlib
import io
import json
import pathlib
import re
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import power_report  # noqa: E402

FIXTURE = ROOT / "tests" / "fixtures" / "power"


class PowerReportTests(unittest.TestCase):
    def fixture_report(self):
        rtt = (FIXTURE / "arachnid.ndjson").read_text(encoding="utf-8").splitlines()
        bench = (FIXTURE / "bench.csv").read_text(encoding="utf-8").splitlines()
        return power_report.build_report(
            rtt,
            bench,
            source_hashes={
                "arachnid_ndjson": hashlib.sha256(
                    (FIXTURE / "arachnid.ndjson").read_bytes()
                ).hexdigest(),
                "bench_csv": hashlib.sha256((FIXTURE / "bench.csv").read_bytes()).hexdigest(),
            },
        )

    def test_vocabulary_exhaustiveness(self):
        header = (ROOT / "src" / "power_probe.h").read_text(encoding="utf-8")
        pairs = re.findall(r"AP510_PWR_([A-Z0-9_]+)\s*=\s*(\d+)", header)
        self.assertEqual(
            [(name, int(value)) for name, value in pairs],
            [(name, index) for index, name in enumerate(power_report.STATES)],
        )
        fixture = (FIXTURE / "arachnid.ndjson").read_text(encoding="utf-8")
        marker_states = {int(value) for value in re.findall(r"PWRM \d+ \d+ (\d+)", fixture)}
        self.assertEqual(marker_states, set(range(len(power_report.STATES))))

    def test_interpolation_and_integration(self):
        samples = power_report.parse_bench_csv(
            (FIXTURE / "bench.csv").read_text(encoding="utf-8").splitlines()
        )
        self.assertEqual(power_report.interpolate(samples, 1500.0, 1), 2000.0)
        self.assertEqual(power_report.interpolate(samples, -10.0, 1), 1000.0)
        self.assertEqual(power_report.interpolate(samples, 9000.0, 1), 2000.0)
        energy, charge = power_report.integrate_window(samples, 0.0, 1000.0)
        # 1.8 V * 2 mA average for 1 ms = 1.8e-6 J = 1e-6 mWh;
        # charge is 2000 uA * 1000 us = 2,000,000 uA*us.
        self.assertAlmostEqual(energy, 0.000001)
        self.assertAlmostEqual(charge, 2000000.0)

    def test_reported_math_and_counts(self):
        rows = {row["state"]: row for row in self.fixture_report()["rows"]}
        decode = rows["DECODE_BURST"]
        self.assertEqual(decode["provenance"], "measured")
        self.assertEqual(decode["repeat"], 1)
        self.assertEqual(decode["mWh/min"], 0.06)
        self.assertEqual(decode["mA_cell"], 2.0)
        self.assertEqual(decode["mW"], 3.6)
        self.assertEqual(decode["cycles"], 20)
        self.assertEqual(decode["bytes/frames"], 64)
        self.assertEqual(rows["I2S_FULL"]["mW"], 2.7)
        self.assertEqual(rows["EMMC_BURST"]["bytes/frames"], 512)

    def test_blocked_states_never_become_evidence(self):
        report = self.fixture_report()
        for row in report["rows"]:
            if row["state"] in power_report.BLOCKED:
                self.assertEqual(row["provenance"], "blocked")
                for name in ("mWh/min", "mA_cell", "mA_rail", "mW", "cycles", "bytes/frames"):
                    self.assertIsNone(row[name], row["state"])
        self.assertEqual(report["calibration"]["rail_scale"], None)

    def test_unknown_state_is_rejected(self):
        with self.assertRaises(power_report.ReportError):
            power_report.parse_arachnid(['{"ts":0,"kind":"log","line":"PWRM 1 0 14 0 0 none"}'])

    def test_committed_schema_has_null_measured_values(self):
        csv_text = (ROOT / "docs" / "power_budget.csv").read_text(encoding="utf-8")
        reader = csv.DictReader(io.StringIO(csv_text))
        self.assertEqual(tuple(reader.fieldnames), power_report.FIELDS)
        rows = list(reader)
        self.assertEqual(len(rows), len(power_report.STATES))
        numeric = ("mWh/min", "mA_cell", "mA_rail", "mW", "cycles", "bytes/frames", "ci_low", "ci_high")
        for row in rows:
            self.assertIn(row["provenance"], power_report.PROVENANCES)
            for name in numeric:
                self.assertEqual(row[name], "null", (row["state"], name))
        document = json.loads((ROOT / "docs" / "power_budget.json").read_text(encoding="utf-8"))
        self.assertEqual(document["source_hashes"], {"arachnid_ndjson": None, "bench_csv": None})
        self.assertTrue(all(value is None for value in document["calibration"].values()))
        self.assertEqual([row["state"] for row in document["rows"]], list(power_report.STATES))
        for row in document["rows"]:
            for name in numeric:
                self.assertIsNone(row[name], (row["state"], name))

    def test_byte_pinned_schema(self):
        report = power_report.schema_report()
        self.assertEqual(
            (ROOT / "docs" / "power_budget.csv").read_bytes(),
            power_report.render_csv(report).encode("utf-8"),
        )
        self.assertEqual(
            (ROOT / "docs" / "power_budget.json").read_bytes(),
            power_report.render_json(report).encode("utf-8"),
        )

    def test_byte_pinned_fixture_report(self):
        report = self.fixture_report()
        self.assertEqual(
            (FIXTURE / "expected_budget.csv").read_bytes(),
            power_report.render_csv(report).encode("utf-8"),
        )
        self.assertEqual(
            (FIXTURE / "expected_budget.json").read_bytes(),
            power_report.render_json(report).encode("utf-8"),
        )


if __name__ == "__main__":
    unittest.main()
