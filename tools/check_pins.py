#!/usr/bin/env python3
"""Verify the vendored library trees under third_party/ against their pins.

The template consumes `leafos` (the deterministic OS core), the five
`kin-*` family repositories (graphics, audio, motion, wireless, system) and
`wamr` as vendored copies at pinned commits, not as git submodules: `nsx.lock`
already records url + commit + vendored_at + content_hash per module, so a
vendored copy with a recorded commit and a hash is the dialect this repository
speaks. See docs/PINS.md.

The pin identity (commit, tag, repository) lives in PINS below; the recorded
bytes live in third_party/<name>/. third_party/PINS.json is the generated
manifest, never hand-edited. The release table and the marked values in
docs/PINS.md are generated from that manifest plus this pin identity; they are
not a second authority and a hand-edit of one fails the gate.

  python3 tools/check_pins.py             # verify pins, bytes and doc (offline)
  python3 tools/check_pins.py --check     # explicit spelling of that verification
  python3 tools/check_pins.py --check-doc  # verify only the generated doc fields
  python3 tools/check_pins.py --write      # regenerate PINS.json and the doc
  python3 tools/check_pins.py --write-doc  # regenerate the doc from the manifest
  python3 tools/check_pins.py --selftest   # one-byte doc drift must fail

`--write` is the only mode that touches git: for the git-sourced pins (leafos,
wamr) it reads `git ls-tree -r <commit>` from the source repository (default:
the sibling of this checkout, i.e. <workspace>/FIRMWARE/<name>, override with
--source <name>=<path>) so the manifest is what the commit contains, not what
the working tree happens to hold. The five family pins are vendored from
`gh api /repos/KIN-Audio-Disc/<family>/tarball/<sha>` archives, which have no
.git directory, so their manifests are read from the vendored trees themselves
(`--only <family>` keeps the git-sourced pins untouched). Verification reads
neither git nor network: it recomputes each vendored file's git blob sha and
compares against PINS.json, then re-renders the generated fields in
docs/PINS.md and compares them too.
"""

import argparse
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
PINS_PATH = REPO_ROOT / "third_party" / "PINS.json"
DOC_PATH = REPO_ROOT / "docs" / "PINS.md"
TOOL_VERSIONS_PATH = REPO_ROOT / "config" / "tool-versions.json"
CARGO_LOCK_PATH = REPO_ROOT / "rust" / "rtic" / "Cargo.lock"
CARGO_LOCK_REL = "rust/rtic/Cargo.lock"
CARGO_LOCK_KEY = "cargoLock"
CARGO_LOCK_ONLY = "cargo-lock"
MANIFEST_VERSION = 1

# Prose in docs/PINS.md is hand-owned. Only these spans are generated.
TABLE_BEGIN = "<!-- BEGIN GENERATED PIN TABLE -->"
TABLE_END = "<!-- END GENERATED PIN TABLE -->"
SIZE_BEGIN = "<!-- BEGIN GENERATED VENDORED SIZE -->"
SIZE_END = "<!-- END GENERATED VENDORED SIZE -->"
INLINE_MARKER_RE = re.compile(r"<!-- PIN:([A-Za-z0-9.-]+) -->.*?<!-- /PIN -->", re.DOTALL)
# Exactly these spans must be present in the doc. Extra values in inline_values()
# are available for future prose, but deleting one of these markers is drift.
DOC_INLINE_KEYS = (
    "leafos.commit.short",
    "kin-graphics.commit",
    "wamr.tag",
    "wamr.tag.version",
)


class DocError(Exception):
    """The doc cannot be rendered from the manifest and pin identity."""


