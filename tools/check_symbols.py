#!/usr/bin/env python3
"""Prove that the claims about the firmware image are true of the ELF.

Why this exists
---------------
Twice in one week this repository passed its own gates while the image contained
none of the code a claim referred to:

  * ``src/catalog_mount.c`` was listed in the host test target and in no firmware
    target, so ``test_catalog_mount`` passed while ``nm`` on the ELF found zero
    catalog symbols;
  * the AIC3204/I2S work landed as a register table plus a ring state machine that
    only host fakes implement, so ``am_hal_i2s`` never reached the image at all.

Neither was a test failure. Both were invisible because ``make test`` never links
the image and no gate ever asked what the linker kept. This check asks.

Two directions, because drift is not one-directional
----------------------------------------------------
``required``     symbols that MUST be present. A subsystem is not integrated
                 until ``nm`` says so, and adding one here is a reviewable line
                 rather than a claim in prose.
``known_absent`` symbols that are documented as NOT integrated yet. If one
                 appears, the manifest is stale in the *good* direction and this
                 check fails until somebody removes the entry — so a gap cannot
                 close silently and a document cannot keep claiming it.

A missing ELF is a FAILURE, never a skip: a gate that passes when nothing was
built is worse than no gate.
"""

import argparse
import json
import pathlib
import subprocess
import sys

_DEFAULT_MANIFEST = pathlib.Path(__file__).resolve().parent.parent / "config" / "image-symbols.json"


def read_symbols(nm_tool, elf):
    """Return the set of defined symbol names in the ELF."""
    output = subprocess.check_output([nm_tool, "--defined-only", str(elf)], text=True)
    names = set()
    for line in output.splitlines():
        fields = line.split()
        if len(fields) >= 3:
            names.add(fields[2])
        elif len(fields) == 2:  # "U name"-style never appears with --defined-only
            names.add(fields[1])
    return names


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", help="linked firmware ELF")
    parser.add_argument(
        "--manifest",
        default=str(_DEFAULT_MANIFEST),
        help="symbol manifest (default: config/image-symbols.json)",
    )
    parser.add_argument("--nm", default="arm-none-eabi-nm", help="nm tool")
    args = parser.parse_args()

    elf = pathlib.Path(args.elf)
    if not elf.is_file():
        print(
            f"ERROR image-symbols: {elf} does not exist — nothing was built, so nothing is proven",
            file=sys.stderr,
        )
        return 1

    manifest = json.loads(pathlib.Path(args.manifest).read_text())
    required = manifest.get("required", {})
    known_absent = manifest.get("known_absent", {})

    try:
        present = read_symbols(args.nm, elf)
    except FileNotFoundError:
        print(f"ERROR image-symbols: nm tool not found: {args.nm}", file=sys.stderr)
        return 1
    except subprocess.CalledProcessError as exc:
        print(f"ERROR image-symbols: nm failed on {elf}: {exc}", file=sys.stderr)
        return 1

    failures = []
    for symbol, reason in required.items():
        if symbol not in present:
            failures.append(
                f"required symbol ABSENT from the image: {symbol}\n    why it matters: {reason}"
            )

    for symbol, reason in known_absent.items():
        if symbol in present:
            failures.append(
                f"symbol PRESENT but recorded as not integrated: {symbol}\n"
                f"    recorded reason: {reason}\n"
                "    the gap has closed — remove the entry from config/image-symbols.json "
                "and update the documentation that still describes it as missing"
            )

    if failures:
        print("IMAGE SYMBOL CHECK FAILED", file=sys.stderr)
        for failure in failures:
            print(f"  - {failure}", file=sys.stderr)
        return 1

    print(
        f"IMAGE SYMBOL CHECK OK: {len(required)} required symbol(s) present, "
        f"{len(known_absent)} recorded gap(s) still absent, "
        f"{len(present)} symbol(s) defined in {elf.name}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
