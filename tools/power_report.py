#!/usr/bin/env python3
"""Turn RTT power markers + a bench current trace into a power budget schema.

Inputs
  * Arachnid NDJSON: one JSON object per line with at least {ts,kind,line}.
    Only lines carrying the locked PWRBEGIN / PWRM / PWREND tokens are used.
  * Bench CSV: header t_us,i_uA,v_mV (microseconds, microamps, millivolts).

A PWRM marker names the state that ended at its stimer_us timestamp. Its
current window runs from the previous marker (or PWRBEGIN) to that timestamp.
Current and voltage are interpolated linearly between bench samples; outside
the sampled range the nearest sample is held. Each window's energy uses

    V = v_mV / 1000, I = i_uA / 1000, dt = dt_us / 1000
    E_mWh = sum(V * I * dt) / 3600000

No measured number is ever invented: rows without both marker and bench
evidence keep null values, blocked rows stay blocked even if a marker exists,
and the committed docs/power_budget.* are pure schemas (no inputs, no values).

    python3 tools/power_report.py --rtt capture.ndjson --bench bench.csv \
        --out-csv /tmp/power_budget.csv --out-json /tmp/power_budget.json
    python3 tools/power_report.py            # regenerate the committed schemas
"""

from __future__ import annotations

import argparse
import bisect
import csv
import hashlib
import io
import json
import math
import pathlib
import re
import statistics
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent

# Locked report schema. Column order is part of the byte pin.
FIELDS = (
    "scenario_id",
    "conditions",
    "state",
    "repeat",
    "provenance",
    "mWh/min",
    "mA_cell",
    "mA_rail",
    "mW",
    "cycles",
    "bytes/frames",
    "ci_low",
    "ci_high",
    "notes",
)
PROVENANCES = ("measured", "derived", "datasheet", "estimated", "blocked")
STATES = (
    "UNKNOWN",
    "SLEEP_WFI",
    "DECODE_BURST",
    "I2S_HALF",
    "I2S_FULL",
    "EMMC_BURST",
    "PSRAM_PASR_ENTER",
    "PSRAM_PASR_EXIT",
    "PANEL_FRAME",
    "PANEL_STATIC",
    "DAC_ON",
    "DAC_OFF",
    "ADC",
    "RADIO",
)
STATE_IDS = {name: index for index, name in enumerate(STATES)}
UNITS = ("none", "cyc", "frames", "bytes", "events")
COUNT_UNITS = ("frames", "bytes", "events")

# These states have a vocabulary slot but no trustworthy hardware path in this
# lane. A marker in a fixture cannot turn them into evidence.
BLOCKED = {
    "PSRAM_PASR_ENTER": "blocked: no PASR/MSPI driver exists in this image",
    "PSRAM_PASR_EXIT": "blocked: no PASR/MSPI driver exists in this image",
    "ADC": "blocked: PDM binding is missing",
    "DAC_ON": "blocked: I2S/DAC binding is not linked into the image",
    "DAC_OFF": "blocked: output_stop does not power the DAC down",
}

TARGET = "100h/1.8V/3.5mm-SE"
DEFAULT_CONDITIONS = "target " + TARGET + "; bench capture required"

MARK_RE = re.compile(
    r"\bPWRM\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+([A-Za-z]+)"
)
BEGIN_RE = re.compile(r"\bPWRBEGIN\s+([A-Za-z0-9_-]+)")
END_RE = re.compile(r"\bPWREND\s+([A-Za-z0-9_-]+)")


class ReportError(ValueError):
    """Bad input: report, never repair."""


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _read_bytes(path: str | pathlib.Path | None) -> bytes | None:
    if path is None:
        return None
    return pathlib.Path(path).read_bytes()


def _lines(data: bytes | None):
    if data is None:
        return None
    return data.decode("utf-8").splitlines()


def empty_row(state: str, conditions: str) -> dict:
    """One schema row: every measured field is null, never zero."""
    row = {name: None for name in FIELDS}
    row["scenario_id"] = None
    row["conditions"] = conditions
    row["state"] = state
    row["repeat"] = None
    row["provenance"] = "blocked" if state in BLOCKED else "estimated"
    row["notes"] = BLOCKED.get(state, "schema only; no bench capture")
    return row


