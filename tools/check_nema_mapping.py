#!/usr/bin/env python3
"""Check the KDP -> Nema mapping manifest against its two authorities.

Authorities (neither is duplicated here):
  * the vendored KDP op table ``third_party/kin-engines/kdp/ops/ops.json``
    names every active wire op; the ABI-only row has no ``opcode``;
  * the vendored NemaGFX SDK headers under
    ``third_party/ThinkSi/NemaGFX_SDK/include/tsi/`` declare every candidate
    function the manifest claims.

This is a CONFORMANCE gate, not a pixel gate. There is no device capture, so
no op may be marked ``exact``: the ADR admission rule (byte-identical output
before a backend takes over an op) is still unproven for every raster op. The
pinned hash covers the canonical manifest, the ordered active op names and the
symbols resolved to their declaring headers; it detects drift, not pixels.

Run from anywhere::

    python3 tools/check_nema_mapping.py
"""

import json
import pathlib
import re
import sys

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
OPS_PATH = REPO_ROOT / "third_party" / "kin-engines" / "kdp" / "ops" / "ops.json"
MANIFEST_PATH = REPO_ROOT / "config" / "nema_op_map.json"
NEMA_INCLUDE = REPO_ROOT / "third_party" / "ThinkSi" / "NemaGFX_SDK" / "include" / "tsi"

