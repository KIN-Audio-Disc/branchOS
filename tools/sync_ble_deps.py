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
PATCHES = (
    ROOT / "patches" / "ble" / "neuralspot-ap510l-baremetal.patch",
    ROOT / "patches" / "ble" / "neuralspot-ap510l-hci-diagnostics.patch",
    ROOT / "patches" / "ble" / "neuralspot-ap510l-v1p3-nvds.patch",
)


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


def patches_applied(destination: Path) -> bool:
    radio = (destination / "extern/AmbiqSuite/test3/src/am_devices_510L_radio.c").read_text()
    alloc = (
        destination
        / "extern/AmbiqSuite/test3/third_party/open-amp/libmetal/lib/system/freertos/alloc.h"
    ).read_text()
    return (
        "void am_devices_510L_radio_poll(void)" in radio
        and "__atomic_exchange_n(&g_bIpcMboxPending" in radio
        and "am_devices_510L_radio_work_pending(void)" in radio
        and "g_ap510_hci_tx_count" in (
            destination
            / "extern/AmbiqSuite/test3/third_party/cordio/ble-host/sources/hci/ambiq/"
            "510L_radio/hci_drv_510L_radio.c"
        ).read_text()
        and "NVDS_PARAMETER_BD_ADDRESS" in (
            destination
            / "extern/AmbiqSuite/test3/third_party/cordio/ble-host/sources/hci/ambiq/"
            "510L_radio/hci_drv_510L_radio.c"
        ).read_text()
        and "IPC mailbox notify failed" in (
            destination
            / "extern/AmbiqSuite/test3/src/am_devices_510L_radio.c"
        ).read_text()
        and "VIRTIO_ROLE_IS_DRIVER(rvdev->vdev)" in (
            destination
            / "extern/AmbiqSuite/test3/third_party/open-amp/apps/ipc_service/"
            "backends/ipc_rpmsg_static_vrings.c"
        ).read_text()
        and "volatile bool peer_bound;" in (
            destination
            / "extern/AmbiqSuite/test3/third_party/open-amp/apps/ipc_service/"
            "include/ipc/ipc_rpmsg.h"
        ).read_text()
        and "return malloc(size);" in alloc
    )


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

    if not patches_applied(destination):
        if args.check:
            print("Apollo510L bare-metal patches are not applied", file=sys.stderr)
            return 1
        for patch in PATCHES:
            run("git", "apply", "--check", str(patch), cwd=destination)
            run("git", "apply", str(patch), cwd=destination)

    forbidden_files = (
        "extern/AmbiqSuite/test3/src/am_devices_510L_radio.c",
        "extern/AmbiqSuite/test3/third_party/open-amp/libmetal/lib/system/freertos/alloc.h",
        "extern/AmbiqSuite/test3/third_party/open-amp/libmetal/lib/system/freertos/mutex.h",
        "extern/AmbiqSuite/test3/third_party/open-amp/libmetal/lib/system/freertos/sleep.h",
    )
    offenders = [
        path for path in forbidden_files if "FreeRTOS.h" in (destination / path).read_text()
    ]
    if offenders:
        print("FreeRTOS dependency remains in:\n  " + "\n  ".join(offenders), file=sys.stderr)
        return 1

    print(f"Apollo510L BLE dependency ready: neuralSPOT {REVISION}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
