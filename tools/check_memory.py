#!/usr/bin/env python3
"""Report firmware memory use and enforce project budgets."""

import argparse
import json
import pathlib
import subprocess


def parse_section_sizes(output):
    sizes = {}
    for line in output.splitlines():
        fields = line.split()
        if len(fields) == 3 and fields[1].isdigit():
            sizes[fields[0]] = sizes.get(fields[0], 0) + int(fields[1])
    return sizes


def section_sizes(size_tool, elf):
    output = subprocess.check_output([size_tool, "-A", str(elf)], text=True)
    return parse_section_sizes(output)


def check(name, used, limit):
    percentage = 100.0 * used / limit
    print(f"{name:20s} {used:8d} / {limit:8d} bytes ({percentage:5.1f}%)")
    if used > limit:
        raise RuntimeError(f"{name} exceeds its budget by {used - limit} bytes")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("elf", type=pathlib.Path)
    parser.add_argument("binary", type=pathlib.Path)
    parser.add_argument(
        "--budgets",
        type=pathlib.Path,
        default=pathlib.Path("config/memory-budgets.json"),
    )
    parser.add_argument("--size-tool", default="arm-none-eabi-size")
    args = parser.parse_args()

    budgets = json.loads(args.budgets.read_text(encoding="utf-8"))
    sections = section_sizes(args.size_tool, args.elf)
    binary_size = args.binary.stat().st_size
    dtcm_static = sum(sections.get(name, 0) for name in (".dtcm_text", ".stack", ".data", ".bss"))

    check("MRAM image", binary_size, budgets["binary_bytes"])
    check("DTCM static", dtcm_static, budgets["dtcm_static_bytes"])
    check(
        "Stack allocation",
        sections.get(".stack", 0),
        budgets["stack_allocation_bytes"],
    )
    print(f"Linker-managed heap  {sections.get('.heap', 0):8d} bytes available")


if __name__ == "__main__":
    main()