MODES = ("nema", "engine", "no-equivalent")
# Pinned by one measured run of this checker. A drift is a hard failure.
PINNED_GOLDEN = "0x2ec3275d"
FNV_OFFSET = 0x811C9DC5
FNV_PRIME = 0x01000193
IDENT = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(")
SYMBOL_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")


class MappingError(Exception):
    """A named, non-zero exit from this gate."""


def die(code, message):
    raise MappingError(f"{code}: {message}")


def read_json(path):
    try:
        with path.open(encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        die("INPUT_UNREADABLE", f"{path.relative_to(REPO_ROOT)}: {exc}")


def active_wire_names(ops_doc):
    """The active wire ops, in table order; `log_i32` has no opcode."""
    rows = ops_doc.get("ops")
    if not isinstance(rows, list):
        die("OPS_TABLE_INVALID", "ops.json has no ops list")
    names = []
    for row in rows:
        if not isinstance(row, dict) or not isinstance(row.get("name"), str):
            die("OPS_TABLE_INVALID", "an op row has no string name")
        if row.get("opcode") is not None:
            names.append(row["name"])
    if len(set(names)) != len(names):
        die("OPS_DUPLICATE_NAME", "two active op rows share a name")
    return names


def strip_c_comments(text):
    """Blank C comments and literals while keeping bytes and newlines aligned."""
    out = []
    index = 0
    state = "code"
    while index < len(text):
        char = text[index]
        following = text[index + 1] if index + 1 < len(text) else ""
        if state == "code":
            if char == "/" and following == "*":
                out.extend((" ", " "))
                state = "block"
                index += 2
                continue
            if char == "/" and following == "/":
                out.extend((" ", " "))
                state = "line"
                index += 2
                continue
            if char in ('"', "'"):
                state = "string" if char == '"' else "char"
            out.append(char)
            index += 1
        elif state == "line":
            out.append("\n" if char == "\n" else " ")
            if char == "\n":
                state = "code"
            index += 1
        elif state == "block":
            if char == "*" and following == "/":
                out.extend((" ", " "))
                state = "code"
                index += 2
                continue
            out.append("\n" if char == "\n" else " ")
            index += 1
        else:  # string or char literal: a ')' inside one is not a delimiter
            out.append(char)
            if char == "\\" and index + 1 < len(text):
                out.append(text[index + 1])
                index += 2
                continue
            if (state == "string" and char == '"') or (state == "char" and char == "'"):
                state = "code"
            index += 1
    return "".join(out)


def closing_paren(text, opening):
    depth = 0
    for index in range(opening, len(text)):
        if text[index] == "(":
            depth += 1
        elif text[index] == ")":
            depth -= 1
            if depth == 0:
                return index
    return None


def declared_functions(text):
    r"""Function names declared in comment-stripped header text.

    A declaration is an identifier, a balanced parameter list and a semicolon;
    this ignores Doxygen `\see nema_print()` prose and calls inside bodies.
    """
    names = set()
    for match in IDENT.finditer(text):
        end = closing_paren(text, match.end() - 1)
        if end is None:
            continue
        cursor = end + 1
        while cursor < len(text) and text[cursor].isspace():
            cursor += 1
        while text.startswith("__attribute__", cursor):
            attribute = cursor + len("__attribute__")
            while attribute < len(text) and text[attribute].isspace():
                attribute += 1
            if attribute >= len(text) or text[attribute] != "(":
                break
            attribute_end = closing_paren(text, attribute)
            if attribute_end is None:
                break
            cursor = attribute_end + 1
            while cursor < len(text) and text[cursor].isspace():
                cursor += 1
        if cursor < len(text) and text[cursor] == ";":
            names.add(match.group(1))
    return names


def validate_manifest(manifest, active):
    if not isinstance(manifest, dict):
        die("MANIFEST_SHAPE", "manifest root must be a JSON object")
    manifest_names = set(manifest)
    missing = sorted(set(active) - manifest_names)
    extra = sorted(manifest_names - set(active))
    if missing:
        die("OP_MISSING", "manifest is missing active op name(s): " + ", ".join(missing))
    if extra:
        die(
            "OP_EXTRA",
            "manifest has name(s) that are not active wire ops (renamed or stale): "
            + ", ".join(extra),
        )

    for op in active:
        entry = manifest[op]
        if not isinstance(entry, dict):
            die("ENTRY_SHAPE", f"{op}: entry must be a JSON object")
        mode = entry.get("mode")
        if mode not in MODES:
            die("MODE_INVALID", f"{op}: unknown mode {mode!r}; expected one of {MODES}")
        fidelity = entry.get("fidelity")
        if fidelity == "exact":
            die(
                "FIDELITY_EXACT_NO_GOLDEN",
                f"{op}: fidelity 'exact' is refused — no device pixel golden exists "
                "yet; byte-exactness needs an owner flash/capture",
            )
        if mode == "nema":
            if fidelity != "golden-required":
                die(
                    "FIDELITY_INVALID",
                    f"{op}: nema fidelity must be 'golden-required', got {fidelity!r}",
                )
            symbols = entry.get("symbols")
            headers = entry.get("headers")
            if not isinstance(symbols, list) or not symbols:
                die("SYMBOLS_SHAPE", f"{op}: nema symbols must be a non-empty list")
            if not isinstance(headers, list) or not headers:
                die("HEADERS_SHAPE", f"{op}: nema headers must be a non-empty list")
            if len(symbols) != len(set(symbols)) or len(headers) != len(set(headers)):
                die("ENTRY_DUPLICATE", f"{op}: duplicate symbol or header in entry")
            for symbol in symbols:
                if not isinstance(symbol, str) or not SYMBOL_RE.fullmatch(symbol):
                    die("SYMBOL_INVALID", f"{op}: invalid Nema symbol {symbol!r}")
        else:
            if "symbols" in entry or "headers" in entry:
                die(
                    "MODE_NO_SYMBOLS",
                    f"{op}: mode {mode!r} must not claim symbols or headers",
                )
            reason = entry.get("reason")
            if not isinstance(reason, str) or not reason.strip():
                die("REASON_MISSING", f"{op}: mode {mode!r} needs a non-empty reason")


def resolve_symbols(manifest, active):
    """Prove every claimed symbol is declared in a listed vendored header."""
    declarations = {}
    resolved = {}
    for op in active:
        entry = manifest[op]
        if entry["mode"] != "nema":
            continue
        found = {}
        for header in entry["headers"]:
            if (
                not isinstance(header, str)
                or not header.endswith(".h")
                or pathlib.PurePosixPath(header).is_absolute()
                or ".." in header.split("/")
                or header.startswith("/")
            ):
                die("HEADER_PATH", f"{op}: invalid header path {header!r}")
            path = NEMA_INCLUDE / header
            if not path.is_file():
                die(
                    "HEADER_MISSING",
                    f"{op}: vendored header "
                    f"third_party/ThinkSi/NemaGFX_SDK/include/tsi/{header} does not exist",
                )
            if header not in declarations:
                try:
                    text = path.read_text(encoding="utf-8")
                except (OSError, UnicodeError) as exc:
                    die("HEADER_UNREADABLE", f"{op}: {header}: {exc}")
                declarations[header] = declared_functions(strip_c_comments(text))
        for symbol in entry["symbols"]:
            declaring = sorted(
                header for header in entry["headers"] if symbol in declarations[header]
            )
            if not declaring:
                die(
                    "SYMBOL_NOT_DECLARED",
                    f"{op}: {symbol} is not declared in listed header(s) "
                    + ", ".join(entry["headers"]),
                )
            found[symbol] = declaring
        for header in entry["headers"]:
            if not any(header in owners for owners in found.values()):
                die(
                    "HEADER_UNUSED",
                    f"{op}: listed header {header} declares none of the entry's symbols",
                )
        resolved[op] = [{"symbol": symbol, "headers": found[symbol]} for symbol in sorted(found)]
    return resolved


def fnv1a32(data):
    digest = FNV_OFFSET
    for byte in data:
        digest ^= byte
        digest = (digest * FNV_PRIME) & 0xFFFFFFFF
    return f"0x{digest:08x}"


def canonical_hash(manifest, active, resolved):
    canonical = json.dumps(
        {
            "active_names": active,
            "manifest": manifest,
            "resolved_symbols": resolved,
        },
        ensure_ascii=True,
        separators=(",", ":"),
        sort_keys=True,
    )
    return fnv1a32(canonical.encode("utf-8"))


def run():
    active = active_wire_names(read_json(OPS_PATH))
    manifest = read_json(MANIFEST_PATH)
    validate_manifest(manifest, active)
    resolved = resolve_symbols(manifest, active)
    golden = canonical_hash(manifest, active, resolved)
    print(f"FNV-1a/32 {golden}")
    if golden != PINNED_GOLDEN:
        die(
            "GOLDEN_DRIFT",
            f"pinned {PINNED_GOLDEN} does not match measured {golden}; "
            "the manifest, wire names or resolved symbols changed",
        )

    counts = {mode: 0 for mode in MODES}
    for op in active:
        counts[manifest[op]["mode"]] += 1
    golden_required = sum(1 for op in active if manifest[op].get("fidelity") == "golden-required")
    print(f"active ops: {len(active)}")
    print("modes: " + " ".join(f"{mode}={counts[mode]}" for mode in MODES))
    print(f"golden-required: {golden_required}  exact: 0")
    print("PIXEL GOLDEN PENDING — mapping conformance only")


def main():
    try:
        run()
    except MappingError as exc:
        print(f"FAIL {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
