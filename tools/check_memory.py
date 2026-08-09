#!/usr/bin/env python3
"""Report firmware memory use and enforce project budgets.

Region-aware: classifies sections by their VMA so the DTCM (MCU_TCM) and
Shared SRAM (SHARED_SRAM) checks measure the real regions instead of
summing .data+.bss regardless of where the linker placed them.

Apollo510L memory regions (see vendor/linker/apollo510l_full.ld):
  MCU_TCM      0x20000000  length 245760
  SHARED_SRAM  0x20080000  length 1835008
"""

import argparse
import json
import pathlib
import subprocess

TCM_START = 0x20000000
TCM_END = 0x20080000  # SHARED_SRAM begins here
SHARED_START = 0x20080000


def parse_section_sizes(output):
    sizes = {}
    addresses = {}
    for line in output.splitlines():
        fields = line.split()
        if len(fields) >= 3 and fields[1].isdigit():
            name = fields[0]
            sizes[name] = sizes.get(name, 0) + int(fields[1])
            try:
                addresses[name] = int(fields[2], 0)
            except ValueError:
                pass
    return sizes, addresses


def section_sizes(size_tool, elf):
    output = subprocess.check_output([size_tool, "-A", str(elf)], text=True)
    return parse_section_sizes(output)


def region_total(sizes, addresses, region_start, region_end, exclude=()):
    """Sum sizes of sections whose VMA lies in [region_start, region_end)."""
    total = 0
    for name, addr in addresses.items():
        if name in exclude:
            continue
        if region_start <= addr < region_end:
            total += sizes.get(name, 0)
    return total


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
    sizes, addresses = section_sizes(args.size_tool, args.elf)
    binary_size = args.binary.stat().st_size

    check("MRAM image", binary_size, budgets["binary_bytes"])

    dtcm_static = region_total(sizes, addresses, TCM_START, TCM_END, exclude=(".stack", ".heap"))
    if "dtcm_static_bytes" in budgets:
        check("DTCM static (TCM)", dtcm_static, budgets["dtcm_static_bytes"])

    shared = region_total(sizes, addresses, SHARED_START, SHARED_START + 1835008)
    if "shared_sram_bytes" in budgets:
        check("Shared SRAM", shared, budgets["shared_sram_bytes"])
    else:
        print(f"Shared SRAM          {shared:8d} bytes used")

    if "stack_allocation_bytes" in budgets:
        check("Stack allocation", sizes.get(".stack", 0), budgets["stack_allocation_bytes"])
    print(f"Linker-managed heap  {sizes.get('.heap', 0):8d} bytes available")


if __name__ == "__main__":
    main()
