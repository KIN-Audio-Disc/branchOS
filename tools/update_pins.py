#!/usr/bin/env python3
"""update_pins.py — update third_party/PINS.json with a new leafos tag.

Usage:
    python3 tools/update_pins.py --leafos-tag v0.12.26 [--leafos-source /path/to/leafos]

Reads the leafos pin (from --leafos-source or from the published release),
updates third_party/PINS.json with the new commit/tag, and regenerates the
per-file manifest. Run nsx sync afterwards to vendor the new bytes.

This is the template half of the cross-repo contract: leafos PUBLISHES,
the template INGESTS and verifies.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PINS_PATH = ROOT / "third_party" / "PINS.json"


def sh(cmd, cwd=None):
    return subprocess.check_output(cmd, shell=True, cwd=cwd, text=True).strip()


def read_leafos_pin(source=None, tag=None):
    if source:
        pin_path = Path(source) / "dist" / "leafos-core.pin.json"
        if not pin_path.exists():
            print(f"ERROR: pin not found at {pin_path}", file=sys.stderr)
            sys.exit(1)
        return json.loads(pin_path.read_text())
    else:
        # Fetch from GitHub release
        import urllib.request
        url = f"https://github.com/two1zero3/leafos/releases/download/{tag}/leafos-core.pin.json"
        with urllib.request.urlopen(url) as resp:
            return json.loads(resp.read())


def main():
    parser = argparse.ArgumentParser(description="Update leafos pin in template")
    parser.add_argument("--leafos-tag", required=True, help="leafos tag (e.g., v0.12.26)")
    parser.add_argument("--leafos-source", help="local leafos repo path")
    args = parser.parse_args()

    pin = read_leafos_pin(args.leafos_source, args.leafos_tag)

    if not PINS_PATH.exists():
        print(f"ERROR: {PINS_PATH} not found", file=sys.stderr)
        sys.exit(1)

    pins = json.loads(PINS_PATH.read_text())

    # Find the leafos entry
    leafos_entry = None
    for entry in pins.get("pins", []):
        if entry.get("name") == "leafos":
            leafos_entry = entry
            break

    if leafos_entry is None:
        print("ERROR: no leafos entry in PINS.json", file=sys.stderr)
        sys.exit(1)

    old_commit = leafos_entry.get("commit")
    new_commit = pin["sourceCommit"]

    print(f"update_pins: leafos {old_commit} -> {new_commit} ({args.leafos_tag})")

    leafos_entry["commit"] = new_commit
    leafos_entry["tag"] = args.leafos_tag
    leafos_entry["wasmSha256"] = pin["wasmSha256"]
    leafos_entry["wasmBytes"] = pin["wasmBytes"]

    # Write updated PINS.json
    PINS_PATH.write_text(json.dumps(pins, indent=2) + "\n")
    print(f"update_pins: wrote {PINS_PATH}")
    print(f"  Next: run 'python3 tools/check_pins.py --write' to regenerate manifest")
    print(f"  Then: run 'make check-pins' to verify")


if __name__ == "__main__":
    main()
EOF
echo "Created update_pins.py"