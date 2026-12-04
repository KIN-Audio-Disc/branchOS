#!/usr/bin/env python3
"""update_pins.py — re-pin the template's vendored leafos to a released tag.

A re-pin is four steps and the order IS the correctness argument. The old
version of this tool wrote third_party/PINS.json directly, which is the one
file its own header calls generated; check_pins.py then regenerated that file
from the `PINS` literal and reverted the change, so the tool could not have
worked even once its crash was fixed. Nothing vendored the new bytes either, so
the manifest and the tree disagreed by construction.

    1  resolve the tag to a commit, and read the pin the tag actually publishes
    2  refuse a tag whose tree does not hold a self-consistent pin — a tag cut
       before the pin commit carries the PREVIOUS release's pin, which is the
       leafos.tag-carries-previous-pin defect, and vendoring it would record a
       claim the bytes contradict
    3  rewrite the ONE place the pin identity lives: the `PINS` literal in
       tools/check_pins.py (commit + tag). third_party/PINS.json is generated
       from it and is never edited here.
    4  replace third_party/leafos with the bytes that commit holds, by
       `git archive` (the commit's tree, not whatever the source checkout
       happens to hold), then let check_pins.py --write --only leafos
       regenerate the manifest and verify it

Usage:
    python3 tools/update_pins.py --leafos-tag v0.12.26 --leafos-source /tmp/leafos

Exits 1 naming the step that refused. It does not commit and does not push.
"""

import argparse
import hashlib
import io
import json
import re
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CHECK_PINS = ROOT / "tools" / "check_pins.py"
VENDORED = ROOT / "third_party" / "leafos"
PIN_NAME = "leafos"


def refuse(step, message):
    print(f"update_pins: REFUSED at step {step} — {message}", file=sys.stderr)
    sys.exit(1)


def git(source, *args, binary=False):
    result = subprocess.run(
        ["git", "-C", str(source), *args],
        capture_output=True,
        check=False,
    )
    if result.returncode != 0:
        return None
    return result.stdout if binary else result.stdout.decode().strip()


def resolve_tag(source, tag):
    commit = git(source, "rev-parse", "--verify", f"{tag}^{{commit}}")
    if not commit:
        refuse(2, f"tag {tag} does not resolve in {source}")
    return commit


def published_pin(source, tag, commit):
    raw = git(source, "cat-file", "blob", f"{commit}:dist/leafos-core.pin.json", binary=True)
    if raw is None:
        refuse(
            2,
            f"{tag} holds no dist/leafos-core.pin.json, so there is no manifest to vendor "
            "from it: the tag predates the release workflow that publishes one",
        )
    pin = json.loads(raw.decode())
    if pin.get("tag") != tag:
        refuse(
            2,
            f"the pin in {tag}'s tree declares tag {pin.get('tag')}. The tag carries another "
            "release's pin (leafos.tag-carries-previous-pin): vendoring it would record a "
            "manifest that contradicts the bytes in the same tree. Re-cut the release.",
        )
    wasm = git(source, "cat-file", "blob", f"{commit}:dist/leafos-core.wasm", binary=True)
    if wasm is None:
        refuse(2, f"{tag} holds no dist/leafos-core.wasm to pair with its pin")
    digest = hashlib.sha256(wasm).hexdigest()
    if len(wasm) != pin.get("wasmBytes") or digest != pin.get("wasmSha256"):
        refuse(
            2,
            f"the pin in {tag}'s tree claims {pin.get('wasmBytes')} B / {pin.get('wasmSha256')}, "
            f"but the wasm in that same tree is {len(wasm)} B / {digest}",
        )
    return pin


def pinned_now():
    """The leafos commit and tag recorded in check_pins.py's PINS literal."""
    text = CHECK_PINS.read_text()
    start = text.find(f'name="{PIN_NAME}",')
    if start == -1:
        refuse(3, f'no Pin(name="{PIN_NAME}") in {CHECK_PINS}')
    end = text.find("\n    ),", start)
    if end == -1:
        refuse(3, f"cannot find the end of the {PIN_NAME} Pin(...) block in {CHECK_PINS}")
    block = text[start:end]
    commit = re.search(r'commit="([0-9a-f]{40})"', block)
    tag = re.search(r'\btag=(?:"([^"]*)"|(None))', block)
    return (
        commit.group(1) if commit else None,
        None if (tag is None or tag.group(2)) else tag.group(1),
    )