def schema_rows(conditions: str = DEFAULT_CONDITIONS) -> list[dict]:
    return [empty_row(state, conditions) for state in STATES]


def schema_metadata(conditions: str = DEFAULT_CONDITIONS) -> dict:
    return {
        "schema_version": 1,
        "target": TARGET,
        "conditions": conditions,
        "units": {
            "t_us": "microseconds",
            "i_uA": "microamps",
            "v_mV": "millivolts",
            "stimer_us": "DWT-derived microseconds from src/as_timing.h",
            "dwt_delta": "raw DWT cycles across the measured call",
            "mWh/min": "milliwatt-hours normalised to one minute of active window",
            "mA_cell": "average cell current over the same window",
            "mA_rail": "mA_cell * calibrated rail_scale; null without calibration",
        },
        "integration": "V=v_mV/1000; I=i_uA/1000; dt=dt_us/1000; E_mWh=sum(V*I*dt)/3600000",
        "window_rule": "each PWRM owns the interval since the previous marker or PWRBEGIN",
        "source_hashes": {"arachnid_ndjson": None, "bench_csv": None},
        "calibration": {
            "time_offset_us": None,
            "gain": None,
            "rail_scale": None,
            "source": None,
            "source_hash": None,
        },
        "scenario_id": None,
        "capture_window_us": [None, None],
        "rows": schema_rows(conditions),
    }


def schema_report(conditions: str = DEFAULT_CONDITIONS) -> dict:
    return schema_metadata(conditions)


def parse_arachnid(lines) -> tuple[list[dict], str | None]:
    """Parse Arachnid NDJSON into locked marker events."""
    events = []
    scenario = None
    for number, raw in enumerate(lines, start=1):
        if not raw.strip():
            continue
        try:
            event = json.loads(raw)
        except json.JSONDecodeError as error:
            raise ReportError(f"arachnid line {number}: invalid JSON: {error}") from error
        if not isinstance(event, dict) or not isinstance(event.get("line"), str):
            raise ReportError(f"arachnid line {number}: missing string line")
        line = event["line"].rstrip("\r\n")
        ts = event.get("ts")
        if ts is not None and not isinstance(ts, (int, float)):
            raise ReportError(f"arachnid line {number}: ts is not numeric")
        stamp = float(ts) if ts is not None else None

        match = MARK_RE.search(line)
        if match:
            seq, stimer_us, state_id, delta, count = (int(part) for part in match.groups()[:5])
            unit = match.group(6)
            if state_id not in range(len(STATES)):
                raise ReportError(f"arachnid line {number}: unknown state id {state_id}")
            if unit not in UNITS:
                raise ReportError(f"arachnid line {number}: unknown unit {unit}")
            events.append(
                {
                    "kind": "mark",
                    "seq": seq,
                    "t_us": stimer_us,
                    "state": STATES[state_id],
                    "dwt_delta": delta,
                    "count": count,
                    "unit": unit,
                    "capture_ts": stamp,
                }
            )
            continue
        match = BEGIN_RE.search(line)
        if match:
            scenario = match.group(1)
            events.append({"kind": "begin", "t_us": None, "scenario": scenario})
            continue
        match = END_RE.search(line)
        if match:
            events.append({"kind": "end", "t_us": None, "scenario": match.group(1)})
    return events, scenario


def parse_bench_csv(lines) -> list[tuple[float, float, float]]:
    """Parse t_us,i_uA,v_mV. Strict: a malformed sample is never guessed."""
    reader = csv.DictReader(lines)
    if reader.fieldnames is None or not {"t_us", "i_uA", "v_mV"}.issubset(reader.fieldnames):
        raise ReportError("bench CSV must have header t_us,i_uA,v_mV")
    samples = []
    for number, row in enumerate(reader, start=2):
        try:
            samples.append(
                (float(row["t_us"]), float(row["i_uA"]), float(row["v_mV"]))
            )
        except (TypeError, ValueError) as error:
            raise ReportError(f"bench CSV line {number}: non-numeric sample") from error
    samples.sort(key=lambda sample: sample[0])
    for earlier, later in zip(samples, samples[1:]):
        if earlier[0] == later[0]:
            raise ReportError(f"bench CSV: duplicate t_us {earlier[0]}")
    return samples


