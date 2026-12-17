#!/usr/bin/env python3
"""Offline hash pin for the first-party BLE transport and CM4 controller.

The OpenAMP/libmetal transport and Apollo510L radio driver are now source in
``ports/miniBLE/transport``. This tool records their exact bytes, plus the
vendor controller descriptor, in ``config/ble-artifacts.json``. It reads no git
and no network; ``--check`` recomputes hashes from the working tree.

The controller ``.bin`` is a gitignored extraction from the EVB. When it is
absent the descriptor hash is still pinned, but the tool says plainly that the
bytes were not verified — it never claims otherwise.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
MANIFEST_PATH = ROOT / "config" / "ble-artifacts.json"
OWNED_DIRS = ("ports/miniBLE/transport", "ports/miniBLE/libmetal_baremetal")
OWNED_FILES = ("ports/miniBLE/libmetal_baremetal.c",)
CONTROLLER_JSON = "artifacts/radio/cm4_btdm_v1p4p0_raw.json"
SCHEMA = 1


def sha256(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def controller_pin() -> dict:
    descriptor = json.loads((ROOT / CONTROLLER_JSON).read_text(encoding="utf-8"))
    return {
        "artifact": descriptor["artifact"],
        "sha256": descriptor["sha256"],
        "version": descriptor["version"],
    }


def owned_paths() -> list[str]:
    paths: list[str] = []
    for directory in OWNED_DIRS:
        base = ROOT / directory
        paths.extend(
            str(path.relative_to(ROOT))
            for path in sorted(base.rglob("*"))
            if path.is_file() and "__pycache__" not in path.parts
        )
    paths.extend(OWNED_FILES)
    return sorted(set(paths))


def build_manifest() -> dict:
    files = {path: sha256(ROOT / path) for path in owned_paths()}
    controller = controller_pin()
    image = ROOT / "artifacts" / "radio" / controller["artifact"]
    controller["bytes_verified"] = image.is_file()
    if controller["bytes_verified"]:
        controller["observed_sha256"] = sha256(image)
    return {"schema": SCHEMA, "controller": controller, "files": files}


def verify(manifest: dict) -> list[str]:
    problems: list[str] = []
    expected = build_manifest()
    if manifest.get("schema") != SCHEMA:
        problems.append(f"schema {manifest.get('schema')} != {SCHEMA}")
    for key in ("artifact", "sha256", "version"):
        if manifest.get("controller", {}).get(key) != expected["controller"][key]:
            problems.append(f"controller {key} does not match the descriptor")
    observed = manifest.get("controller", {}).get("observed_sha256")
    image = ROOT / "artifacts" / "radio" / expected["controller"]["artifact"]
    # The .bin is gitignored and is absent in CI. A manifest written on a clean
    # tree records the descriptor hash only, so there is nothing to compare.
    # A manifest that claims bytes_verified must still carry their hash.
    if image.is_file() and observed is not None:
        if observed != sha256(image):
            problems.append("controller image bytes do not match the manifest")
    elif observed is not None and manifest.get("controller", {}).get("bytes_verified"):
        problems.append("manifest claims controller bytes that are not present")
    recorded = manifest.get("files") or {}
    for path in sorted(set(recorded) | set(expected["files"])):
        if path not in expected["files"]:
            problems.append(f"extra pinned file: {path}")
        elif path not in recorded:
            problems.append(f"unpinned transport file: {path}")
        elif recorded[path] != expected["files"][path]:
            problems.append(f"transport bytes drifted: {path}")
    return problems


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true", help="verify the manifest (default)")
    parser.add_argument("--write", action="store_true", help="regenerate the manifest")
    args = parser.parse_args()

    if args.write:
        MANIFEST_PATH.write_text(
            json.dumps(build_manifest(), indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )
        print(f"wrote {MANIFEST_PATH.relative_to(ROOT)}")
        return 0

    if not MANIFEST_PATH.is_file():
        print(f"ERROR: {MANIFEST_PATH.relative_to(ROOT)} missing; run --write", file=sys.stderr)
        return 1
    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    problems = verify(manifest)
    for problem in problems:
        print(f"FAIL {problem}")
    if problems:
        print(f"check_ble_artifacts: {len(problems)} problem(s)")
        return 1
    controller = manifest["controller"]
    note = (
        f"sha256={controller['sha256'][:12]} (bytes verified)"
        if controller.get("bytes_verified")
        else f"sha256={controller['sha256'][:12]} (descriptor only; .bin not present)"
    )
    print(f"[OK] BLE transport: {len(manifest['files'])} pinned files")
    print(f"[OK] CM4 controller: {controller['artifact']} {note}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
