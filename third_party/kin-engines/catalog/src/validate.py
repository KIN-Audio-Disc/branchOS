"""kin-release-song/1 — dependency-free validator.

Pure Python 3 standard library. No clock, RNG, network, filesystem access or
import-time side effects. The schema is walked completely before an instance is
read: a keyword outside the supported subset is always an
UnsupportedKeywordError, never a silently ignored constraint.

Refusal strings are ``CODE <json-path>: <detail>``. The CLI prefixes them with
the instance file argument so a caller knows which document refused.
"""

from __future__ import annotations

import json
import re
import sys

SUPPORTED_KEYWORDS = frozenset({
    "$schema", "$id", "title", "description", "type", "required", "properties",
    "additionalProperties", "enum", "const", "pattern", "minimum", "maximum",
    "minLength", "maxLength", "items", "minItems", "maxItems", "uniqueItems",
})

_ASCII_FOLD = "^[ -~]+$"
_JSON_TYPES = frozenset({"null", "boolean", "object", "array", "number", "integer", "string"})
_IDENTIFIER = re.compile(r"[A-Za-z_$][A-Za-z0-9_$]*\Z")


class UnsupportedKeywordError(Exception):
    """A schema contains a keyword (or a form of one) this validator refuses."""

    def __init__(self, keyword: str, path: str, detail: str | None = None):
        self.keyword = keyword
        self.path = path
        self.detail = detail or "keyword is outside the supported JSON Schema subset"
        super().__init__(f"UNSUPPORTED_KEYWORD {path}: {keyword} — {self.detail}")


def _child(path: str, key: str | int) -> str:
    if isinstance(key, int):
        return f"{path}[{key}]"
    if _IDENTIFIER.fullmatch(key):
        return f"{path}.{key}"
    return f"{path}[{json.dumps(key, ensure_ascii=False)}]"


def _fmt(value: object) -> str:
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))


def _json_type(value: object) -> str:
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "boolean"
    if isinstance(value, str):
        return "string"
    if isinstance(value, int):
        return "integer"
    if isinstance(value, float):
        return "number"
    if isinstance(value, list):
        return "array"
    if isinstance(value, dict):
        return "object"
    return "unknown"


def _is_integer(value: object) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def _is_number(value: object) -> bool:
    return _is_integer(value) or isinstance(value, float)


def _matches_type(value: object, name: str) -> bool:
    actual = _json_type(value)
    if actual == name:
        return True
    return name == "number" and actual == "integer"


def _scan_schema(schema: object, path: str) -> None:
    """Walk every subschema before validation; refuse anything unsupported."""
    if isinstance(schema, list):
        for index, item in enumerate(schema):
            _scan_schema(item, _child(path, index))
        return
    if not isinstance(schema, dict):
        return

    for key, value in schema.items():
        if key not in SUPPORTED_KEYWORDS:
            raise UnsupportedKeywordError(key, _child(path, key))
        if key == "additionalProperties" and isinstance(value, dict):
            raise UnsupportedKeywordError(
                key, _child(path, key), "schema-valued additionalProperties is not supported")
        if key == "type":
            names = [value] if isinstance(value, str) else value
            if isinstance(names, list):
                for name in names:
                    if name not in _JSON_TYPES:
                        raise UnsupportedKeywordError(key, _child(path, key), f"type '{name}' is not supported")

    properties = schema.get("properties")
    if isinstance(properties, dict):
        for name, subschema in properties.items():
            # Report the schema's own JSON path, not the instance path.
            _scan_schema(subschema, _child(_child(path, "properties"), name))

    if "items" in schema:
        items = schema["items"]
        if isinstance(items, list):
            raise UnsupportedKeywordError(
                "items", _child(path, "items"), "tuple-form items is not supported")
        _scan_schema(items, _child(path, "items"))


def _fold_code(schema: dict, default: str) -> str:
    return "BAD_FOLD" if schema.get("pattern") == _ASCII_FOLD else default