def interpolate(samples: list[tuple[float, float, float]], t_us: float, field: int) -> float:
    """Linear interpolation; nearest sample is held outside the capture."""
    if not samples:
        raise ReportError("bench CSV has no samples")
    if t_us <= samples[0][0]:
        return samples[0][field]
    if t_us >= samples[-1][0]:
        return samples[-1][field]
    times = [sample[0] for sample in samples]
    index = bisect.bisect_left(times, t_us)
    left, right = samples[index - 1], samples[index]
    span = right[0] - left[0]
    if span == 0.0:
        return left[field]
    fraction = (t_us - left[0]) / span
    return left[field] + fraction * (right[field] - left[field])


def integrate_window(samples: list[tuple[float, float, float]], t0: float, t1: float):
    """Return (E_mWh, charge_uAs) over [t0,t1] by linear interpolation."""
    if t1 <= t0:
        return 0.0, 0.0
    cuts = [t0, t1]
    cuts.extend(sample[0] for sample in samples if t0 < sample[0] < t1)
    cuts.sort()
    energy = 0.0
    charge = 0.0
    for start, end in zip(cuts, cuts[1:]):
        midpoint = (start + end) / 2.0
        current = interpolate(samples, midpoint, 1)
        voltage = interpolate(samples, midpoint, 2)
        dt_ms = (end - start) / 1000.0
        energy += (voltage / 1000.0) * (current / 1000.0) * dt_ms / 3600000.0
        charge += current * (end - start)
    return energy, charge


def _round(value: float | None, places: int = 9) -> float | None:
    return None if value is None else round(value, places)


def build_report(
    rtt_lines=None,
    bench_lines=None,
    *,
    scenario: str | None = None,
    conditions: str = DEFAULT_CONDITIONS,
    calibration: dict | None = None,
    source_hashes: dict | None = None,
) -> dict:
    """Build a report. Missing inputs yield the null-valued schema."""
    metadata = schema_metadata(conditions)
    if calibration:
        metadata["calibration"].update(calibration)
    if source_hashes:
        metadata["source_hashes"].update(source_hashes)

    if rtt_lines is None or bench_lines is None:
        return metadata

    events, detected = parse_arachnid(rtt_lines)
    samples = parse_bench_csv(bench_lines)
    if not events or not samples:
        raise ReportError("both RTT markers and bench samples are required")

    scenario = scenario or detected or "unspecified"
    metadata["scenario_id"] = scenario
    calibration = metadata["calibration"]
    time_offset = float(calibration["time_offset_us"] or 0.0)
    time_gain = float(calibration["gain"] or 1.0)

    windows = {state: [] for state in STATES}
    previous: float | None = None
    first: float | None = None
    last: float | None = None
    for event in events:
        if event["kind"] == "begin":
            previous = (
                float(event["t_us"]) * time_gain + time_offset
                if event["t_us"] is not None
                else previous
            )
            continue
        if event["kind"] == "end":
            previous = None
            continue
        now = float(event["t_us"]) * time_gain + time_offset
        start = previous if previous is not None else now
        energy, charge = integrate_window(samples, start, now)
        windows[event["state"]].append(
            {
                "t0": start,
                "t1": now,
                "dt_us": now - start,
                "energy": energy,
                "charge": charge,
                "dwt_delta": event["dwt_delta"],
                "count": event["count"],
                "unit": event["unit"],
            }
        )
        previous = now
        first = now if first is None else first
        last = now

    metadata["capture_window_us"] = [first, last]
    rows = []
    for state, template in zip(STATES, metadata["rows"]):
        row = dict(template)
        if state in BLOCKED or not windows[state]:
            if state not in BLOCKED:
                row["notes"] = "no markers for this state; no bench-derived values"
            rows.append(row)
            continue

        group = windows[state]
        total_dt = sum(window["dt_us"] for window in group)
        total_energy = sum(window["energy"] for window in group)
        total_charge = sum(window["charge"] for window in group)
        rail_scale = metadata["calibration"]["rail_scale"]
        cell_ma = total_charge / total_dt / 1000.0 if total_dt > 0 else None
        row.update(
            {
                "repeat": len(group),
                "provenance": "measured",
                "mWh/min": _round(total_energy * 60_000_000.0 / total_dt) if total_dt > 0 else None,
                "mA_cell": _round(cell_ma),
                "mA_rail": _round(cell_ma * float(rail_scale)) if cell_ma is not None and rail_scale is not None else None,
                "mW": _round(total_energy * 3_600_000_000.0 / total_dt) if total_dt > 0 else None,
                "cycles": int(sum(window["dwt_delta"] for window in group)),
                "bytes/frames": int(
                    sum(window["count"] for window in group if window["unit"] in COUNT_UNITS)
                )
                if any(window["unit"] in COUNT_UNITS for window in group)
                else None,
                "notes": f"{len(group)} marker window(s); {total_dt:g} us; linear interpolation",
            }
        )
        rates = [
            window["energy"] * 60_000_000.0 / window["dt_us"]
            for window in group
            if window["dt_us"] > 0
        ]
        if len(rates) >= 2:
            mean = statistics.fmean(rates)
            margin = 1.96 * statistics.stdev(rates) / math.sqrt(len(rates))
            row["ci_low"] = _round(mean - margin)
            row["ci_high"] = _round(mean + margin)
        rows.append(row)
    metadata["rows"] = rows
    return metadata


