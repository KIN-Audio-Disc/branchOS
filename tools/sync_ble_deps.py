#!/usr/bin/env python3
"""Fetch the vendor-signed CM4 controller update scripts.

The BLE transport itself is now first-party source under
``ports/miniBLE/transport``; it is built from the repository and needs no
sparse checkout or patch chain. This tool only provisions the read-only J-Link
OTA scripts that an owner uses with ``make ble-controller-install``.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

REPOSITORY = "https://github.com/AmbiqAI/neuralSPOT.git"
REVISION = "9eb45d1d48017e5ce9cfc7249a4f6ecad4fd40f5"
SPARSE_PATHS = (
    "extern/AmbiqSuite/test3/tools/apollo330P_scripts/firmware_updates/cm4_ble_updates",
)
UPDATE_ROOT = "extern/AmbiqSuite/test3/tools/apollo330P_scripts/firmware_updates/cm4_ble_updates"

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


def update_scripts_present(destination: Path) -> bool:
    """Read-only proof that the pinned J-Link update scripts are present."""
    root = destination / UPDATE_ROOT
    return (root / "history.txt").is_file() and any(root.glob("ble_v1*/jlink-load_cm4_BLE_v1*.txt"))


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

    if args.check and not update_scripts_present(destination):
        print(f"update scripts missing: {destination}", file=sys.stderr)
        return 1

    print(f"Apollo510L controller update scripts ready: neuralSPOT {REVISION}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
