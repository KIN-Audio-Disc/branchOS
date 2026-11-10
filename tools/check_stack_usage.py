#!/usr/bin/env python3
"""Report GCC stack-usage records and enforce a per-frame budget.

Only functions present in the linked ELF are checked: --gc-sections drops
unreferenced single-file-library wrappers (e.g. dr_mp3's whole-file helpers),
which would otherwise dominate the .su records despite never being linked.
"""

import argparse
import json
import pathlib
import subprocess
import sys


def parse_record(line):
    location, size, qualifier = line.rstrip().rsplit("\t", 2)
    function = location.rsplit(":", 1)[-1]
    return function, int(size), qualifier


def linked_functions(elf):
    output = subprocess.check_output(["arm-none-eabi-nm", "--defined-only", str(elf)], text=True)
    functions = set()
    for line in output.splitlines():
        fields = line.split(None, 2)
        if len(fields) >= 3 and fields[2] not in ("b", "B", "d", "D", "r", "R"):
            functions.add(fields[2])
    return functions


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("build_dir", type=pathlib.Path)
    parser.add_argument("--budgets", type=pathlib.Path, required=True)
    parser.add_argument("--elf", type=pathlib.Path, required=True)
    args = parser.parse_args()

    budget = json.loads(args.budgets.read_text(encoding="utf-8"))["stack_frame_bytes"]
    live = linked_functions(args.elf)
    records = []
    for path in args.build_dir.rglob("*.su"):
        for line in path.read_text(encoding="utf-8").splitlines():
            if line.strip():
                function, size, qualifier = parse_record(line)
                if function in live:
                    records.append((size, function, qualifier, path))

    if not records:
        raise RuntimeError(f"no linked .su records found under {args.build_dir}")

    print(f"Largest linked stack frames (budget {budget} bytes):")
    for size, function, qualifier, _ in sorted(records, reverse=True)[:10]:
        print(f"  {size:5d}  {qualifier:16s}  {function}")

    dynamic = [record for record in records if "dynamic" in record[2]]
    oversized = [record for record in records if record[0] > budget]
    if dynamic:
        names = ", ".join(record[1] for record in dynamic)
        raise RuntimeError(f"unbounded dynamic stack usage: {names}")
    if oversized:
        names = ", ".join(f"{record[1]} ({record[0]})" for record in oversized)
        raise RuntimeError(f"stack-frame budget exceeded: {names}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
        print(f"[ERROR] {error}", file=sys.stderr)
        raise SystemExit(1) from error
