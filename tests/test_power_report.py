"""Hardware-free tests for tools/power_report.py and the power schema.

Run with: python3 -m unittest tests/test_power_report.py -v
All fixtures are synthetic arithmetic data, never bench evidence.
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

    def ppk2_report(self, kind):
        trace = FIXTURE / f"ppk2_{kind}.csv"
        rtt = FIXTURE / (
            "ppk2_cell_rtt.ndjson" if kind == "cell_emulation" else "ppk2_rail_rtt.ndjson"
        )
        parsed = power_report.parse_ppk2_csv(trace.read_text(encoding="utf-8").splitlines())
        hookup = "cell_emulation" if kind == "cell_emulation" else "rail"
        return power_report.build_report(
            rtt.read_text(encoding="utf-8").splitlines(),
            power_report.ppk2_to_bench_lines(parsed["samples"]),
            source_kind="ppk2",
            hookup=hookup,
            instrument="PPK2",
            supply_v=1.2 if hookup == "cell_emulation" else 1.8,
            ppk2_metadata=parsed["metadata"],
            cell_capacity_mah=1200 if hookup == "cell_emulation" else None,
            firmware_hash="deadbeef",
            decoded_seconds=3.0,
            source_hashes={
                "arachnid_ndjson": hashlib.sha256(rtt.read_bytes()).hexdigest(),
                "ppk2_csv": hashlib.sha256(trace.read_bytes()).hexdigest(),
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
                for name in (
                    "mWh/min",
                    "mA_cell",
                    "mA_rail",
                    "cell_ma",
                    "rail_ma",
                    "mW",
                    "cycles",
                    "bytes/frames",
                    "boost_efficiency_measured",
                ):
                    self.assertIsNone(row[name], row["state"])
        self.assertEqual(report["calibration"]["rail_scale"], None)

    def test_unknown_state_is_rejected(self):
        with self.assertRaises(power_report.ReportError):
            power_report.parse_arachnid(['{"ts":0,"kind":"log","line":"PWRM 1 0 14 0 0 none"}'])

    def test_ppk2_header_rejection(self):
        cases = (
            "Time,Current,Voltage\n0,1,1.2\n",  # no units, no guessing
            "Time (s),Watts (mA),Voltage (V)\n0,1,1.2\n",  # unknown alias
            "Time (s),Current (mA)\n0,1\n",  # missing channel
            "Time (s),Current (mA),Current (uA),Voltage (V)\n0,1,2,1.2\n",
        )
        for text in cases:
            with self.subTest(text=text), self.assertRaises(power_report.ReportError):
                power_report.parse_ppk2_csv(text.splitlines())
        self.assertEqual(
            power_report.parse_ppk2_csv("# PPK2\nT_us,I_uA,V_mV\n0,100,1200\n".splitlines())[
                "samples"
            ],
            [(0.0, 100.0, 1200.0)],
        )
        self.assertEqual(
            power_report.parse_ppk2_csv(
                "# PPK2\nElapsed time (s),Current (mA),Supply voltage (V)\n0,1,1.2\n".splitlines()
            )["samples"],
            [(0.0, 1000.0, 1200.0)],
        )

    def test_ppk2_unit_ambiguity(self):
        for header in (
            "Time t_us (ms),Current (mA),Voltage (V)",
            "Time (s),Current (mA/uA),Voltage (V)",
            "Time (s),Current (mA),Voltage (mV/V)",
        ):
            with self.subTest(header=header), self.assertRaises(power_report.ReportError):
                power_report.parse_ppk2_csv([header, "0,1,1.2"])

    def test_ppk2_metadata_and_byte_pin(self):
        parsed = power_report.parse_ppk2_csv(
            (FIXTURE / "ppk2_cell_emulation.csv").read_text(encoding="utf-8").splitlines()
        )
        meta = parsed["metadata"]
        self.assertEqual(meta["instrument"], "PPK2")
        self.assertIn("PPK2", meta["export_header"])
        self.assertEqual(meta["sample_rate_hz"], 100000.0)
        self.assertEqual(meta["averaging"], 10)
        self.assertEqual(meta["range"], "10 ma")
        self.assertEqual(meta["units"], {"time": "us", "current": "uA", "voltage": "mV"})
        self.assertEqual(
            (FIXTURE / "ppk2_parser_expected.json").read_bytes(),
            (json.dumps(parsed, indent=2, ensure_ascii=False) + "\n").encode("utf-8"),
        )

    def test_cell_emulation_energy_and_runtime(self):
        report = self.ppk2_report("cell_emulation")
        self.assertEqual(report["hookup"], "cell_emulation")
        self.assertEqual(report["source_kind"], "ppk2")
        self.assertEqual(report["supply_v"], 1.2)
        self.assertEqual(report["totals"]["mean_ma"], 10.0)
        self.assertEqual(report["totals"]["mean_mw"], 12.0)
        self.assertEqual(report["runtime_extrapolated_h"], 120.0)
        row = next(row for row in report["rows"] if row["state"] == "DECODE_BURST")
        self.assertEqual(row["cell_ma"], 10.0)
        self.assertIsNone(row["rail_ma"])

    def test_rail_attribution_never_yields_cell_current(self):
        report = self.ppk2_report("rail")
        self.assertEqual(report["hookup"], "rail")
        self.assertEqual(report["supply_v"], 1.8)
        self.assertEqual(report["totals"]["mean_ma"], 6.0)
        self.assertIsNone(report["runtime_extrapolated_h"])
        for row in report["rows"]:
            self.assertIsNone(row["cell_ma"], row["state"])
        row = next(row for row in report["rows"] if row["state"] == "DECODE_BURST")
        self.assertEqual(row["rail_ma"], 6.0)
        self.assertEqual(row["mW"], 10.8)

    def test_dual_run_linking_and_no_fake_boost_efficiency(self):
        cell = self.ppk2_report("cell_emulation")
        rail = self.ppk2_report("rail")
        pair = power_report.link_paired_runs(
            cell, rail, firmware_hash="deadbeef", decoded_seconds=3.0
        )
        self.assertTrue(pair["valid"], pair["reason"])
        self.assertEqual(pair["boost_efficiency_measured"], 0.9)
        power_report.apply_pair(cell, pair)
        self.assertEqual(cell["boost_efficiency_measured"], 0.9)
        measured = [
            row["boost_efficiency_measured"]
            for row in cell["rows"]
            if row["provenance"] == "measured"
        ]
        self.assertEqual(measured, [0.9, 0.9, 0.9])
        # Every mismatch invalidates the link: no pair, no efficiency.
        for kwargs in (
            {"firmware_hash": "cafebabe", "decoded_seconds": 3.0},
            {"firmware_hash": "deadbeef", "decoded_seconds": 30.0},
        ):
            bad = power_report.link_paired_runs(cell, self.ppk2_report("rail"), **kwargs)
            self.assertFalse(bad["valid"])
            self.assertIsNone(bad["boost_efficiency_measured"])
        swapped = power_report.link_paired_runs(
            rail, cell, firmware_hash="deadbeef", decoded_seconds=3.0
        )
        self.assertFalse(swapped["valid"])
        self.assertIsNone(swapped["boost_efficiency_measured"])
        different_scenario = self.ppk2_report("rail")
        different_scenario["scenario_id"] = "other"
        self.assertFalse(
            power_report.link_paired_runs(
                cell, different_scenario, firmware_hash="deadbeef", decoded_seconds=3.0
            )["valid"]
        )

    def test_single_run_has_no_boost_efficiency_and_null_provenance(self):
        reports = (
            power_report.schema_report(),
            self.fixture_report(),
            self.ppk2_report("rail"),
        )
        for report in reports:
            self.assertIsNone(report["boost_efficiency_measured"])
            self.assertFalse(report["paired_run"]["valid"])
            for row in report["rows"]:
                self.assertIsNone(row["boost_efficiency_measured"], row["state"])

    def test_committed_schema_has_null_measured_values(self):
        csv_text = (ROOT / "docs" / "power_budget.csv").read_text(encoding="utf-8")
        reader = csv.DictReader(io.StringIO(csv_text))
        self.assertEqual(tuple(reader.fieldnames), power_report.FIELDS)
        rows = list(reader)
        self.assertEqual(len(rows), len(power_report.STATES))
        numeric = (
            "mWh/min",
            "mA_cell",
            "mA_rail",
            "cell_ma",
            "rail_ma",
            "mW",
            "cycles",
            "bytes/frames",
            "ci_low",
            "ci_high",
            "supply_v",
            "runtime_extrapolated_h",
            "boost_efficiency_measured",
        )
        for row in rows:
            self.assertEqual(row["hookup"], "unknown")
            self.assertEqual(row["source_kind"], "generic")
            self.assertIn(row["provenance"], power_report.PROVENANCES)
            for name in numeric:
                self.assertEqual(row[name], "null", (row["state"], name))
        document = json.loads((ROOT / "docs" / "power_budget.json").read_text(encoding="utf-8"))
        self.assertEqual(
            document["source_hashes"],
            {
                "arachnid_ndjson": None,
                "bench_csv": None,
                "ppk2_csv": None,
                "pair_arachnid_ndjson": None,
                "pair_ppk2_csv": None,
                "pair_bench_csv": None,
            },
        )
        self.assertTrue(all(value is None for value in document["calibration"].values()))
        self.assertEqual([row["state"] for row in document["rows"]], list(power_report.STATES))
        for name in (
            "hookup",
            "instrument",
            "supply_v",
            "firmware_hash",
            "decoded_seconds",
            "runtime_extrapolated_h",
            "boost_efficiency_measured",
        ):
            if name == "hookup":
                self.assertEqual(document[name], "unknown")
            else:
                self.assertIsNone(document[name], name)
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

    def test_firmware_gap_header_matches_blocked_and_unlinked_maps(self):
        """src/power_pipeline_gaps.h names the same five BLOCKED states as
        tools/power_report.py, plus the four unlinked hook sites and the two
        named retention/WFI gaps. No hardware claim is made here."""
        header = (ROOT / "src" / "power_pipeline_gaps.h").read_text(encoding="utf-8")

        def returns(name):
            match = re.search(
                r"static inline const char \*" + name + r"\(size_t index\)\s*\{(.*?)\n\}",
                header,
                re.S,
            )
            self.assertIsNotNone(match, name)
            return re.findall(r'return "([A-Z0-9_]+)"', match.group(1))

        blocked = returns("ap510_power_blocked_gap")
        unlinked = returns("ap510_power_unlinked_gap")
        self.assertEqual(len(blocked), 5)
        self.assertEqual(
            blocked,
            ["PSRAM_PASR_ENTER", "PSRAM_PASR_EXIT", "ADC", "DAC_ON", "DAC_OFF"],
        )
        self.assertEqual(set(blocked), set(power_report.BLOCKED))
        self.assertEqual(len(unlinked), 4)
        self.assertEqual(unlinked, ["RADIO", "I2S_HALF", "I2S_FULL", "DECODE_BURST"])
        self.assertEqual(
            int(re.search(r"AP510_POWER_BLOCKED_GAP_COUNT\s+(\d+)U", header).group(1)),
            len(blocked),
        )
        self.assertEqual(
            int(re.search(r"AP510_POWER_UNLINKED_GAP_COUNT\s+(\d+)U", header).group(1)),
            len(unlinked),
        )
        self.assertIn('#define AP510_POWER_SLEEP_WFI_GAP "SLEEP_WFI"', header)
        self.assertIn('#define AP510_POWER_PASR_RETENTION_GAP "UNKNOWN"', header)

        probe = (ROOT / "src" / "power_probe.h").read_text(encoding="utf-8")
        self.assertIn("AP510_POWER_PROBE_WFI_SITE", probe)
        self.assertIn("#define POWER_PROBE_WFI()", probe)
        self.assertIn("AP510_PWR_SLEEP_WFI", probe)


if __name__ == "__main__":
    unittest.main()