def render_csv(report: dict) -> str:
    out = io.StringIO(newline="")
    writer = csv.writer(out, lineterminator="\n")
    writer.writerow(FIELDS)
    for row in report["rows"]:
        writer.writerow(["null" if row[name] is None else row[name] for name in FIELDS])
    return out.getvalue()


def render_json(report: dict) -> str:
    return json.dumps(report, indent=2, ensure_ascii=False) + "\n"


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--rtt", help="Arachnid NDJSON capture (PWRBEGIN/PWRM/PWREND lines)")
    parser.add_argument("--bench", help="Bench CSV with header t_us,i_uA,v_mV")
    parser.add_argument("--out-csv", default=str(REPO_ROOT / "docs" / "power_budget.csv"))
    parser.add_argument("--out-json", default=str(REPO_ROOT / "docs" / "power_budget.json"))
    parser.add_argument("--scenario", help="override the PWRBEGIN scenario id")
    parser.add_argument("--conditions", default=DEFAULT_CONDITIONS)
    parser.add_argument("--calibration-offset-us", type=float)
    parser.add_argument("--calibration-gain", type=float)
    parser.add_argument("--rail-scale", type=float)
    parser.add_argument("--calibration-source")
    parser.add_argument("--calibration-hash")
    args = parser.parse_args(argv)

    if (args.rtt is None) != (args.bench is None):
        parser.error("--rtt and --bench must be supplied together")

    rtt_bytes = _read_bytes(args.rtt)
    bench_bytes = _read_bytes(args.bench)
    calibration = {
        "time_offset_us": args.calibration_offset_us,
        "gain": args.calibration_gain,
        "rail_scale": args.rail_scale,
        "source": args.calibration_source,
        "source_hash": args.calibration_hash,
    }
    hashes = {
        "arachnid_ndjson": sha256_bytes(rtt_bytes) if rtt_bytes is not None else None,
        "bench_csv": sha256_bytes(bench_bytes) if bench_bytes is not None else None,
    }
    try:
        report = build_report(
            _lines(rtt_bytes),
            _lines(bench_bytes),
            scenario=args.scenario,
            conditions=args.conditions,
            calibration=calibration,
            source_hashes=hashes,
        )
    except (OSError, ReportError) as error:
        print(f"power_report: {error}", file=sys.stderr)
        return 2
    pathlib.Path(args.out_csv).write_text(render_csv(report), encoding="utf-8")
    pathlib.Path(args.out_json).write_text(render_json(report), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
