#!/usr/bin/env python3
"""Verify the vendored library trees under third_party/ against their pins.

The template consumes `leafos` (the deterministic OS core) and `kin-engines`
(the colour rasteriser and the KDP wire op table) as vendored copies at pinned
commits, not as git submodules: `nsx.lock` already records url + commit +
vendored_at + content_hash per module, so a vendored copy with a recorded commit
and a hash is the dialect this repository speaks. See docs/PINS.md.

The pin identity (commit, tag, repository) lives in PINS below; the recorded
bytes live in third_party/<name>/. third_party/PINS.json is the generated
manifest, never hand-edited.

  python3 tools/check_pins.py            # verify, offline, no git needed
  python3 tools/check_pins.py --write    # regenerate PINS.json from the sources

`--write` is the only mode that touches git: it reads `git ls-tree -r <commit>`
from each source repository (default: the sibling of this checkout, i.e.
<workspace>/FIRMWARE/<name>, override with
--source <name>=<path>) so the manifest is what the commit contains, not what
the working tree happens to hold. Verification reads neither git nor network: it
recomputes each vendored file's git blob sha and compares against PINS.json.
"""

import argparse
import hashlib
import json
import os
import pathlib
import subprocess
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
PINS_PATH = REPO_ROOT / "third_party" / "PINS.json"
MANIFEST_VERSION = 1


class Pin:
    """One vendored library: where it came from and where it lands."""

    def __init__(self, name, repo, commit, tag, vendored, tag_note=None):
        self.name = name
        self.repo = repo
        self.commit = commit
        self.tag = tag
        self.tag_note = tag_note
        self.vendored = vendored

    @property
    def root(self):
        return REPO_ROOT / self.vendored

    def default_source(self):
        # The sibling source repositories, wherever the workspace actually lives.
        # This was Path.home() / "Desktop" / "FIRMWARE" / name, and the workspace
        # moved onto a volume: --write then looked in a directory that no longer
        # existed. REPO_ROOT is .../FIRMWARE/<template>, so its parent is the
        # directory that holds every pinned source, by construction.
        return REPO_ROOT.parent / self.name

    def record(self, manifest_lines):
        entry = {
            "repo": self.repo,
            "commit": self.commit,
            "tag": self.tag,
            "vendoredAt": self.vendored,
            "fileCount": len(manifest_lines),
            "manifest": {
                "sha256": manifest_sha256(manifest_lines),
                "lines": manifest_lines,
            },
        }
        if self.tag_note:
            entry["tagNote"] = self.tag_note
        return entry


# The pin identity. A commit recorded in PINS.json that differs from the commit
# here is a failure, by name -- the two are written together and committed with
# the vendored bytes, so a hand-edited hash cannot pass.
PINS = [
    Pin(
        name="leafos",
        repo="https://github.com/two1zero3/leafos.git",
        commit="0c791454cca5a4d1817cba8618c049686ccf7c9c",
        tag=None,
        vendored="third_party/leafos",
        tag_note=(
            "Untagged committed tree two commits past v0.29.0: this ships the "
            "PLAYING page's 26-door guest (23 leafos doors plus three albatross "
            "doors) and the frozen AS-wire golden coverage row. The core door "
            "table and ABI are unchanged from v0.29.0."
        ),
    ),
    Pin(
        name="kin-engines",
        repo="https://github.com/two1zero3/kin-engines.git",
        commit="f6af4006bce0ff6eebac7a2ad899161b1cc4b1b4",
        tag=None,
        vendored="third_party/kin-engines",
        tag_note=(
            "Untagged identity commit, 31 commits past dev-2026-11-27-16: this "
            "is the commit leafos v0.28.3 pins as its own kin-engines "
            "submodule, so it is the only commit both trees agree on. It "
            "moves the KDP wire to version 4 (45 ops, the six duplicate "
            "opcodes retired, TLV state_core/state_host records) and is the "
            "first commit whose kestrel views export KESTREL_PAGE_COUNT."
        ),
    ),
    Pin(
        name="wamr",
        repo="https://github.com/wasm-micro-runtime/wasm-micro-runtime",
        commit="0fa421193212b3fb45c7f59ec53662cc2851fcc7",
        tag="WAMR-2.4.6",
        vendored="third_party/wamr",
    ),
]