def _validate_schema(schema: object, instance: object, path: str, out: list[str]) -> None:
    if not isinstance(schema, dict):
        return

    declared_type = schema.get("type")
    if declared_type is not None:
        names = [declared_type] if isinstance(declared_type, str) else list(declared_type)
        if not any(_matches_type(instance, name) for name in names):
            out.append(
                f"TYPE {path}: expected {'|'.join(names)}, got {_json_type(instance)}")
            return

    if "required" in schema and isinstance(instance, dict):
        for key in schema["required"]:
            if key not in instance:
                code = "MISSING_SCHEMA" if path == "$" and key == "schema" else "REQUIRED"
                out.append(f"{code} {path}: missing required property '{key}'")

    properties = schema.get("properties")
    if isinstance(properties, dict) and isinstance(instance, dict):
        for key, subschema in properties.items():
            if key in instance:
                _validate_schema(subschema, instance[key], _child(path, key), out)

    if schema.get("additionalProperties") is False and isinstance(instance, dict):
        declared = properties if isinstance(properties, dict) else {}
        for key in instance:
            if key not in declared:
                out.append(
                    f"ADDITIONAL_PROPERTY {_child(path, key)}: property '{key}' is not declared")

    if "const" in schema and instance != schema["const"]:
        out.append(f"CONST {path}: expected {_fmt(schema['const'])}, got {_fmt(instance)}")

    if "enum" in schema and not any(instance == option for option in schema["enum"]):
        out.append(f"ENUM {path}: {_fmt(instance)} is not in {_fmt(schema['enum'])}")

    if "pattern" in schema and isinstance(instance, str):
        if re.search(schema["pattern"], instance) is None:
            code = _fold_code(schema, "PATTERN")
            out.append(f"{code} {path}: {_fmt(instance)} does not match {_fmt(schema['pattern'])}")

    if _is_number(instance):
        if "minimum" in schema and instance < schema["minimum"]:
            out.append(f"MINIMUM {path}: {_fmt(instance)} is below {_fmt(schema['minimum'])}")
        if "maximum" in schema and instance > schema["maximum"]:
            out.append(f"MAXIMUM {path}: {_fmt(instance)} is above {_fmt(schema['maximum'])}")

    if isinstance(instance, str):
        if "minLength" in schema and len(instance) < schema["minLength"]:
            out.append(
                f"{_fold_code(schema, 'MIN_LENGTH')} {path}: length {len(instance)} is below "
                f"{schema['minLength']}")
        if "maxLength" in schema and len(instance) > schema["maxLength"]:
            out.append(f"MAX_LENGTH {path}: length {len(instance)} is above {schema['maxLength']}")

    if isinstance(instance, list):
        if "minItems" in schema and len(instance) < schema["minItems"]:
            out.append(f"MIN_ITEMS {path}: {len(instance)} items is below {schema['minItems']}")
        if "maxItems" in schema and len(instance) > schema["maxItems"]:
            out.append(f"MAX_ITEMS {path}: {len(instance)} items is above {schema['maxItems']}")
        if "items" in schema:
            for index, item in enumerate(instance):
                _validate_schema(schema["items"], item, _child(path, index), out)
        if schema.get("uniqueItems") is True:
            seen: list[str] = []
            for index, item in enumerate(instance):
                encoded = _fmt(item)
                if encoded in seen:
                    out.append(f"UNIQUE_ITEMS {_child(path, index)}: duplicate item {encoded}")
                else:
                    seen.append(encoded)


