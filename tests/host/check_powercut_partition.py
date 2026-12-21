#!/usr/bin/env python3
"""Fast partition proof for the two `storage_powercut` CTest rows.

The exhaustive sweep was split by geometry, never by sample: one binary takes a
geometry index and sweeps every mutation op of that geometry. Each row appends a
machine-readable SUMMARY line; this row re-derives the complete cut-point set
from the same binary's `--counts` mode (one clean burst per geometry, no cut
replays) and proves:

  * the two rows are the two geometries of the old full test, no more, no less;
  * each row swept exactly its geometry's every program and every erase;
  * the union of the rows' swept counts is the union of all cut points;
  * neither row reduced BURST_RECORDS or MAX_OPS;
  * neither row failed an assertion.

It never re-runs the slow sweep, so it does not undo the parallelism win.
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

FIELD = re.compile(r'(\w+)=("[^"]*"|\S+)')
EXPECTED_BURST = 96
EXPECTED_MAX_OPS = 16384
EXPECTED_GEOMETRIES = 2


def fail(message: str) -> None:
    print(f"partition: FAIL {message}", file=sys.stderr)
    raise SystemExit(1)


def fields(line: str, prefix: str) -> dict[str, str] | None:
    if not line.startswith(prefix):
        return None
    out = {}
    for key, value in FIELD.findall(line[len(prefix) :]):
        out[key] = value.strip('"')
    return out


def run(binary: str, *args: str) -> list[str]:
    proc = subprocess.run([binary, *args], capture_output=True, text=True)
    if proc.returncode != 0:
        fail(f"{binary} {' '.join(args)} exited {proc.returncode}:\n{proc.stdout}\n{proc.stderr}")
    return proc.stdout.splitlines()


def as_int(record: dict[str, str], key: str, where: str) -> int:
    if key not in record:
        fail(f"{where}: missing {key}")
    try:
        return int(record[key], 10)
    except ValueError:
        fail(f"{where}: {key} is not an integer: {record[key]!r}")


def main(argv: list[str]) -> int:
    if len(argv) < 3:
        fail(f"usage: {argv[0]} <powercut-binary> <summary-for-index-0> [...]")
    binary, *summaries = argv[1:]

    listed = {}
    for line in run(binary, "--list"):
        record = fields(line, "powercut: GEOMETRY ")
        if record is None:
            continue
        index = as_int(record, "index", "--list")
        if index in listed:
            fail(f"--list: duplicate geometry index {index}")
        listed[index] = record
    if len(listed) != EXPECTED_GEOMETRIES or set(listed) != set(range(EXPECTED_GEOMETRIES)):
        fail(
            f"--list: expected geometry indices 0..{EXPECTED_GEOMETRIES - 1}, got {sorted(listed)}"
        )

    counted = {}
    for line in run(binary, "--counts"):
        record = fields(line, "powercut: COUNTS ")
        if record is None:
            continue
        index = as_int(record, "geometry", "--counts")
        if index in counted:
            fail(f"--counts: duplicate geometry {index}")
        counted[index] = record
    if set(counted) != set(listed):
        fail(f"--counts: geometries {sorted(counted)} differ from --list {sorted(listed)}")

    expected_ops = {}
    for index, record in sorted(counted.items()):
        where = f"--counts geometry {index}"
        if as_int(record, "available", where) != 1:
            fail(f"{where}: this build cannot serve the geometry; a row would skip it")
        if as_int(record, "burst", where) != EXPECTED_BURST:
            fail(f"{where}: BURST_RECORDS was reduced")
        if as_int(record, "max_ops", where) != EXPECTED_MAX_OPS:
            fail(f"{where}: MAX_OPS was reduced")
        ops = as_int(record, "ops", where)
        programs = as_int(record, "programs", where)
        erases = as_int(record, "erases", where)
        if ops <= 0 or programs + erases != ops:
            fail(f"{where}: {ops} cut points != {programs} programs + {erases} erases")
        expected_ops[index] = (ops, programs, erases)

    if len(summaries) != EXPECTED_GEOMETRIES:
        fail(f"expected {EXPECTED_GEOMETRIES} row summaries, got {len(summaries)}")

    swept_total = 0
    checks_total = 0
    for index, path in enumerate(summaries):
        where = f"row {index} summary {path}"
        try:
            lines = Path(path).read_text(encoding="utf-8").splitlines()
        except OSError as exc:
            fail(f"{where}: cannot read ({exc}); the row did not emit its proof")
        records = [r for line in lines if (r := fields(line, "powercut: SUMMARY ")) is not None]
        if len(records) != 1:
            fail(f"{where}: expected exactly one SUMMARY line, got {len(records)}")
        record = records[0]
        if as_int(record, "geometry", where) != index:
            fail(f"{where}: row emitted geometry {record['geometry']}")
        if as_int(record, "failures", where) != 0:
            fail(f"{where}: row failed assertions")
        if as_int(record, "burst", where) != EXPECTED_BURST:
            fail(f"{where}: BURST_RECORDS was reduced")
        if as_int(record, "max_ops", where) != EXPECTED_MAX_OPS:
            fail(f"{where}: MAX_OPS was reduced")

        swept = as_int(record, "swept", where)
        ops = as_int(record, "ops", where)
        programs = as_int(record, "programs", where)
        erases = as_int(record, "erases", where)
        checks = as_int(record, "checks", where)
        want_ops, want_programs, want_erases = expected_ops[index]
        if (ops, programs, erases) != (want_ops, want_programs, want_erases):
            fail(
                f"{where}: cut-point count {ops}/{programs}/{erases} != --counts "
                f"{want_ops}/{want_programs}/{want_erases}"
            )
        if swept != ops:
            fail(f"{where}: swept {swept} of {ops} cut points")
        if checks <= 0:
            fail(f"{where}: no assertions were emitted")
        swept_total += swept
        checks_total += checks

    all_ops = sum(ops for ops, _, _ in expected_ops.values())
    if swept_total != all_ops:
        fail(f"union swept {swept_total} cut points, the full test has {all_ops}")
    print(
        f"partition: OK rows={len(summaries)} geometries={sorted(listed)} "
        f"cut_points={swept_total}/{all_ops} checks={checks_total} "
        "(the two rows cover every geometry and every cut point of the old full test)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