def blob_sha(data):
    """The sha git stores in the tree object for these bytes."""
    header = b"blob %d\x00" % len(data)
    return hashlib.sha1(header + data).hexdigest()


def manifest_sha256(lines):
    """One number over the whole manifest; a stable, greppable summary."""
    return hashlib.sha256(("\n".join(lines) + "\n").encode()).hexdigest()


def manifest_line(sha, path):
    return f"{sha}  {path}"


def vendored_files(pin):
    """Relative posix path -> blob sha for every file in the tree.

    A symlink's git blob is its target path bytes, not the contents of the
    file it points at: WAMR 2.4.6 vendors language-bindings/python/LICENSE
    as a symlink to ../../LICENSE. Following it would hash the wrong blob.
    """
    found = {}
    for path in sorted(pin.root.rglob("*")):
        if path.is_symlink():
            data = os.fsencode(os.readlink(path))
        elif path.is_dir():
            continue
        else:
            data = path.read_bytes()
        relative = path.relative_to(pin.root).as_posix()
        found[relative] = blob_sha(data)
    return found


def git_manifest(source, pin):
    """[(path, sha)] from `git ls-tree -r <commit>`, submodule gitlinks skipped.

    A gitlink has no bytes in this repository to vendor: leafos records
    kin-engines as a submodule at the same commit vendored here, and the tree
    we vendor alongside it is that content.
    """
    result = subprocess.run(
        ["git", "-C", str(source), "ls-tree", "-r", pin.commit],
        text=True,
        capture_output=True,
        check=False,
    )
    if result.returncode != 0:
        raise SystemExit(
            f"check_pins: git ls-tree failed in {source} at {pin.commit}: {result.stderr.strip()}"
        )
    entries = []
    for line in result.stdout.splitlines():
        meta, _, path = line.partition("\t")
        _mode, kind, sha = meta.split()  # mode is not verified: content-only
        if kind != "blob":
            continue
        entries.append((path, sha))
    entries.sort()
    return entries


def problems_for(pin, recorded):
    """Every way the vendored tree disagrees with the recorded manifest."""
    problems = []
    if recorded is None:
        return [f"{pin.name}: no pin recorded in {PINS_PATH.relative_to(REPO_ROOT)}"]
    if recorded.get("commit") != pin.commit:
        problems.append(
            f"{pin.name}: recorded commit {recorded.get('commit')} != pinned commit {pin.commit}"
        )
    if recorded.get("tag") != pin.tag:
        problems.append(f"{pin.name}: recorded tag {recorded.get('tag')} != pinned tag {pin.tag}")
    if recorded.get("vendoredAt") != pin.vendored:
        problems.append(
            f"{pin.name}: recorded vendoredAt {recorded.get('vendoredAt')} != {pin.vendored}"
        )
    if not pin.root.is_dir():
        problems.append(f"{pin.name}: vendored tree {pin.vendored}/ is missing")
        return problems

    manifest = recorded.get("manifest") or {}
    lines = manifest.get("lines") or []
    expected = {}
    for line in lines:
        sha, _, path = line.partition("  ")
        if not path:
            problems.append(f"{pin.name}: malformed manifest line: {line!r}")
            continue
        expected[path] = sha

    recorded_sha = manifest.get("sha256")
    actual_manifest_sha = manifest_sha256(lines)
    if recorded_sha != actual_manifest_sha:
        problems.append(
            f"{pin.name}: manifest sha256 {recorded_sha} does not match its own lines "
            f"({actual_manifest_sha})"
        )

    actual = vendored_files(pin)
    for path in sorted(expected):
        if path not in actual:
            problems.append(f"{pin.name}: missing file {pin.vendored}/{path}")
        elif actual[path] != expected[path]:
            problems.append(
                f"{pin.name}: modified file {pin.vendored}/{path} "
                f"(blob {actual[path]}, pinned {expected[path]})"
            )
    for path in sorted(actual):
        if path not in expected:
            problems.append(f"{pin.name}: extra file {pin.vendored}/{path}")

    if not problems and recorded_sha != manifest_sha256(
        [manifest_line(actual[p], p) for p in sorted(actual)]
    ):
        problems.append(f"{pin.name}: vendored tree does not reproduce manifest sha256")
    return problems


