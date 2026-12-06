#!/usr/bin/env python3
"""Turn RTT power markers + a bench/PPK2 current trace into a power budget.

Inputs
  * Arachnid NDJSON: one JSON object per line with at least {ts,kind,line}.
    Only lines carrying the locked PWRBEGIN / PWRM / PWREND tokens are used.
  * Generic bench CSV (legacy): header t_us,i_uA,v_mV.
  * Nordic PPK2 CSV export: flexible header aliases, but units must be
    explicit. Comment lines before the CSV header are kept as instrument
    metadata (sample rate / averaging / range when present).

A PWRM marker names the state that ended at its stimer_us timestamp. Its
current window runs from the previous marker (or PWRBEGIN) to that timestamp.
Samples are interpolated linearly; outside the sampled range the nearest
sample is held. Each window's energy uses

    V = v_mV / 1000, I = i_uA / 1000, dt = dt_us / 1000
    E_mWh = sum(V * I * dt) / 3600000

No measured number is ever invented: rows without both marker and trace
evidence keep null values, blocked rows stay blocked even if a marker exists,
and the committed docs/power_budget.* are pure schemas (no inputs, no values).
Boost efficiency is derived only from a valid cell_emulation + rail pair with
a shared scenario id, firmware hash and decoded seconds.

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
    "hookup",
    "instrument",
    "source_kind",
    "supply_v",
    "state",
    "repeat",
    "provenance",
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
    "boost_efficiency_measured",
    "runtime_extrapolated_h",
    "notes",
)
PROVENANCES = ("measured", "derived", "datasheet", "estimated", "blocked")
HOOKUPS = ("cell_emulation", "rail", "unknown")
SOURCE_KINDS = ("ppk2", "generic")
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

# PPK2 header aliases. Only the name is flexible: the unit must be explicit
# in parentheses/brackets or as a name suffix. No unit is ever guessed.
PPK2_CHANNEL_ALIASES = {
    "t": "time",
    "time": "time",
    "timestamp": "time",
    "elapsed": "time",
    "elapsed time": "time",
    "sample time": "time",
    "i": "current",
    "current": "current",
    "amps": "current",
    "amperes": "current",
    "v": "voltage",
    "voltage": "voltage",
    "v out": "voltage",
    "voltage out": "voltage",
    "v supply": "voltage",
    "supply voltage": "voltage",
}
PPK2_UNIT_FACTORS = {
    "time": {
        "s": 1_000_000.0,
        "sec": 1_000_000.0,
        "secs": 1_000_000.0,
        "second": 1_000_000.0,
        "seconds": 1_000_000.0,
        "ms": 1_000.0,
        "us": 1.0,
        "µs": 1.0,
        "usec": 1.0,
        "ns": 0.001,
    },
    "current": {
        "ua": 1.0,
        "µa": 1.0,
        "ma": 1_000.0,
        "a": 1_000_000.0,
        "amp": 1_000_000.0,
        "amps": 1_000_000.0,
    },
    "voltage": {"v": 1_000.0, "volt": 1_000.0, "volts": 1_000.0, "mv": 1.0},
}
PPK2_ALL_UNITS = {token for factors in PPK2_UNIT_FACTORS.values() for token in factors}
PPK2_CHANNEL_TO_CANONICAL = {"time": "us", "current": "uA", "voltage": "mV"}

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
DEFAULT_RAIL_SUPPLY_V = 1.8  # owner-declared hookup setting, never a measurement
PAIR_SECONDS_ABS_TOL = 0.5
PAIR_SECONDS_REL_TOL = 0.005

MARK_RE = re.compile(r"\bPWRM\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+([A-Za-z]+)")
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
    row["hookup"] = "unknown"
    row["instrument"] = None
    row["source_kind"] = "generic"
    row["state"] = state
    row["repeat"] = None
    row["provenance"] = "blocked" if state in BLOCKED else "estimated"
    row["notes"] = BLOCKED.get(state, "schema only; no bench capture")
    return row


def schema_rows(conditions: str = DEFAULT_CONDITIONS) -> list[dict]:
    return [empty_row(state, conditions) for state in STATES]


def schema_metadata(conditions: str = DEFAULT_CONDITIONS) -> dict:
    return {
        "schema_version": 2,
        "target": TARGET,
        "conditions": conditions,
        "hookup": "unknown",
        "instrument": None,
        "source_kind": "generic",
        "supply_v": None,
        "firmware_hash": None,
        "decoded_seconds": None,
        "cell_capacity_mah": None,
        "runtime_extrapolated_h": None,
        "boost_efficiency_measured": None,
        "paired_run": {
            "valid": False,
            "reason": "no paired run",
            "scenario_id": None,
            "firmware_hash": None,
            "decoded_seconds": None,
            "cell_hook": None,
            "rail_hook": None,
        },
        "totals": {
            "energy_mwh": None,
            "duration_us": None,
            "charge_uas": None,
            "mean_v": None,
            "mean_ma": None,
            "mean_mw": None,
        },
        "units": {
            "t_us": "microseconds",
            "i_uA": "microamps",
            "v_mV": "millivolts",
            "stimer_us": "DWT-derived microseconds from src/as_timing.h",
            "dwt_delta": "raw DWT cycles across the measured call",
            "mWh/min": "milliwatt-hours normalised to one minute of active window",
            "mA_cell": "legacy alias of cell_ma",
            "mA_rail": "legacy alias of rail_ma",
            "cell_ma": "average cell-terminal current over the capture window",
            "rail_ma": "average 1.8 V system-rail current over the capture window",
            "supply_v": "declared PPK2 supply voltage for this hookup",
            "boost_efficiency_measured": "rail mean mW / cell mean mW for a valid pair only",
            "runtime_extrapolated_h": "cell_capacity_mah / measured cell_ma; null without capacity",
        },
        "integration": "V=v_mV/1000; I=i_uA/1000; dt=dt_us/1000; E_mWh=sum(V*I*dt)/3600000",
        "window_rule": "each PWRM owns the interval since the previous marker or PWRBEGIN",
        "source_hashes": {
            "arachnid_ndjson": None,
            "bench_csv": None,
            "ppk2_csv": None,
            "pair_arachnid_ndjson": None,
            "pair_ppk2_csv": None,
            "pair_bench_csv": None,
        },
        "calibration": {
            "time_offset_us": None,
            "gain": None,
            "rail_scale": None,
            "source": None,
            "source_hash": None,
        },
        "ppk2_metadata": {
            "instrument": None,
            "export_header": None,
            "header": None,
            "units": None,
            "sample_rate_hz": None,
            "averaging": None,
            "range": None,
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
            samples.append((float(row["t_us"]), float(row["i_uA"]), float(row["v_mV"])))
        except (TypeError, ValueError) as error:
            raise ReportError(f"bench CSV line {number}: non-numeric sample") from error
    _validate_samples(samples, "bench CSV")
    return samples


def _validate_samples(samples, label: str) -> None:
    samples.sort(key=lambda sample: sample[0])
    if not all(math.isfinite(value) for sample in samples for value in sample):
        raise ReportError(f"{label}: non-finite sample")
    for earlier, later in zip(samples, samples[1:], strict=False):
        if earlier[0] == later[0]:
            raise ReportError(f"{label}: duplicate timestamp {earlier[0]}")


def _unit_token(raw: str) -> str:
    token = raw.strip().lower().replace("μ", "µ")
    token = token.strip(" .,;:")
    return token


def _decode_header_cell(cell: str, column: int):
    """Return (channel, canonical_unit, factor) or raise on ambiguity."""
    raw = cell.strip().lower().replace("μ", "µ")
    bracketed = re.findall(r"\(([^)]*)\)|\[([^\]]*)\]", raw)
    explicit = [_unit_token(part) for pair in bracketed for part in pair if part.strip()]
    remainder = re.sub(r"\([^)]*\)|\[[^\]]*\]", " ", raw)
    remainder = remainder.replace("_", " ").replace("-", " ").replace("/", " ")
    words = re.findall(r"[a-zµ]+", remainder)
    suffix = words[-1] if words else None
    if suffix in PPK2_ALL_UNITS:
        # A suffix unit is stripped only when the remainder is still a known
        # alias. `V [V]` keeps `v` as the alias, while `t_us` strips `us`.
        stripped = " ".join(words[:-1])
        if not explicit or PPK2_CHANNEL_ALIASES.get(stripped):
            explicit.append(suffix)
            words = words[:-1]
    base = " ".join(words)
    channel = PPK2_CHANNEL_ALIASES.get(base)
    if channel is None:
        raise ReportError(f"PPK2 column {column + 1}: unsupported header alias {cell!r}")
    if not explicit:
        raise ReportError(
            f"PPK2 column {column + 1}: unit is ambiguous for {cell!r}; use an explicit unit"
        )
    factors = PPK2_UNIT_FACTORS[channel]
    distinct = set(explicit)
    if any(token not in factors for token in distinct):
        raise ReportError(
            f"PPK2 column {column + 1}: unit {sorted(distinct)} is not valid for {channel}"
        )
    if len(distinct) != 1:
        raise ReportError(f"PPK2 column {column + 1}: conflicting units {sorted(distinct)}")
    unit = distinct.pop()
    return channel, PPK2_CHANNEL_TO_CANONICAL[channel], factors[unit]


def _parse_ppk2_metadata(prefix: list[str], header: str) -> dict:
    text = "\n".join(prefix + [header])
    sample_rate_hz = None
    averaging = None
    range_raw = None
    for line in prefix:
        match = re.search(
            r"sample\s*rate\s*[:=]?\s*([0-9]+(?:\.[0-9]+)?)\s*(k?hz|ks?/s|samples?/s|sps)?",
            line,
            re.I,
        )
        if match:
            sample_rate_hz = float(match.group(1))
            if (match.group(2) or "").lower().startswith("k"):
                sample_rate_hz *= 1000.0
        match = re.search(r"averag(?:e|ing)\s*[:=]?\s*(\d+)", line, re.I)
        if match:
            averaging = int(match.group(1))
        match = re.search(r"range\s*[:=]?\s*([0-9]+(?:\.[0-9]+)?)\s*(ua|µa|ma|a)\b", line, re.I)
        if match:
            range_raw = f"{float(match.group(1)):g} {_unit_token(match.group(2))}"
    return {
        "instrument": "PPK2" if re.search(r"\bppk2\b", text, re.I) else "PPK2 (declared)",
        "export_header": "\n".join(prefix) if prefix else None,
        "header": header,
        "sample_rate_hz": sample_rate_hz,
        "averaging": averaging,
        "range": range_raw,
    }


def parse_ppk2_csv(lines) -> dict:
    """Parse a Nordic PPK2 CSV export into canonical us/uA/mV samples.

    Header names are flexible; explicit units are mandatory. Comment lines
    before the header are retained as instrument metadata.
    """
    rows = list(lines)
    prefix: list[str] = []
    index = 0
    while index < len(rows) and (
        not rows[index].strip() or rows[index].lstrip().startswith(("#", "//", ";"))
    ):
        if rows[index].strip():
            prefix.append(rows[index].strip())
        index += 1
    if index >= len(rows):
        raise ReportError("PPK2 CSV has no header row")
    header = rows[index].strip()
    columns = next(csv.reader([header]))
    if len(columns) < 3:
        raise ReportError("PPK2 CSV needs timestamp, current and voltage columns")
    channels = {}
    factors = {}
    units = {}
    for position, cell in enumerate(columns):
        channel, canonical, factor = _decode_header_cell(cell, position)
        if channel in channels:
            raise ReportError(f"PPK2 CSV: duplicate {channel} column")
        channels[channel] = position
        factors[channel] = factor
        units[channel] = canonical
    if set(channels) != {"time", "current", "voltage"}:
        raise ReportError("PPK2 CSV needs one timestamp, one current and one voltage column")

    samples = []
    for number, raw in enumerate(rows[index + 1 :], start=index + 2):
        if not raw.strip():
            continue
        fields = next(csv.reader([raw]))
        try:
            samples.append(
                (
                    float(fields[channels["time"]]) * factors["time"],
                    float(fields[channels["current"]]) * factors["current"],
                    float(fields[channels["voltage"]]) * factors["voltage"],
                )
            )
        except (IndexError, TypeError, ValueError) as error:
            raise ReportError(f"PPK2 CSV line {number}: non-numeric sample") from error
    _validate_samples(samples, "PPK2 CSV")
    if not samples:
        raise ReportError("PPK2 CSV has no samples")
    metadata = _parse_ppk2_metadata(prefix, header)
    metadata["units"] = units
    return {"metadata": metadata, "samples": samples}


def ppk2_to_bench_lines(samples) -> list[str]:
    """Canonicalise parsed PPK2 samples for the shared integration path."""
    lines = ["t_us,i_uA,v_mV"]
    for t_us, i_uA, v_mV in samples:
        lines.append(f"{t_us:.12g},{i_uA:.12g},{v_mV:.12g}")
    return lines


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
    for start, end in zip(cuts, cuts[1:], strict=False):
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
    source_kind: str = "generic",
    hookup: str = "unknown",
    instrument: str | None = None,
    supply_v: float | None = None,
    ppk2_metadata: dict | None = None,
    cell_capacity_mah: float | None = None,
    firmware_hash: str | None = None,
    decoded_seconds: float | None = None,
) -> dict:
    """Build a report. Missing inputs yield the null-valued schema."""
    if source_kind not in SOURCE_KINDS:
        raise ReportError(f"unknown source_kind {source_kind!r}")
    if hookup not in HOOKUPS:
        raise ReportError(f"unknown hookup {hookup!r}")
    metadata = schema_metadata(conditions)
    metadata.update(
        {
            "hookup": hookup,
            "instrument": instrument,
            "source_kind": source_kind,
            "supply_v": supply_v,
            "firmware_hash": firmware_hook_hash(firmware_hash),
            "decoded_seconds": decoded_seconds,
            "cell_capacity_mah": cell_capacity_mah,
        }
    )
    if ppk2_metadata:
        metadata["ppk2_metadata"].update(ppk2_metadata)
    if calibration:
        metadata["calibration"].update(calibration)
    if source_hashes:
        metadata["source_hashes"].update(source_hashes)
    for row in metadata["rows"]:
        row["hookup"] = hookup
        row["instrument"] = instrument
        row["source_kind"] = source_kind
        row["supply_v"] = supply_v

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
    if first is not None and last > first:
        energy, charge = integrate_window(samples, first, last)
        duration = last - first
        mean_ma = charge / duration / 1000.0
        voltage_cuts = [first, last]
        voltage_cuts.extend(s[0] for s in samples if first < s[0] < last)
        voltage_cuts.sort()
        weighted_v = 0.0
        for start, end in zip(voltage_cuts, voltage_cuts[1:], strict=False):
            weighted_v += interpolate(samples, (start + end) / 2.0, 2) * (end - start)
        mean_voltage = weighted_v / duration
        metadata["totals"] = {
            "energy_mwh": _round(energy),
            "duration_us": _round(duration, 3),
            "charge_uas": _round(charge),
            "mean_v": _round(mean_voltage),
            "mean_ma": _round(mean_ma),
            "mean_mw": _round(energy * 3_600_000_000.0 / duration),
        }
        if metadata["supply_v"] is None:
            metadata["supply_v"] = _round(mean_voltage)
        if hookup == "rail" and calibration.get("rail_scale") is None and source_kind == "ppk2":
            metadata["supply_v"] = DEFAULT_RAIL_SUPPLY_V
        if hookup == "cell_emulation" and cell_capacity_mah is not None and mean_ma > 0:
            metadata["runtime_extrapolated_h"] = _round(float(cell_capacity_mah) / mean_ma)
    else:
        if hookup == "rail" and source_kind == "ppk2" and metadata["supply_v"] is None:
            metadata["supply_v"] = DEFAULT_RAIL_SUPPLY_V

    rows = []
    for state, template in zip(STATES, metadata["rows"], strict=False):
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
        raw_ma = total_charge / total_dt / 1000.0 if total_dt > 0 else None
        cell_ma = raw_ma if hookup == "cell_emulation" else None
        rail_ma = raw_ma if hookup == "rail" else None
        row.update(
            {
                "repeat": len(group),
                "provenance": "measured",
                "mWh/min": _round(total_energy * 60_000_000.0 / total_dt) if total_dt > 0 else None,
                "mA_cell": _round(raw_ma) if source_kind == "generic" else _round(cell_ma),
                "mA_rail": _round(raw_ma * float(rail_scale))
                if source_kind == "generic" and rail_scale is not None
                else _round(rail_ma),
                "cell_ma": _round(cell_ma),
                "rail_ma": _round(rail_ma),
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
        if hookup == "cell_emulation":
            row["runtime_extrapolated_h"] = metadata["runtime_extrapolated_h"]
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


def firmware_hook_hash(value: str | None) -> str | None:
    """Normalise a firmware hash for identity comparison; null stays null."""
    if value is None:
        return None
    text = value.strip()
    if not text:
        return None
    return text.lower()


def link_paired_runs(
    cell_report: dict | None,
    rail_report: dict | None,
    *,
    scenario_id: str | None = None,
    firmware_hash: str | None = None,
    decoded_seconds: float | None = None,
) -> dict:
    """Link two captures; efficiency exists only if every identity matches."""
    pair = {
        "valid": False,
        "reason": "no paired run",
        "scenario_id": scenario_id,
        "firmware_hash": firmware_hook_hash(firmware_hash),
        "decoded_seconds": decoded_seconds,
        "cell_hook": None,
        "rail_hook": None,
        "boost_efficiency_measured": None,
    }
    if cell_report is None or rail_report is None:
        pair["reason"] = "cell_emulation and rail captures are both required"
        return pair
    pair["scenario_id"] = scenario_id or cell_report["scenario_id"]
    pair["firmware_hash"] = firmware_hook_hash(firmware_hash or cell_report["firmware_hash"])
    pair["decoded_seconds"] = (
        decoded_seconds if decoded_seconds is not None else cell_report["decoded_seconds"]
    )
    pair["cell_hook"] = cell_report["hookup"]
    pair["rail_hook"] = rail_report["hookup"]
    reasons = []
    if cell_report["hookup"] != "cell_emulation":
        reasons.append("cell capture is not cell_emulation")
    if rail_report["hookup"] != "rail":
        reasons.append("rail capture is not rail")
    for label, report in (("cell", cell_report), ("rail", rail_report)):
        if not report["scenario_id"] or report["scenario_id"] == "unspecified":
            reasons.append(f"{label} scenario_id is missing")
        elif report["scenario_id"] != pair["scenario_id"]:
            reasons.append(f"{label} scenario_id differs")
        if not report["firmware_hash"]:
            reasons.append(f"{label} firmware_hash is missing")
        elif report["firmware_hash"] != pair["firmware_hash"]:
            reasons.append(f"{label} firmware_hash differs")
        if report["decoded_seconds"] is None:
            reasons.append(f"{label} decoded_seconds is missing")
        elif pair["decoded_seconds"] is None:
            reasons.append("paired decoded_seconds is missing")
        elif abs(report["decoded_seconds"] - pair["decoded_seconds"]) > (
            PAIR_SECONDS_ABS_TOL + PAIR_SECONDS_REL_TOL * abs(pair["decoded_seconds"])
        ):
            reasons.append(f"{label} decoded_seconds differs")
    for label, report in (("cell", cell_report), ("rail", rail_report)):
        if report["totals"]["mean_mw"] is None or report["totals"]["mean_mw"] <= 0:
            reasons.append(f"{label} capture has no measured mean power")
    if reasons:
        pair["reason"] = "; ".join(reasons)
        return pair

    cell_mw = cell_report["totals"]["mean_mw"]
    rail_mw = rail_report["totals"]["mean_mw"]
    efficiency = _round(rail_mw / cell_mw)
    if efficiency is None or not 0.0 <= efficiency <= 1.0:
        pair["reason"] = "derived efficiency is outside [0,1]; pair rejected"
        return pair
    pair["valid"] = True
    pair["reason"] = "shared scenario, firmware hash and decoded seconds"
    pair["boost_efficiency_measured"] = efficiency
    return pair


def apply_pair(report: dict, pair: dict) -> dict:
    """Attach a pair result; null efficiency unless the link was valid."""
    report["paired_run"] = dict(pair)
    efficiency = pair["boost_efficiency_measured"] if pair["valid"] else None
    report["boost_efficiency_measured"] = efficiency
    for row in report["rows"]:
        row["boost_efficiency_measured"] = (
            efficiency if efficiency is not None and row["provenance"] == "measured" else None
        )
    return report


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
    parser.add_argument("--bench", help="Generic bench CSV with header t_us,i_uA,v_mV")
    parser.add_argument("--ppk2", help="Nordic PPK2 CSV export (explicit units required)")
    parser.add_argument("--hookup", choices=HOOKUPS, default="unknown")
    parser.add_argument("--supply-v", type=float)
    parser.add_argument("--firmware-hash", help="firmware identity for paired-run linking")
    parser.add_argument("--decoded-seconds", type=float)
    parser.add_argument("--cell-capacity-mah", type=float)
    parser.add_argument("--pair-rtt", help="second capture's Arachnid NDJSON")
    parser.add_argument("--pair-ppk2", help="second capture's PPK2 CSV export")
    parser.add_argument("--pair-bench", help="second capture's generic bench CSV")
    parser.add_argument("--pair-hookup", choices=HOOKUPS)
    parser.add_argument("--pair-firmware-hash")
    parser.add_argument("--pair-decoded-seconds", type=float)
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

    trace_path = args.ppk2 or args.bench
    if args.ppk2 and args.bench:
        parser.error("--ppk2 and --bench are mutually exclusive")
    if (args.rtt is None) != (trace_path is None):
        parser.error("--rtt must be supplied with either --bench or --ppk2")
    pair_trace = args.pair_ppk2 or args.pair_bench
    if args.pair_ppk2 and args.pair_bench:
        parser.error("--pair-ppk2 and --pair-bench are mutually exclusive")
    pair_requested = any(
        value is not None
        for value in (
            args.pair_rtt,
            args.pair_ppk2,
            args.pair_bench,
            args.pair_hookup,
            args.pair_firmware_hash,
            args.pair_decoded_seconds,
        )
    )
    if pair_requested and not (
        args.pair_rtt
        and pair_trace
        and args.pair_hookup
        and args.pair_firmware_hash
        and args.pair_decoded_seconds is not None
    ):
        parser.error(
            "paired runs need --pair-rtt, one of --pair-ppk2/--pair-bench, "
            "--pair-hookup, --pair-firmware-hash and --pair-decoded-seconds"
        )
    if pair_requested and trace_path is None:
        parser.error("paired runs need a primary trace too")

    rtt_bytes = _read_bytes(args.rtt)
    trace_bytes = _read_bytes(trace_path)
    calibration = {
        "time_offset_us": args.calibration_offset_us,
        "gain": args.calibration_gain,
        "rail_scale": args.rail_scale,
        "source": args.calibration_source,
        "source_hash": args.calibration_hash,
    }
    hashes = {
        "arachnid_ndjson": sha256_bytes(rtt_bytes) if rtt_bytes is not None else None,
        "bench_csv": (
            sha256_bytes(trace_bytes)
            if trace_path == args.bench and trace_bytes is not None
            else None
        ),
        "ppk2_csv": (
            sha256_bytes(trace_bytes)
            if trace_path == args.ppk2 and trace_bytes is not None
            else None
        ),
    }
    source_kind = "ppk2" if args.ppk2 else "generic"
    instrument = "PPK2" if args.ppk2 else None
    ppk2_metadata = None
    trace_lines = _lines(trace_bytes)
    if args.ppk2 and trace_lines is not None:
        try:
            parsed = parse_ppk2_csv(trace_lines)
        except ReportError as error:
            print(f"power_report: {error}", file=sys.stderr)
            return 2
        ppk2_metadata = parsed["metadata"]
        trace_lines = ppk2_to_bench_lines(parsed["samples"])

    try:
        report = build_report(
            _lines(rtt_bytes),
            trace_lines,
            scenario=args.scenario,
            conditions=args.conditions,
            calibration=calibration,
            source_hashes=hashes,
            source_kind=source_kind,
            hookup=args.hookup,
            instrument=instrument,
            supply_v=args.supply_v,
            ppk2_metadata=ppk2_metadata,
            cell_capacity_mah=args.cell_capacity_mah,
            firmware_hash=args.firmware_hash,
            decoded_seconds=args.decoded_seconds,
        )
        if pair_requested:
            pair_rtt_bytes = _read_bytes(args.pair_rtt)
            pair_trace_bytes = _read_bytes(pair_trace)
            pair_hashes = {
                "arachnid_ndjson": sha256_bytes(pair_rtt_bytes),
                "bench_csv": sha256_bytes(pair_trace_bytes)
                if pair_trace == args.pair_bench
                else None,
                "ppk2_csv": sha256_bytes(pair_trace_bytes)
                if pair_trace == args.pair_ppk2
                else None,
            }
            pair_lines = _lines(pair_trace_bytes)
            pair_ppk2_metadata = None
            if args.pair_ppk2 and pair_lines is not None:
                parsed_pair = parse_ppk2_csv(pair_lines)
                pair_ppk2_metadata = parsed_pair["metadata"]
                pair_lines = ppk2_to_bench_lines(parsed_pair["samples"])
            pair_report = build_report(
                _lines(pair_rtt_bytes),
                pair_lines,
                conditions=args.conditions,
                calibration=calibration,
                source_hashes=pair_hashes,
                source_kind="ppk2" if args.pair_ppk2 else "generic",
                hookup=args.pair_hookup,
                instrument="PPK2" if args.pair_ppk2 else None,
                supply_v=args.supply_v,
                ppk2_metadata=pair_ppk2_metadata,
                cell_capacity_mah=args.cell_capacity_mah,
                firmware_hash=args.pair_firmware_hash,
                decoded_seconds=args.pair_decoded_seconds,
            )
            report["source_hashes"]["pair_arachnid_ndjson"] = pair_hashes["arachnid_ndjson"]
            report["source_hashes"]["pair_ppk2_csv"] = pair_hashes["ppk2_csv"]
            report["source_hashes"]["pair_bench_csv"] = pair_hashes["bench_csv"]
            if args.hookup == "cell_emulation":
                cell_report, rail_report = report, pair_report
            else:
                cell_report, rail_report = pair_report, report
            pair = link_paired_runs(
                cell_report,
                rail_report,
                firmware_hash=args.firmware_hash,
                decoded_seconds=args.decoded_seconds,
            )
            apply_pair(report, pair)
    except (OSError, ReportError) as error:
        print(f"power_report: {error}", file=sys.stderr)
        return 2
    pathlib.Path(args.out_csv).write_text(render_csv(report), encoding="utf-8")
    pathlib.Path(args.out_json).write_text(render_json(report), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