def tool_versions():
    """The shared tool-version pin; the RTIC crate version lives here."""
    try:
        return json.loads(TOOL_VERSIONS_PATH.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise DocError(f"cannot read {TOOL_VERSIONS_PATH}: {error}") from error


def cargo_lock_digest():
    """SHA-256 of the exact dependency resolution the Rust half builds with."""
    try:
        return hashlib.sha256(CARGO_LOCK_PATH.read_bytes()).hexdigest()
    except OSError as error:
        raise DocError(f"cannot read {CARGO_LOCK_PATH}: {error}") from error


def locked_rtic_version():
    """The rtic version actually resolved in Cargo.lock, not the requested one."""
    try:
        text = CARGO_LOCK_PATH.read_text(encoding="utf-8")
    except OSError as error:
        raise DocError(f"cannot read {CARGO_LOCK_PATH}: {error}") from error
    match = re.search(r'\[\[package\]\]\nname = "rtic"\nversion = "([^"]+)"', text)
    return match.group(1) if match else None


def cargo_lock_record():
    """One field of PINS.json: the Cargo.lock pin, never a second pin file."""
    versions = tool_versions()
    return {
        "path": CARGO_LOCK_REL,
        "sha256": cargo_lock_digest(),
        "rtic": versions.get("rtic"),
        "note": versions.get("rtic_note"),
    }


def cargo_lock_problems(recorded):
    """Drift in the lock bytes, the requested version or the resolved version."""
    problems = []
    pin = tool_versions().get("rtic")
    if not pin:
        problems.append(f"{TOOL_VERSIONS_PATH.relative_to(REPO_ROOT)}: no rtic version pin")
    record = (recorded or {}).get(CARGO_LOCK_KEY)
    if not isinstance(record, dict):
        return problems + [f"{PINS_PATH.relative_to(REPO_ROOT)}: no {CARGO_LOCK_KEY} field"]
    if record.get("path") != CARGO_LOCK_REL:
        problems.append(
            f"{CARGO_LOCK_KEY}: recorded path {record.get('path')!r} != {CARGO_LOCK_REL!r}"
        )
    if record.get("sha256") != cargo_lock_digest():
        problems.append(
            f"{CARGO_LOCK_KEY}: recorded digest {record.get('sha256')} != "
            f"sha256({CARGO_LOCK_REL}) {cargo_lock_digest()}"
        )
    if record.get("rtic") != pin:
        problems.append(f"{CARGO_LOCK_KEY}: recorded rtic {record.get('rtic')} != pin {pin}")
    resolved = locked_rtic_version()
    if resolved != pin:
        problems.append(
            f"{CARGO_LOCK_REL}: resolved rtic {resolved} != pin {pin}; "
            "regenerate the lock from the pinned version"
        )
    return problems


class Pin:
    """One vendored library: where it came from and where it lands."""

    def __init__(self, name, repo, commit, tag, vendored, tag_note=None, from_tarball=False):
        self.name = name
        self.repo = repo
        self.commit = commit
        self.tag = tag
        self.tag_note = tag_note
        self.vendored = vendored
        # Tarball-vendored family repos have no .git for `git ls-tree`; their
        # manifest authority is the extracted vendored tree itself.
        self.from_tarball = from_tarball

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
        repo="https://github.com/two1zero3/leafOS.git",
        commit="3f7b4c7952b7fc08835df11f96c46053ff0db1dc",
        tag="v0.42.0",
        vendored="third_party/leafos",
        tag_note=(
            "leafOS v0.42.0 release tag commit: pica v3 core "
            "19cd5dbfe16b698dc4230cb55ee11c6fec43324bba3db045ecc06306c55e4846 "
            "(176,108 B, exact CI toolchain emsdk 6.0.13 clang 24.0.0git, "
            "e5ed717 control reproduced 117abed/175,937 B), consuming the "
            "kin-audio bd41637 pica v3 pack a3b960ea (676,908 B); paired with "
            "the unchanged 40-import 104,960 B creative guest "
            "(abi 524374, 2/2 FIXED pages, handshake 524374)."
        ),
    ),
    Pin(
        name="kin-graphics",
        repo="https://github.com/KIN-Audio-Disc/kin-graphics.git",
        commit="f81c2783cb62bfd5aab083fe9131992cd472a3e4",
        tag=None,
        vendored="third_party/kin-graphics",
        from_tarball=True,
    ),
    Pin(
        name="kin-audio",
        repo="https://github.com/KIN-Audio-Disc/kin-audio.git",
        commit="bd41637526d270db1cb63619b22b776cb52669e1",
        tag=None,
        vendored="third_party/kin-audio",
        from_tarball=True,
    ),
    Pin(
        name="kin-motion",
        repo="https://github.com/KIN-Audio-Disc/kin-motion.git",
        commit="e40812db6f265e3796aec06b6061c92cd14fb0c8",
        tag=None,
        vendored="third_party/kin-motion",
        from_tarball=True,
    ),
    Pin(
        name="kin-wireless",
        repo="https://github.com/KIN-Audio-Disc/kin-wireless.git",
        commit="41e4eb36b70677c6267d1d2f992e254021e0a608",
        tag=None,
        vendored="third_party/kin-wireless",
        from_tarball=True,
    ),
    Pin(
        name="kin-system",
        repo="https://github.com/KIN-Audio-Disc/kin-system.git",
        commit="64f39f5c1d794c04772029e3ab39258a1e3fcb12",
        tag=None,
        vendored="third_party/kin-system",
        from_tarball=True,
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


def vendored_byte_counts():
    """Per-pin git blob byte counts, summed from the vendored trees.

    PINS.json records blob shas, not lengths, so the tracked-size line is the
    one generated value derived from the bytes themselves. They are the same
    bytes problems_for() verifies against the manifest: a tampered tree fails
    there even if someone rewrote the size line to match it.
    """
    counts = {}
    for pin in PINS:
        if not pin.root.is_dir():
            raise DocError(f"{pin.vendored}/ is missing; cannot regenerate docs/PINS.md")
        total = 0
        for path in pin.root.rglob("*"):
            if path.is_symlink():
                total += len(os.fsencode(os.readlink(path)))
            elif path.is_file():
                total += path.stat().st_size
        counts[pin.name] = total
    return counts


def inline_values():
    """Values allowed inside `<!-- PIN:name -->...<!-- /PIN -->` spans."""
    values = {}
    for pin in PINS:
        values[f"{pin.name}.commit"] = f"`{pin.commit}`"
        values[f"{pin.name}.commit.short"] = f"`{pin.commit[:7]}`"
        values[f"{pin.name}.repo"] = f"`{pin.repo}`"
        if pin.tag:
            values[f"{pin.name}.tag"] = f"`{pin.tag}`"
    wamr = next(pin for pin in PINS if pin.name == "wamr")
    if wamr.tag and wamr.tag.startswith("WAMR-"):
        values["wamr.tag.version"] = wamr.tag[len("WAMR-") :]
    return values


def render_table(recorded):
    """The release table: tree/repo/commit/tag from the tool, counts/sha from the manifest."""
    pins = recorded.get("pins") or {}
    lines = [
        "| Vendored tree | Source | Pin | Files | Manifest sha256 |",
        "| --- | --- | --- | --- | --- |",
    ]
    for pin in PINS:
        entry = pins.get(pin.name)
        if not isinstance(entry, dict):
            raise DocError(f"no recorded pin {pin.name} to render docs/PINS.md")
        try:
            count = entry["fileCount"]
            sha = entry["manifest"]["sha256"]
        except (KeyError, TypeError):
            raise DocError(f"pin {pin.name} has no fileCount or manifest sha256") from None
        pin_cell = (
            f"tag `{pin.tag}`, commit `{pin.commit}`"
            if pin.tag
            else f"untagged commit `{pin.commit}`"
        )
        lines.append(f"| `{pin.vendored}/` | `{pin.repo}` | {pin_cell} | {count} | `{sha}` |")
    return "\n".join(lines)


def render_size(recorded):
    """Tracked sizes plus the Rust lock digest, all from the pin authority."""
    counts = vendored_byte_counts()
    total = sum(counts.values())
    detail = ", ".join(f"{pin.name} {counts[pin.name]:,}" for pin in PINS)
    cargo = (recorded or {}).get(CARGO_LOCK_KEY)
    if not isinstance(cargo, dict) or not cargo.get("sha256"):
        raise DocError(f"no {CARGO_LOCK_KEY} digest in {PINS_PATH.relative_to(REPO_ROOT)}")
    return (
        f"Tracked size: {total:,} bytes ({total / 1048576:.2f} MiB) — {detail}.\n"
        f"RTIC foundation: `{CARGO_LOCK_REL}` sha256 `{cargo['sha256']}` "
        f"(rtic `{cargo.get('rtic')}`)."
    )


def replace_block(text, begin, end, content):
    """Replace exactly one marked block, refusing a missing or duplicated marker."""
    if text.count(begin) != 1 or text.count(end) != 1:
        raise DocError(f"docs/PINS.md must hold exactly one {begin} / {end} pair")
    start = text.index(begin) + len(begin)
    stop = text.index(end, start)
    return f"{text[:start]}\n{content}\n{text[stop:]}"


def render_doc(recorded, text=None):
    """Rebuild doc/PINS.md from the manifest, pin identity and hand-owned prose.

    The prose is read from the existing document, so a wording edit is legal;
    only the marked spans are replaced. A missing, duplicated or unexpected
    marker is a failure, never something this tool silently repairs.
    """
    if text is None:
        try:
            text = DOC_PATH.read_text(encoding="utf-8")
        except OSError as error:
            raise DocError(f"cannot read {DOC_PATH}: {error}") from error
    text = replace_block(text, TABLE_BEGIN, TABLE_END, render_table(recorded))
    text = replace_block(text, SIZE_BEGIN, SIZE_END, render_size(recorded))
    values = inline_values()
    absent = sorted(set(DOC_INLINE_KEYS) - set(values))
    if absent:
        raise DocError(f"no generated value for inline PIN spans {absent}")
    found = INLINE_MARKER_RE.findall(text)
    if sorted(found) != sorted(DOC_INLINE_KEYS):
        missing = sorted(set(DOC_INLINE_KEYS) - set(found))
        unexpected = sorted(set(found) - set(DOC_INLINE_KEYS))
        duplicated = sorted({name for name in found if found.count(name) != 1})
        raise DocError(
            f"inline PIN spans drifted (missing={missing}, unexpected={unexpected}, "
            f"duplicated={duplicated})"
        )

    def substitute(match):
        key = match.group(1)
        return f"<!-- PIN:{key} -->{values[key]}<!-- /PIN -->"

    return INLINE_MARKER_RE.sub(substitute, text)


def doc_label(path):
    try:
        return path.relative_to(REPO_ROOT).as_posix()
    except ValueError:
        return str(path)


def check_doc(doc_path=DOC_PATH, recorded=None):
    """Every difference between the doc's generated fields and their authority."""
    if recorded is None:
        recorded = load_recorded() or {}
    label = doc_label(doc_path)
    try:
        actual = doc_path.read_text(encoding="utf-8")
        expected = render_doc(recorded, text=actual)
    except (DocError, OSError) as error:
        return [f"{label}: {error}"]
    if actual == expected:
        return []
    actual_lines = actual.splitlines()
    expected_lines = expected.splitlines()
    for number in range(max(len(actual_lines), len(expected_lines))):
        left = actual_lines[number] if number < len(actual_lines) else "<missing>"
        right = expected_lines[number] if number < len(expected_lines) else "<missing>"
        if left != right:
            column = next(
                (index for index, (a, b) in enumerate(zip(left, right, strict=False)) if a != b),
                min(len(left), len(right)),
            )
            start = max(0, column - 24)
            return [
                f"{label}:{number + 1}:{column + 1}: generated value drift: "
                f"{left[start : column + 24]!r} != {right[start : column + 24]!r}"
            ]
    return [f"{label}: generated fields differ"]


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

    A gitlink has no bytes in this repository to vendor: leafos records the
    old monorepo as a submodule at the commit its frozen .gitmodules names,
    and this template now vendors the five successor family trees alongside it.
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
    if recorded.get("repo") != pin.repo:
        problems.append(
            f"{pin.name}: recorded repo {recorded.get('repo')} != pinned repo {pin.repo}"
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
    """Offline gate: pin identity, vendored bytes and the derived doc. Exit status."""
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
    cargo_problems = cargo_lock_problems(recorded)
    for problem in cargo_problems:
        print(f"FAIL {problem}")
        failures += 1
    if not cargo_problems:
        print(
            f"[OK] {CARGO_LOCK_KEY}: {recorded[CARGO_LOCK_KEY]['sha256'][:12]} "
            f"({CARGO_LOCK_REL}, rtic {recorded[CARGO_LOCK_KEY]['rtic']})"
        )
    doc_problems = check_doc(recorded=recorded)
    for problem in doc_problems:
        print(f"FAIL {problem}")
    failures += len(doc_problems)
    if not doc_problems:
        print("[OK] docs/PINS.md: generated fields match PINS.json and pin identity")
    if failures:
        print(
            f"check_pins: {failures} problem(s); "
            "never edit third_party/ or the generated fields in docs/PINS.md, "
            "re-vendor and run --write instead"
        )
        return 1
    print("check_pins: vendored trees and their published doc match their pins")
    return 0


def verify_doc():
    """Doc-only leg, for inspecting a stale doc without hiding pin failures."""
    problems = check_doc()
    for problem in problems:
        print(f"FAIL {problem}")
    if problems:
        print("check_pins: docs/PINS.md is stale; run --write-doc")
        return 1
    print("[OK] docs/PINS.md: generated fields match PINS.json and pin identity")
    return 0


def write_doc(recorded=None):
    """Regenerate the doc's marked fields from the manifest; keep the prose."""
    if recorded is None:
        recorded = load_recorded()
        if recorded is None:
            print(f"ERROR: {PINS_PATH.relative_to(REPO_ROOT)} is missing; run --write")
            return 1
    try:
        text = render_doc(recorded)
    except DocError as error:
        print(f"ERROR: {error}")
        return 1
    DOC_PATH.write_text(text, encoding="utf-8")
    print(f"wrote {DOC_PATH.relative_to(REPO_ROOT)}")
    return verify_doc()


def flip_one_byte(text):
    """Change one alphanumeric byte, for the doc-drift negative control."""
    for index, char in enumerate(text):
        if char.isalnum():
            return text[:index] + ("1" if char != "1" else "0") + text[index + 1 :]
    raise DocError(f"nothing to flip in {text!r}")


def selftest():
    """Negative control: one-byte drift in each generated span must fail.

    The working doc is only read; every drifted copy lives in a temp directory.
    The clean doc is also compared against a full render, which proves the
    generator is deterministic on the checked-in prose.
    """
    recorded = load_recorded()
    if recorded is None:
        print(f"SELFTEST FAIL: {PINS_PATH.relative_to(REPO_ROOT)} is missing; run --write")
        return 1
    try:
        clean = DOC_PATH.read_text(encoding="utf-8")
        if render_doc(recorded, text=clean) != clean:
            print("SELFTEST FAIL: docs/PINS.md is already stale; run --write-doc")
            return 1
        cases = []
        digest = recorded["pins"][PINS[0].name]["manifest"]["sha256"]
        if digest not in clean:
            raise DocError("the generated table does not hold the pinned manifest sha256")
        cases.append(("generated table", clean.replace(digest, flip_one_byte(digest), 1)))
        cargo_digest = recorded[CARGO_LOCK_KEY]["sha256"]
        if cargo_digest not in clean:
            raise DocError("the generated size span does not hold the Cargo.lock digest")
        cases.append(
            ("cargo lock span", clean.replace(cargo_digest, flip_one_byte(cargo_digest), 1))
        )
        short = inline_values()["leafos.commit.short"]
        if short not in clean:
            raise DocError("the leafos.commit.short PIN span is missing")
        cases.append(("inline commit span", clean.replace(short, flip_one_byte(short), 1)))
    except (DocError, OSError, KeyError, TypeError) as error:
        print(f"SELFTEST FAIL: {error}")
        return 1

    print("SELFTEST PASS: clean docs/PINS.md equals a deterministic render")
    failures = 0
    for label, drifted in cases:
        changed = sum(left != right for left, right in zip(clean, drifted, strict=False))
        if len(drifted) != len(clean) or changed != 1:
            print(f"SELFTEST FAIL: {label} drift was not exactly one byte")
            failures += 1
            continue
        with tempfile.TemporaryDirectory(prefix="check-pins-doc-selftest-") as directory:
            path = pathlib.Path(directory) / "PINS.md"
            path.write_text(drifted, encoding="utf-8")
            problems = check_doc(path, recorded)
        if problems:
            print(f"SELFTEST PASS: one-byte {label} drift rejected ({problems[0]})")
        else:
            print(f"SELFTEST FAIL: one-byte {label} drift was accepted")
            failures += 1
    if failures:
        print(f"SELFTEST: {failures} failure(s)")
        return 1
    print("SELFTEST: doc drift checks pass; working docs/PINS.md untouched")
    return 0


def write(sources, only=()):
    """Regenerate PINS.json from the source repositories, then verify it.

    `only` limits regeneration to the named pins. Every other recorded pin is
    carried through untouched, because re-pinning ONE library should not need a
    checkout of the other: a release job that ingests leafos is not obliged to
    have the family repos on disk, and it must not silently rewrite a pin it
    never looked at. Git-sourced pins read `git ls-tree` from their source;
    tarball-sourced pins read their vendored trees (a GitHub tarball has no
    .git to query).
    """
    full_record = load_recorded() or {}
    recorded = full_record.get("pins") or {}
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
        if pin.from_tarball:
            files = vendored_files(pin)
            entries = [(path, files[path]) for path in sorted(files)]
            pins[pin.name] = pin.record([manifest_line(sha, path) for path, sha in entries])
            print(
                f"wrote {pin.name}: {len(entries)} files from {pin.vendored} "
                f"(tarball pin at {pin.commit[:12]})"
            )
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

    if not only or CARGO_LOCK_ONLY in only:
        cargo = cargo_lock_record()
    else:
        cargo = full_record.get(CARGO_LOCK_KEY)
        if not isinstance(cargo, dict):
            raise SystemExit(f"check_pins: --only left {CARGO_LOCK_KEY} out, but no field exists")
    document = {
        "comment": (
            "Generated by tools/check_pins.py --write. Do not edit by hand: "
            "re-vendor the tree and regenerate both together (docs/PINS.md)."
        ),
        "manifestVersion": MANIFEST_VERSION,
        "vendoredAt": "third_party/",
        "pins": pins,
        CARGO_LOCK_KEY: cargo,
    }
    # Render before touching either file: a malformed doc must not leave a
    # half-updated manifest behind. Both writes use one in-memory snapshot.
    try:
        rendered = render_doc(document)
    except DocError as error:
        print(f"ERROR: {error}")
        return 1
    PINS_PATH.write_text(json.dumps(document, indent=2, sort_keys=False) + "\n")
    print(f"wrote {PINS_PATH.relative_to(REPO_ROOT)}")
    DOC_PATH.write_text(rendered, encoding="utf-8")
    print(f"wrote {DOC_PATH.relative_to(REPO_ROOT)}")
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
            "(repeatable; needs --write). 'cargo-lock' regenerates the Cargo.lock "
            "digest field without touching the vendored pins"
        ),
    )
    parser.add_argument(
        "--source",
        action="append",
        default=[],
        metavar="NAME=PATH",
        help="source repository for --write (default: the sibling of this checkout)",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="verify pins, bytes and the doc (the default mode)",
    )
    parser.add_argument(
        "--check-doc",
        action="store_true",
        help="verify the generated fields in docs/PINS.md without checking the trees",
    )
    parser.add_argument(
        "--write-doc",
        action="store_true",
        help="regenerate the generated fields in docs/PINS.md from third_party/PINS.json",
    )
    parser.add_argument(
        "--selftest",
        action="store_true",
        help="prove a one-byte doc drift fails, using a scratch copy of the doc",
    )
    args = parser.parse_args()

    sources = {}
    for item in args.source:
        name, _, path = item.partition("=")
        if not path:
            parser.error(f"--source wants NAME=PATH, got {item!r}")
        sources[name] = pathlib.Path(path).expanduser()

    known = {pin.name for pin in PINS} | {CARGO_LOCK_ONLY}
    unknown = set(args.only) - known
    if unknown:
        parser.error(f"--only wants one of {sorted(known)}, got {sorted(unknown)}")
    if args.only and not args.write:
        parser.error("--only changes what --write regenerates; pass --write too")
    if sum((args.write, args.check, args.check_doc, args.write_doc, args.selftest)) > 1:
        parser.error("choose one of --write, --check, --check-doc, --write-doc, --selftest")

    try:
        if args.selftest:
            return selftest()
        if args.write:
            return write(sources, set(args.only))
        if args.check:
            return verify()
        if args.write_doc:
            return write_doc()
        if args.check_doc:
            return verify_doc()
        return verify()
    except DocError as error:
        print(f"ERROR: {error}")
        return 1


if __name__ == "__main__":
    sys.exit(main())