def load_recorded():
    if not PINS_PATH.is_file():
        return None
    return json.loads(PINS_PATH.read_text())


def verify():
    """Offline gate: the pin identity plus the vendored bytes. Exit status."""
    recorded = load_recorded()
    if recorded is None:
        print(f"ERROR: {PINS_PATH.relative_to(REPO_ROOT)} is missing; run --write")
        return 1
    recorded_pins = recorded.get("pins") or {}
    failures = 0
    for pin in PINS:
        problems = problems_for(pin, recorded_pins.get(pin.name))
        for problem in problems:
            print(f"FAIL {problem}")
        failures += len(problems)
        if not problems:
            entry = recorded_pins[pin.name]
            print(
                f"[OK] {pin.name}: {pin.commit[:12]} "
                f"({pin.tag or 'untagged'}) {entry['fileCount']} files "
                f"sha256={entry['manifest']['sha256']}"
            )
    for name in sorted(set(recorded_pins) - {pin.name for pin in PINS}):
        print(f"FAIL {name}: recorded pin is not one of the pinned libraries")
        failures += 1
    if failures:
        print(
            f"check_pins: {failures} problem(s); "
            "never edit third_party/, re-vendor instead (docs/PINS.md)"
        )
        return 1
    print("check_pins: vendored trees match their pins")
    return 0


def write(sources, only=()):
    """Regenerate PINS.json from the source repositories, then verify it.

    `only` limits regeneration to the named pins. Every other recorded pin is
    carried through untouched, because re-pinning ONE library should not need a
    checkout of the other: a release job that ingests leafos is not obliged to
    have kin-engines on disk, and it must not silently rewrite a pin it never
    looked at.
    """
    recorded = (load_recorded() or {}).get("pins") or {}
    pins = {}
    for pin in PINS:
        if only and pin.name not in only:
            if pin.name not in recorded:
                raise SystemExit(
                    f"check_pins: --only left {pin.name} out, but {PINS_PATH} has no "
                    f"recorded pin for it to carry through"
                )
            pins[pin.name] = recorded[pin.name]
            continue
        source = sources.get(pin.name, pin.default_source())
        if not (source / ".git").exists():
            raise SystemExit(
                f"check_pins: --write needs the source repo for {pin.name} "
                f"(looked in {source}); pass --source {pin.name}=<path>"
            )
        entries = git_manifest(source, pin)
        pins[pin.name] = pin.record([manifest_line(sha, path) for path, sha in entries])
        print(f"wrote {pin.name}: {len(entries)} files from {source} at {pin.commit[:12]}")

    document = {
        "comment": (
            "Generated by tools/check_pins.py --write. Do not edit by hand: "
            "re-vendor the tree and regenerate both together (docs/PINS.md)."
        ),
        "manifestVersion": MANIFEST_VERSION,
        "vendoredAt": "third_party/",
        "pins": pins,
    }
    PINS_PATH.write_text(json.dumps(document, indent=2, sort_keys=False) + "\n")
    print(f"wrote {PINS_PATH.relative_to(REPO_ROOT)}")
    return verify()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--write",
        action="store_true",
        help="regenerate third_party/PINS.json from the source repositories (needs git)",
    )
    parser.add_argument(
        "--only",
        action="append",
        default=[],
        metavar="NAME",
        help=(
            "regenerate only this pin and carry every other recorded pin through "
            "(repeatable; needs --write)"
        ),
    )
    parser.add_argument(
        "--source",
        action="append",
        default=[],
        metavar="NAME=PATH",
        help="source repository for --write (default: the sibling of this checkout)",
    )
    args = parser.parse_args()

    sources = {}
    for item in args.source:
        name, _, path = item.partition("=")
        if not path:
            parser.error(f"--source wants NAME=PATH, got {item!r}")
        sources[name] = pathlib.Path(path).expanduser()

    known = {pin.name for pin in PINS}
    unknown = set(args.only) - known
    if unknown:
        parser.error(f"--only wants one of {sorted(known)}, got {sorted(unknown)}")
    if args.only and not args.write:
        parser.error("--only changes what --write regenerates; pass --write too")

    if args.write:
        return write(sources, set(args.only))
    return verify()


if __name__ == "__main__":
    sys.exit(main())