def rewrite_literal(commit, tag):
    text = CHECK_PINS.read_text()
    start = text.find(f'name="{PIN_NAME}",')
    end = text.find("\n    ),", start)
    block = text[start:end]

    new_block, replaced_commit = re.subn(
        r'commit="[0-9a-f]{40}"', f'commit="{commit}"', block, count=1
    )
    if replaced_commit != 1:
        refuse(3, f'the {PIN_NAME} Pin(...) block has no commit="<40 hex>" to rewrite')

    tag_literal = f'tag="{tag}"' if tag else "tag=None"
    new_block, replaced_tag = re.subn(r"\btag=(?:\"[^\"]*\"|None)", tag_literal, new_block, count=1)
    if replaced_tag != 1:
        refuse(3, f"the {PIN_NAME} Pin(...) block has no tag= line to rewrite")

    if new_block != block:
        CHECK_PINS.write_text(text[:start] + new_block + text[end:])
    return new_block != block


def vendor(source, commit):
    """Replace third_party/leafos with exactly the blobs that commit holds."""
    archive = git(source, "archive", "--format=tar", commit, binary=True)
    if archive is None:
        refuse(4, f"git archive of {commit} failed in {source}")
    if VENDORED.exists():
        shutil.rmtree(VENDORED)
    VENDORED.mkdir(parents=True)
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        try:
            tar.extractall(VENDORED, filter="data")
        except TypeError:  # python < 3.12 has no extraction filter
            tar.extractall(VENDORED)


def regenerate(source):
    result = subprocess.run(
        [
            sys.executable,
            str(CHECK_PINS),
            "--write",
            "--only",
            PIN_NAME,
            "--source",
            f"{PIN_NAME}={source}",
        ],
        text=True,
        capture_output=True,
        check=False,
    )
    sys.stdout.write(result.stdout)
    sys.stderr.write(result.stderr)
    if result.returncode != 0:
        refuse(4, "check_pins.py --write could not regenerate a manifest that verifies")
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description="Re-pin the template's vendored leafos")
    parser.add_argument("--leafos-tag", help="leafos release tag (e.g., v0.12.26)")
    parser.add_argument(
        "--leafos-commit",
        help="explicit leafos commit for an untagged tree; re-vendors bytes without a release tag",
    )
    parser.add_argument(
        "--leafos-source",
        required=True,
        help="a leafos checkout that holds the tag (CI clones one; there is no URL fallback "
        "because every repository here is private)",
    )
    args = parser.parse_args()
    if bool(args.leafos_tag) == bool(args.leafos_commit):
        parser.error("pass exactly one of --leafos-tag or --leafos-commit")

    source = Path(args.leafos_source).expanduser().resolve()
    if not (source / ".git").exists():
        refuse(1, f"--leafos-source {source} is not a git checkout")

    if args.leafos_commit:
        commit = git(source, "rev-parse", "--verify", f"{args.leafos_commit}^{{commit}}")
        if not commit:
            refuse(2, f"commit {args.leafos_commit} does not resolve in {source}")
        tag = None
        pin = {}
        label = "untagged"
    else:
        commit = resolve_tag(source, args.leafos_tag)
        pin = published_pin(source, args.leafos_tag, commit)
        tag = args.leafos_tag
        label = tag

    old_commit, old_tag = pinned_now()
    print(
        f"update_pins: {PIN_NAME} {old_tag or 'untagged'} ({str(old_commit)[:12]}) "
        f"-> {label} ({commit[:12]})"
    )
    if old_commit == commit and old_tag == tag:
        print("update_pins: already pinned here; re-vendoring the bytes anyway")
    rewrite_literal(commit, tag)
    print(f"update_pins: rewrote the {PIN_NAME} Pin in {CHECK_PINS.relative_to(ROOT)}")

    vendor(source, commit)
    print(f"update_pins: vendored {commit[:12]} into {VENDORED.relative_to(ROOT)}")

    regenerate(source)
    source_commit = pin.get("sourceCommit") or commit
    print(
        f"update_pins: DONE — {PIN_NAME} {label} at {commit[:12]}, "
        f"pin sourceCommit {str(source_commit)[:12]}"
    )
    print("update_pins: next — make check-pins && make check-generated, then commit")


if __name__ == "__main__":
    main()