def _check_model(doc: dict) -> list[str]:
    """Invariants that JSON Schema cannot express, named the same as docs/RELEASE_SONG.md."""
    out: list[str] = []
    release = doc.get("release")
    songs = doc.get("songs")
    if not isinstance(release, dict) or not isinstance(songs, list):
        return out

    release_id = release.get("release_id")
    seen_keys: set[tuple[object, object]] = set()
    for index, song in enumerate(songs):
        if not isinstance(song, dict):
            continue
        base = _child("$.songs", index)
        key = (song.get("release_id"), song.get("track_no"))
        if key in seen_keys:
            out.append(
                f"DUPLICATE_TRACK_KEY {base}: ({key[0]}, {key[1]}) appears more than once")
        seen_keys.add(key)

        if song.get("release_id") != release_id:
            out.append(
                f"RELEASE_ID_MISMATCH {base}.release_id: {_fmt(song.get('release_id'))} != "
                f"release.release_id {_fmt(release_id)}")

        audio = song.get("audio")
        if not isinstance(audio, dict):
            continue
        sha256 = audio.get("sha256")
        if isinstance(sha256, str):
            expected_asset = int(sha256[:8], 16)
            if audio.get("asset_id") != expected_asset:
                out.append(
                    f"AUDIO_ASSET_ID_MISMATCH {base}.audio.asset_id: {_fmt(audio.get('asset_id'))} "
                    f"!= first four digest bytes {expected_asset}")
            expected_key = "audio/" + sha256 + ".mp3"
            if audio.get("key") != expected_key:
                out.append(
                    f"AUDIO_KEY_MISMATCH {base}.audio.key: {_fmt(audio.get('key'))} != {_fmt(expected_key)}")

        codec = audio.get("codec")
        if codec == "NONE":
            bad = [name for name, value in (
                ("channels", audio.get("channels")),
                ("sample_rate_hz", audio.get("sample_rate_hz")),
                ("asset_id", audio.get("asset_id")),
            ) if value != 0]
            if "sha256" in audio:
                bad.append("sha256")
            if bad:
                out.append(
                    f"NONE_WITH_PARAMETERS {base}.audio: codec NONE forbids {', '.join(bad)}")
        elif codec == "MP3":
            channels = audio.get("channels")
            if not (isinstance(channels, int) and not isinstance(channels, bool) and 1 <= channels <= 2):
                out.append(f"MP3_MISSING_PARAMETERS {base}.audio.channels: MP3 requires 1 or 2 channels")
            rate = audio.get("sample_rate_hz")
            if not (_is_number(rate) and rate > 0):
                out.append(f"MP3_MISSING_PARAMETERS {base}.audio.sample_rate_hz: MP3 requires a rate above 0")

        credits = song.get("credits")
        if isinstance(credits, list):
            for credit_index, credit in enumerate(credits):
                if not isinstance(credit, dict):
                    continue
                credit_path = _child(_child(base, "credits"), credit_index)
                role = credit.get("role")
                if role == "USER" and "role_name" not in credit:
                    out.append(
                        f"USER_CREDIT_ROLE_NAME_REQUIRED {credit_path}.role_name: "
                        "USER credit requires a role_name")
                elif role in ("PRODUCER", "WRITER") and "role_name" in credit:
                    out.append(
                        f"CREDIT_ROLE_NAME_FORBIDDEN {credit_path}.role_name: "
                        f"{role} credit must not carry a role_name")

        custom = song.get("custom")
        if isinstance(custom, list):
            names: set[str] = set()
            for custom_index, row in enumerate(custom):
                if not isinstance(row, dict):
                    continue
                name = row.get("name")
                if name in names:
                    out.append(
                        f"DUPLICATE_CUSTOM_NAME {_child(_child(base, 'custom'), custom_index)}.name: "
                        f"custom name {_fmt(name)} repeats")
                if isinstance(name, str):
                    names.add(name)

    cover = release.get("cover")
    if isinstance(cover, dict) and isinstance(cover.get("art"), list):
        for art_index, art in enumerate(cover["art"]):
            if not isinstance(art, dict):
                continue
            width, height, declared = art.get("w"), art.get("h"), art.get("bytes")
            if _is_integer(width) and _is_integer(height) and _is_integer(declared):
                expected = 2 * width * height
                if declared != expected:
                    out.append(
                        f"ART_BYTES_MISMATCH {_child(_child('$.release.cover.art', art_index), 'bytes')}: "
                        f"{declared} != 2*{width}*{height} = {expected}")
    return out


def validate(schema: object, instance: object) -> list[str]:
    """Return every named refusal; an empty list means the document is canonical."""
    _scan_schema(schema, "$")
    refusals: list[str] = []
    _validate_schema(schema, instance, "$", refusals)
    if refusals:
        return refusals
    return _check_model(instance) if isinstance(instance, dict) else refusals


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print("usage: python3 src/validate.py <schema.json> <instance.json>", file=sys.stderr)
        return 2
    with open(argv[1], "r", encoding="utf-8") as handle:
        schema = json.load(handle)
    with open(argv[2], "r", encoding="utf-8") as handle:
        instance = json.load(handle)
    refusals = validate(schema, instance)
    if not refusals:
        print(f"OK {argv[2]}")
        return 0
    for refusal in refusals:
        print(f"REFUSAL {argv[2]}: {refusal}")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
