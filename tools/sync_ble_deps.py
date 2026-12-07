#!/usr/bin/env python3
"""Fetch and patch the public Apollo510L BLE transport snapshot."""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

REPOSITORY = "https://github.com/AmbiqAI/neuralSPOT.git"
REVISION = "9eb45d1d48017e5ce9cfc7249a4f6ecad4fd40f5"
SPARSE_PATHS = (
    "extern/AmbiqSuite/test3/CMSIS/ARM/Include",
    "extern/AmbiqSuite/test3/devices",
    "extern/AmbiqSuite/test3/src",
    "extern/AmbiqSuite/test3/third_party/open-amp",
    "extern/AmbiqSuite/test3/third_party/cordio/ble-host/sources/hci/ambiq/510L_radio",
    "extern/AmbiqSuite/test3/tools/apollo330P_scripts/firmware_updates/cm4_ble_updates",
)

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_DESTINATION = ROOT / "modules" / "neuralspot-ble-sdk"


def run(*args: str, cwd: Path = ROOT, capture: bool = False) -> str:
    result = subprocess.run(
        args,
        cwd=cwd,
        check=True,
        text=True,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.PIPE if capture else None,
    )
    return result.stdout.strip() if capture else ""


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true", help="only verify the dependency")
    parser.add_argument(
        "--destination",
        type=Path,
        default=DEFAULT_DESTINATION,
        help="checkout location (defaults to modules/neuralspot-ble-sdk)",
    )
    args = parser.parse_args()
    destination = args.destination.resolve()

    if not (destination / ".git").exists():
        if args.check:
            print(f"missing: {destination}", file=sys.stderr)
            return 1
        destination.parent.mkdir(parents=True, exist_ok=True)
        run("git", "clone", "--filter=blob:none", "--no-checkout", REPOSITORY, str(destination))

    head = run("git", "rev-parse", "HEAD", cwd=destination, capture=True)
    if head != REVISION:
        if args.check:
            print(f"wrong neuralSPOT revision: {head}", file=sys.stderr)
            return 1
        revision_present = (
            subprocess.run(
                ("git", "cat-file", "-e", f"{REVISION}^{{commit}}"),
                cwd=destination,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            ).returncode
            == 0
        )
        if not revision_present:
            run("git", "fetch", "--depth", "1", "origin", REVISION, cwd=destination)
        run("git", "sparse-checkout", "init", "--cone", cwd=destination)
        run("git", "sparse-checkout", "set", *SPARSE_PATHS, cwd=destination)
        run("git", "checkout", "--detach", REVISION, cwd=destination)
    else:
        run("git", "sparse-checkout", "init", "--cone", cwd=destination)
        run("git", "sparse-checkout", "set", *SPARSE_PATHS, cwd=destination)

    # No patch chain: the old patches/ble files were generated against a
    # different neuralSPOT snapshot and never applied to this pin. The sync
    # provisions the pinned snapshot verbatim; every git step above is fatal
    # on failure, so a clean clone cannot pass without the real checkout.
    print(f"Apollo510L BLE dependency ready: neuralSPOT {REVISION}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
