"""The v8 creative GUEST derivation family, split at check_generated.py:1727.

Derived verbatim from tools/check_generated.py. Produces
src/generated/guest_wasm.inc, src/generated/leafos_symbols.c and
src/generated/albatross_symbols.c from the pinned leafOS guest; never an
authority of its own, and never reads src/ or tools/ as one.
"""

import hashlib
import json
import re

from .pins import CREATIVE_DIR, PINS_PATH, REPO_ROOT, PinUnusable

# ---------------------------------------------------------------------------
# The v8 creative GUEST (leafOS v0.37.1, 02d48dd):
# src/generated/guest_wasm.inc, src/generated/leafos_symbols.c and
# src/generated/albatross_symbols.c
#
# The guest draws by CALLING DOORS on an adopted core; it does not emit a byte
# stream the host replays. Three artefacts come out of ONE pinned module:
#
#   guest_wasm.inc        the guest's bytes as C, plus the abi and the memory
#                         limits the derivation reads out of those same bytes.
#   leafos_symbols.c      the NativeSymbol[] WAMR binds module "leafos" with:
#                         79 doors (74 core imports + 5 host helpers) and the
#                         refused names. The shipped guest imports 27 of them.
#   albatross_symbols.c   the three host-projection doors the shipped PLAYING
#                         page imports from module "albatross" instead: the two
#                         signed-seconds reads and the one play/pause flip. They
#                         stay out of the 79-door handshake table so a guest that
#                         does not use them keeps the same ABI.
#
# Nothing here trusts a download. The guest bytes are checked against the pin
# JSON's own size and sha256; the pin's abi, memory limits and import list are
# re-derived from the module's sections; and every signature the table hands
# WAMR is cross-checked against BOTH the pin's generated AS facade (what the
# guest compiled against) and the C declaration WAMR will actually call.
# ---------------------------------------------------------------------------
LEAFOS_DIR = REPO_ROOT / "third_party" / "leafos"
SKETCH_API = LEAFOS_DIR / "tools" / "sketch-api.json"
SKETCH_FACADE = LEAFOS_DIR / "src" / "generated" / "sketch.generated.ts"
LEAFOS_WASM_H = LEAFOS_DIR / "include" / "leafos" / "leafos_wasm.h"
LEAFOS_ABI_H = LEAFOS_DIR / "include" / "leafos" / "leafos_abi.generated.h"
ADOPT_WASM = CREATIVE_DIR / "leafos-adopt.wasm"
ADOPT_PIN = CREATIVE_DIR / "leafos-adopt.pin.json"
ADOPT_INC = REPO_ROOT / "src" / "generated" / "guest_wasm.inc"
SYMBOLS_C = REPO_ROOT / "src" / "generated" / "leafos_symbols.c"
ALBATROSS_SYMBOLS_C = REPO_ROOT / "src" / "generated" / "albatross_symbols.c"
# This template's own header: it declares the five leafos host helpers and the
# three albatross doors the guest imports, because leafos does not define them.
CREATIVE_GUEST_H = REPO_ROOT / "src" / "creative_guest.h"

# The ONLY non-leafos import module the device binds. The six names and their
# signatures come from the pinned guest's own import section; the generator
# refuses every other name, every other signature and every other foreign
# module. The three ping-pong doors are bound here as named refusals because
# this image compiles no noctilio transport (src/creative_guest.c).
ALBATROSS_MODULE = "albatross"
ALBATROSS_DOORS = (
    "alb_as_media_duration",
    "alb_as_media_position",
    "alb_as_toggle",
    "alb_as_pingpong_start",
    "alb_as_pingpong_stop",
    "alb_as_pingpong_status",
)
ALBATROSS_SIGNATURES = {
    "alb_as_media_duration": "()i",
    "alb_as_media_position": "()i",
    "alb_as_toggle": "()i",
    "alb_as_pingpong_start": "(ii)i",
    "alb_as_pingpong_stop": "()i",
    "alb_as_pingpong_status": "()i",
}

# wasm's value types in WAMR's signature letters (wasm_export.h: 'i' i32,
# 'I' i64, 'f' f32, 'F' f64). A door argument that is none of these has no
# letter, and that is a refusal rather than a guess.
_WASM_VALUE_LETTERS = {0x7F: "i", 0x7E: "I", 0x7D: "f", 0x7C: "F"}
# The AS facade spells the same types, and `u32` is i32 on the wire (a wasm32
# export cannot carry a u32), exactly as the pin's own generator documents.
_AS_TYPE_LETTERS = {"i32": "i", "u32": "i", "i64": "I", "f32": "f", "f64": "F"}


def _uleb(blob, at):
    """One unsigned LEB128 and the position after it (wasm's own encoding)."""
    value = 0
    shift = 0
    while True:
        if at >= len(blob):
            raise PinUnusable("guest wasm: truncated LEB128")
        byte = blob[at]
        at += 1
        value |= (byte & 0x7F) << shift
        if byte & 0x80 == 0:
            return value, at
        shift += 7
        if shift > 35:
            raise PinUnusable("guest wasm: LEB128 longer than 5 bytes")


def _wasm_signature(params, results):
    """A function type as WAMR's signature string: 'i' i32, 'I' i64, ...

    A void result carries NO letter after the ')', which is what WAMR's own
    check_symbol_signature reads (it only looks for a result letter when the
    wasm type has one).
    """
    letters = "".join(_WASM_VALUE_LETTERS.get(kind, "?") for kind in params)
    if "?" in letters:
        raise PinUnusable(f"guest wasm: a parameter type is not i32/i64/f32/f64 ({params})")
    if not results:
        return f"({letters})"
    if len(results) != 1 or results[0] not in _WASM_VALUE_LETTERS:
        raise PinUnusable(f"guest wasm: an unbindable result type ({results})")
    return f"({letters}){_WASM_VALUE_LETTERS[results[0]]}"


def _guest_wasm_facts(blob):
    """The module's own import/export/memory facts, read from its sections.

    The pin JSON states all three, and this gate must not take them on trust:
    a swapped or hand-edited module whose JSON was edited to match would
    otherwise hand WAMR a table built for a different guest.
    """
    if blob[:4] != b"\x00asm" or len(blob) < 8:
        raise PinUnusable("guest wasm: not a wasm module (no \\0asm magic)")
    if blob[4:8] != b"\x01\x00\x00\x00":
        raise PinUnusable("guest wasm: not wasm binary version 1")
    types = []
    imports = []
    exports = []
    memory = None
    at = 8
    while at < len(blob):
        section = blob[at]
        at += 1
        size, at = _uleb(blob, at)
        end = at + size
        if end > len(blob):
            raise PinUnusable(f"guest wasm: section {section} overruns the module")
        if section == 1:
            count, pos = _uleb(blob, at)
            for _ in range(count):
                if blob[pos] != 0x60:
                    raise PinUnusable("guest wasm: a type is not a function type")
                pos += 1
                nparams, pos = _uleb(blob, pos)
                params = list(blob[pos : pos + nparams])
                pos += nparams
                nresults, pos = _uleb(blob, pos)
                results = list(blob[pos : pos + nresults])
                pos += nresults
                types.append((params, results))
        elif section == 2:
            count, pos = _uleb(blob, at)
            for _ in range(count):
                length, pos = _uleb(blob, pos)
                module = blob[pos : pos + length].decode("utf-8")
                pos += length
                length, pos = _uleb(blob, pos)
                name = blob[pos : pos + length].decode("utf-8")
                pos += length
                kind = blob[pos]
                pos += 1
                if kind != 0:
                    raise PinUnusable(
                        f"guest wasm: {module}.{name} is not a function import; the "
                        "device binds functions and nothing else"
                    )
                index, pos = _uleb(blob, pos)
                if index >= len(types):
                    raise PinUnusable(f"guest wasm: {module}.{name} names no known type")
                params, results = types[index]
                imports.append((module, name, _wasm_signature(params, results)))
        elif section == 5:
            count, pos = _uleb(blob, at)
            if count != 1:
                raise PinUnusable(f"guest wasm: {count} memories; the device binds one")
            flags = blob[pos]
            pos += 1
            initial, pos = _uleb(blob, pos)
            maximum = None
            if flags & 0x01:
                maximum, pos = _uleb(blob, pos)
            memory = (initial, maximum)
        elif section == 7:
            count, pos = _uleb(blob, at)
            for _ in range(count):
                length, pos = _uleb(blob, pos)
                exports.append(blob[pos : pos + length].decode("utf-8"))
                pos += length
                pos += 1  # the export kind
                _index, pos = _uleb(blob, pos)
        at = end
    return {"imports": imports, "exports": exports, "memory": memory}


def _adopted_guest():
    """The pinned guest bytes, its pin, and the facts read out of the bytes."""
    try:
        blob = ADOPT_WASM.read_bytes()
        pin = json.loads(ADOPT_PIN.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PinUnusable(f"assets/creative: {error}") from error
    digest = hashlib.sha256(blob).hexdigest()
    if len(blob) != pin.get("wasmBytes") or digest != pin.get("wasmSha256"):
        raise PinUnusable(
            "assets/creative/leafos-adopt.wasm disagrees with its pin: "
            f"{len(blob)} B / {digest}, pin says {pin.get('wasmBytes')} B / "
            f"{pin.get('wasmSha256')}"
        )
    facts = _guest_wasm_facts(blob)
    declared = sorted(pin.get("imports") or [])
    actual = sorted(f"{module}.{name}" for module, name, _signature in facts["imports"])
    if declared != actual:
        raise PinUnusable(
            "leafos-adopt.pin.json: the pin's import list is not the module's "
            f"(pin {len(declared)}, module {len(actual)})"
        )
    if sorted(pin.get("exports") or []) != sorted(facts["exports"]):
        raise PinUnusable("leafos-adopt.pin.json: the pin's export list is not the module's")
    pinned_memory = pin.get("memory") or {}
    if facts["memory"] is None:
        raise PinUnusable("guest wasm: the module declares no memory")
    initial, maximum = facts["memory"]
    if (initial, maximum) != (pinned_memory.get("initialPages"), pinned_memory.get("maximumPages")):
        raise PinUnusable(
            "leafos-adopt.pin.json: the pin's memory limits are not the module's "
            f"({initial}/{maximum} in the bytes)"
        )
    if maximum != initial or pinned_memory.get("fixed") is not True:
        # memory.grow is what makes WAMR MOVE linear memory, which is exactly why
        # the five pointer-retaining doors are refused. A guest whose memory can
        # grow is refused here rather than at the first stale offset.
        raise PinUnusable(
            f"guest wasm: memory is {initial}/{maximum} pages and not FIXED; a guest "
            "whose linear memory may move cannot be adopted"
        )
    return blob, pin, facts


def _sketch_facade_signatures():
    """The 79 wasm signatures, from the pin's generated AS facade.

    sketch-api.json declares every door's parameters but NOT the five host
    helpers' return type (they are host imports; the pin records no result for
    them). The facade is what the guest actually compiled against -- asc emits
    the import type from the declaration below -- so it is the one authority
    that states all 81 signatures, and it is generated from that same JSON by
    the pin's own tools/gen-sketch-bindings.mjs.
    """
    try:
        text = SKETCH_FACADE.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{SKETCH_FACADE.relative_to(REPO_ROOT)}: {error}") from error
    pattern = re.compile(
        r'@external\("([\w]+)",\s*"(\w+)"\)\s*\n\s*declare function \w+\(([^)]*)\)'
        r"\s*(?::\s*(\w+))?;"
    )
    found = {}
    for module, name, params, result in pattern.findall(text):
        if module != "leafos":
            raise PinUnusable(f"{name}: the facade imports it from module {module!r}")
        letters = []
        for param in (piece.strip() for piece in params.split(",")):
            if not param:
                continue
            kind = param.split(":")[-1].strip()
            if kind not in _AS_TYPE_LETTERS:
                raise PinUnusable(f"{name}: parameter type {kind!r} has no wasm letter")
            letters.append(_AS_TYPE_LETTERS[kind])
        tail = ""
        if result is not None and result != "void":
            if result not in _AS_TYPE_LETTERS:
                raise PinUnusable(f"{name}: result type {result!r} has no wasm letter")
            tail = _AS_TYPE_LETTERS[result]
        found[name] = "(" + "".join(letters) + ")" + tail
    return found


def _c_door_declarations(path, exported):
    """name -> (return type, [parameter types]) for one header's lk_wasm_* doors.

    These are the C functions WAMR will CALL. A declaration whose arity or
    return kind disagrees with the wasm type is a crash at the first door call,
    not a compile error, so it is checked here by name. `exported` selects the
    pinned leafos header (every door carries LK_WASM_EXPORT) or this template's
    own host-helper header (plain prototypes).
    """
    try:
        text = path.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{path.relative_to(REPO_ROOT)}: {error}") from error
    text = re.sub(r"/\*[\s\S]*?\*/", " ", text)
    text = re.sub(r"//[^\n]*", " ", text)
    prefix = r"LK_WASM_EXPORT\s+" if exported else ""
    pattern = re.compile(prefix + r"([A-Za-z_][\w\s\*]*?)\b(lk_wasm_\w+)\s*\(([^;{]*?)\)\s*;")
    found = {}
    for result, name, params in pattern.findall(text):
        inside = params.strip()
        args = [] if inside in ("", "void") else [a.strip() for a in inside.split(",")]
        found[name] = (result.strip(), args)
    return found


def _leafos_door_table():
    """The 81-door table and the refused names, cross-checked against the pin.

    Three authorities, and a disagreement between any two is a refusal:

      sketch-api.json      the door surface: names, parameters, cArity, the
                           refused list, the abi and the module name.
      sketch.generated.ts  the wasm signature of every door (see
                           _sketch_facade_signatures).
      leafos_wasm.h        the C declaration of every core door -- the function
                           pointer the NativeSymbol hands WAMR.
    """
    try:
        api = json.loads(SKETCH_API.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PinUnusable(f"{SKETCH_API.relative_to(REPO_ROOT)}: {error}") from error
    module = api.get("module")
    if not isinstance(module, str) or not module:
        raise PinUnusable("sketch-api.json: no import module name")
    abi = api.get("abi")
    core_rows = api.get("imports") or []
    host_rows = api.get("hostImports") or []
    refused = api.get("refusedDoors") or []
    if not isinstance(refused, list) or not refused:
        raise PinUnusable(
            "sketch-api.json: no refusedDoors; an empty refusal list is a claim nothing checks"
        )
    facade = _sketch_facade_signatures()
    declarations = _c_door_declarations(LEAFOS_WASM_H, exported=True)
    host_declarations = _c_door_declarations(CREATIVE_GUEST_H, exported=False)

    doors = []
    for kind, rows in (("core", core_rows), ("host", host_rows)):
        for row in rows:
            name = row.get("export")
            if not isinstance(name, str) or not name.startswith("lk_wasm_"):
                raise PinUnusable(f"sketch-api.json: {name!r} is not an lk_wasm_* door")
            if name not in facade:
                raise PinUnusable(f"{name}: the pin's AS facade declares no such extern")
            signature = facade[name]
            params = row.get("externParams") or []
            letters = "".join(_AS_TYPE_LETTERS[type_name] for _param, type_name in params)
            if signature[: signature.index(")") + 1] != f"({letters})":
                raise PinUnusable(
                    f"{name}: sketch-api.json declares {len(params)} parameter(s), the "
                    f"facade's signature {signature} is not that many"
                )
            if kind == "core":
                if name not in declarations:
                    raise PinUnusable(
                        f"{name}: a core door must be an LK_WASM_EXPORT in leafos_wasm.h "
                        "(the function WAMR calls)"
                    )
                result, args = declarations[name]
                if len(args) != len(params):
                    raise PinUnusable(
                        f"{name}: leafos_wasm.h declares {len(args)} parameter(s), the door "
                        f"table {len(params)}"
                    )
                for arg in args:
                    if arg.split()[0] not in ("int32_t", "uint32_t"):
                        raise PinUnusable(
                            f"{name}: leafos_wasm.h parameter {arg!r} is not a 32-bit word; "
                            "WAMR passes i32 and nothing else here"
                        )
                declared_void = result == "void"
                door_void = signature.endswith(")")
                if declared_void != door_void:
                    raise PinUnusable(
                        f"{name}: leafos_wasm.h returns {result!r} but the wasm signature "
                        f"{signature} disagrees about the result"
                    )
            else:
                if name in declarations:
                    raise PinUnusable(f"{name}: a host helper must not also be a leafos export")
                if name not in host_declarations:
                    raise PinUnusable(
                        f"{name}: a host helper must be declared in creative_guest.h "
                        "(the function this device implements)"
                    )
                result, args = host_declarations[name]
                if len(args) != len(params):
                    raise PinUnusable(
                        f"{name}: creative_guest.h declares {len(args)} parameter(s), the "
                        f"door table {len(params)}"
                    )
            doors.append((name, signature, kind, result))

    names = [name for name, _signature, _kind, _result in doors]
    if len(set(names)) != len(names):
        raise PinUnusable("sketch-api.json: one door is declared twice")
    if len(set(refused)) != len(refused):
        raise PinUnusable("sketch-api.json: one refused door is named twice")
    for name in refused:
        if name in names:
            raise PinUnusable(f"{name}: a refused door cannot also be a door the guest is offered")
        if name not in declarations:
            raise PinUnusable(
                f"{name}: refusedDoors must name a real LK_WASM_EXPORT in leafos_wasm.h"
            )
    # LK_WASM_ABI carries the door COUNT in its low half: a door added or removed
    # without bumping it is an arithmetic disagreement, not a guest discovering it
    # at the first call.
    if not isinstance(abi, int) or abi <= 0:
        raise PinUnusable(f"sketch-api.json: abi {abi!r} is not one positive i32")
    if abi & 0xFFFF != len(doors):
        raise PinUnusable(
            f"sketch-api.json: abi {abi} counts {abi & 0xFFFF} door(s), the table has {len(doors)}"
        )
    try:
        header = LEAFOS_ABI_H.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{LEAFOS_ABI_H.relative_to(REPO_ROOT)}: {error}") from error
    declared_abi = re.search(r"#define\s+LK_WASM_ABI\s+(\d+)", header)
    if not declared_abi:
        raise PinUnusable("leafos_abi.generated.h: no LK_WASM_ABI to compare the pin's abi with")
    if int(declared_abi.group(1)) != abi:
        raise PinUnusable(
            f"leafos_abi.generated.h: LK_WASM_ABI is {declared_abi.group(1)}, "
            f"sketch-api.json says {abi}"
        )
    return {
        "module": module,
        "abi": abi,
        "doors": doors,
        "refused": list(refused),
    }


def derive_guest_wasm():
    """src/generated/guest_wasm.inc: the adopted guest as C bytes.

    Same shape as every other generated C array here, and for the same reason:
    the device cannot open a file and must not fetch an unpinned sketch at boot,
    so the bytes the host test instantiates are the bytes flashed in the image.
    The abi and the memory limits beside them are the pin's claims RE-DERIVED
    from these bytes, so no C source spells an ABI or a page count by hand.
    """
    blob, pin, facts = _adopted_guest()
    table = _leafos_door_table()
    digest = hashlib.sha256(blob).hexdigest()
    if pin.get("abi") != table["abi"]:
        raise PinUnusable(
            f"leafos-adopt.pin.json: abi {pin.get('abi')} is not the door table's {table['abi']}"
        )
    if pin.get("module") != table["module"]:
        raise PinUnusable(
            f"leafos-adopt.pin.json: module {pin.get('module')!r} is not the door table's "
            f"{table['module']!r}"
        )
    by_name = {name: signature for name, signature, _kind, _result in table["doors"]}
    refused = set(table["refused"])
    albatross_seen = []
    for module, name, signature in facts["imports"]:
        if module == ALBATROSS_MODULE:
            if name not in ALBATROSS_DOORS:
                raise PinUnusable(
                    f"guest wasm: imports {module}.{name}, which is not one of the "
                    f"the named Albatross doors {ALBATROSS_DOORS}"
                )
            if signature != ALBATROSS_SIGNATURES[name]:
                raise PinUnusable(
                    f"guest wasm: imports {module}.{name} as {signature}, the host "
                    f"projection declares {ALBATROSS_SIGNATURES[name]}"
                )
            albatross_seen.append(name)
            continue
        if module != table["module"]:
            raise PinUnusable(
                f"guest wasm: imports from module {module!r}, not {table['module']!r} "
                f"or the one named exception {ALBATROSS_MODULE!r}"
            )
        if name in refused:
            raise PinUnusable(
                f"guest wasm: imports the REFUSED door {name}; a guest that binds by "
                "pointer is device-incompatible"
            )
        if name not in by_name:
            raise PinUnusable(f"guest wasm: imports {name}, which no door in the table declares")
        if by_name[name] != signature:
            raise PinUnusable(
                f"guest wasm: imports {name} as {signature}, the door table declares "
                f"{by_name[name]}"
            )
    if sorted(albatross_seen) != sorted(ALBATROSS_DOORS):
        raise PinUnusable(
            f"guest wasm: Albatross imports {sorted(albatross_seen)}, the shipped "
            f"player declares {sorted(ALBATROSS_DOORS)}"
        )
    initial, maximum = facts["memory"]
    rows = []
    for at in range(0, len(blob), 16):
        rows.append("    " + ", ".join(f"0x{byte:02X}U" for byte in blob[at : at + 16]) + ",")
    header = [
        "/* GENERATED from tools/check_generated.py - do not edit by hand. */",
        "/* Provenance: assets/creative/leafos-adopt.pin.json, the",
        f" * {pin.get('artefact')} of {pin.get('repo')} {pin.get('tag')}; sha256 {digest}.",
        " *",
        " * The v8 creative GUEST: it draws by CALLING DOORS on an adopted core, so",
        " * this array is instantiated (src/creative_guest.c), not replayed. It is",
        " * the DEFAULT UI's module (src/ui_source_as.c) since the E6 cutover.",
        " *",
        " * The abi, the page count and the import count below are re-derived from",
        " * these bytes on every check_generated run, so a swapped module and a",
        " * matching-looking pin fail this gate by name.",
        " */",
        "#ifndef AP510_GENERATED_GUEST_WASM_INC",
        "#define AP510_GENERATED_GUEST_WASM_INC",
        "",
        "#include <stdint.h>",
        "",
        f"#define LEAFOS_ADOPT_WASM_BYTES {len(blob)}U",
        f'#define LEAFOS_ADOPT_WASM_SHA256 "{digest}"',
        f"#define LEAFOS_ADOPT_ABI {table['abi']}U",
        f"#define LEAFOS_ADOPT_MEMORY_PAGES {initial}U",
        f"#define LEAFOS_ADOPT_MEMORY_MAX_PAGES {maximum}U",
        f"#define LEAFOS_ADOPT_IMPORT_COUNT {len(facts['imports'])}U",
        "",
        "static const uint8_t g_leafos_adopt_wasm[LEAFOS_ADOPT_WASM_BYTES] = {",
        *rows,
        "};",
        "",
        "#endif /* AP510_GENERATED_GUEST_WASM_INC */",
        "",
    ]
    return "\n".join(header)


def _leafos_pin_identity():
    """(commit, tag) of the vendored leafos tree, from the generated manifest."""
    try:
        recorded = json.loads(PINS_PATH.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PinUnusable(f"{PINS_PATH.relative_to(REPO_ROOT)}: {error}") from error
    entry = (recorded.get("pins") or {}).get("leafos") or {}
    commit = entry.get("commit")
    tag = entry.get("tag")
    if not commit:
        raise PinUnusable(f"{PINS_PATH.relative_to(REPO_ROOT)}: no leafos pin recorded")
    return commit, tag or "untagged"


def derive_leafos_symbols():
    """src/generated/leafos_symbols.c: the NativeSymbol[] for module "leafos".

    The table is the FULL 79-door surface (74 core imports + 5 host helpers),
    not the 23 the shipped guest happens to import: WAMR resolves what the
    module asks for and a guest built against a narrower surface must not need
    a second table here. `.symbol` is the pin's `export` (lk_wasm_*), never the
    AS name -- WAMR resolves an import by its wasm field name.
    """
    table = _leafos_door_table()
    commit, tag = _leafos_pin_identity()
    doors = table["doors"]
    core_count = sum(1 for _name, _signature, kind, _result in doors if kind == "core")
    host_count = len(doors) - core_count

    # ONE WRAPPER PER DOOR, and the wrapper is not optional. WAMR's native
    # calling convention puts the exec_env pointer FIRST (wasm_runtime_common.c
    # wasm_runtime_invoke_native: "argv1[j++] = exec_env" before the wasm
    # parameters) and the signature string describes the WASM parameters only.
    # A door registered bare would therefore be handed exec_env as its first
    # argument and every parameter one place to the left -- a wrong picture, not
    # a compile error. The wrapper is the translation, and it is generated so it
    # cannot be forgotten for a door added later.
    wrappers = []
    rows = []
    for name, signature, kind, declared_result in doors:
        source = "leafos_wasm.h" if kind == "core" else "src/creative_guest.c"
        letters = signature[1 : signature.index(")")]
        result = signature[signature.index(")") + 1 :]
        # The wrapper returns the DECLARED C type (int32_t or uint32_t), never a
        # flattened int32_t: a uint32_t door returned as int32_t is a narrowing
        # conversion clang-tidy refuses, and the value is a bit pattern anyway.
        c_result = declared_result
        if c_result not in ("int32_t", "uint32_t", "void"):
            raise PinUnusable(f"{name}: {c_result!r} is not a door return type")
        if (c_result == "void") != (result == ""):
            raise PinUnusable(
                f"{name}: the C declaration returns {c_result} but the wasm signature "
                f"{signature} disagrees"
            )
        params = ", ".join(f"uint32_t arg{i}" for i in range(len(letters)))
        args = ", ".join(f"(int32_t)arg{i}" for i in range(len(letters)))
        forward = f"{name}({args})" if args else f"{name}()"
        call = f"return {forward};" if c_result != "void" else f"{forward};"
        wrapper = f"wasm_door_{name}"
        wrappers.extend(
            [
                f"/* {source} */",
                f"static {c_result} {wrapper}(wasm_exec_env_t exec_env"
                + (f", {params}" if params else "")
                + ") {",
                "    (void)exec_env;",
                f"    {call}",
                "}",
                "",
            ]
        )
        # The cast goes through uintptr_t: a direct function-pointer to
        # object-pointer conversion is not ISO C, and the device build compiles
        # with -Wpedantic -Werror. WAMR's own EXPORT_WASM_API macro does the
        # direct cast; this file cannot afford it.
        rows.append(f'    {{"{name}", (void *)(uintptr_t){wrapper}, "{signature}", NULL}},')
    refused_rows = [f'    "{name}",' for name in table["refused"]]
    count = len(doors)
    return "\n".join(
        [
            "/* SPDX-License-Identifier: BSD-3-Clause */",
            "/* GENERATED from tools/check_generated.py - do not edit by hand.",
            " *",
            f" * Provenance: {SKETCH_API.relative_to(REPO_ROOT)}, the door surface of",
            f" * leafos {tag} at commit {commit}",
            " * (third_party/PINS.json), with every signature cross-checked against",
            f" * {SKETCH_FACADE.relative_to(REPO_ROOT)} (what the guest",
            f" * compiled against) and {LEAFOS_WASM_H.relative_to(REPO_ROOT)}",
            " * (the C function WAMR calls).",
            " *",
            f" * {count} doors: {core_count} core imports (leafos's own lk_wasm_* wire doors,",
            " * compiled into leafos_core) plus",
            f" * {host_count} HOST HELPERS this device implements (src/creative_guest.c),",
            " * because a guest cannot read the core's memory: the two copy-out doors and",
            " * the three recorder doors a sketch calls to read the core's state and the",
            " * frame it just drew.",
            " *",
            f" * abi {table['abi']}: the low half IS this count, so a door added or removed",
            " * moves the handshake number in the same edit.",
            " *",
            " * ONE WRAPPER PER DOOR. WAMR's native ABI puts the exec_env pointer first",
            " * and the signature string describes the WASM parameters only, so a door",
            " * registered bare would read exec_env as its first argument. The wrappers",
            " * below are that one-argument shift, generated from the same signatures.",
            " *",
            " * The array is WRITABLE static storage, not const:",
            " * wasm_runtime_register_natives qsorts it in place and keeps the pointer for",
            " * the runtime's life.",
            " *",
            " * Regenerate: python3 tools/check_generated.py --write",
            " * Verify:     python3 tools/check_generated.py",
            " */",
            "#include <stdbool.h>",
            "#include <stddef.h>",
            "#include <stdint.h>",
            "#include <string.h>",
            "",
            "#include <wasm_export.h>",
            "",
            "#include <leafos/leafos_wasm.h>",
            "",
            '#include "creative_guest.h"',
            "",
            f'#define LEAFOS_DOOR_MODULE "{table["module"]}"',
            f"#define LEAFOS_DOOR_COUNT {count}U",
            f"#define LEAFOS_REFUSED_COUNT {len(table['refused'])}U",
            "",
            *wrappers,
            "/* One row per door, in the pin's own order so a diff shows a door moving.",
            " * WAMR sorts this array itself. */",
            "/*",
            " * NOLINTBEGIN(performance-no-int-to-ptr): NativeSymbol.func_ptr is a void *",
            " * and a function pointer reaches it through uintptr_t, because a direct",
            " * function-to-object pointer cast is not ISO C and the device build compiles",
            " * with -Wpedantic -Werror. One of the two has to be waived; this is the one",
            " * that leaves the standard C conversion visible, and WAMR's own",
            " * EXPORT_WASM_API macro waives the same thing the other way round.",
            " */",
            "static NativeSymbol g_leafos_doors[LEAFOS_DOOR_COUNT] = {",
            *rows,
            "};",
            "/* NOLINTEND(performance-no-int-to-ptr) */",
            "",
            "/* LK_WASM_EXPORT C symbols a guest must NOT be handed. Four RETAIN a guest",
            " * offset (cover_bind, text_bind, atlas_bind, pack_bind) and WAMR may move",
            " * linear memory on growth, so the offset can go stale; sketch_capture_set",
            " * stages into bridge statics and has no device consumer. Refusing them by",
            " * name BEFORE instantiate is what keeps a device-incompatible guest out of",
            " * the image instead of drawing a wrong picture. */",
            "static const char *const g_leafos_refused[LEAFOS_REFUSED_COUNT] = {",
            *refused_rows,
            "};",
            "",
            "NativeSymbol *leafos_door_table(size_t *count) {",
            "    if (count != NULL) {",
            "        *count = (size_t)LEAFOS_DOOR_COUNT;",
            "    }",
            "    return g_leafos_doors;",
            "}",
            "",
            "const char *leafos_door_module(void) { return LEAFOS_DOOR_MODULE; }",
            "",
            "int32_t leafos_door_abi(void) { return " + str(table["abi"]) + "; }",
            "",
            "size_t leafos_refused_count(void) { return (size_t)LEAFOS_REFUSED_COUNT; }",
            "",
            "const char *leafos_refused_name(size_t index) {",
            "    if (index >= (size_t)LEAFOS_REFUSED_COUNT) {",
            "        return NULL;",
            "    }",
            "    return g_leafos_refused[index];",
            "}",
            "",
            "bool leafos_door_refused(const char *name) {",
            "    size_t i;",
            "",
            "    if (name == NULL) {",
            "        return false;",
            "    }",
            "    for (i = 0U; i < (size_t)LEAFOS_REFUSED_COUNT; ++i) {",
            "        if (strcmp(g_leafos_refused[i], name) == 0) {",
            "            return true;",
            "        }",
            "    }",
            "    return false;",
            "}",
            "",
        ]
    )


def _albatross_door_facts():
    """The pin, bytes and the named doors with their pinned signatures."""
    blob, pin, facts = _adopted_guest()
    found = [
        (name, signature)
        for module, name, signature in facts["imports"]
        if module == ALBATROSS_MODULE
    ]
    if sorted(name for name, _signature in found) != sorted(ALBATROSS_DOORS):
        raise PinUnusable(
            f"guest wasm: Albatross imports {[name for name, _ in found]}, the "
            f"host binds exactly {list(ALBATROSS_DOORS)}"
        )
    for name, signature in found:
        if signature != ALBATROSS_SIGNATURES[name]:
            raise PinUnusable(
                f"{name}: the pinned module imports it as {signature}, the host "
                f"projection declares {ALBATROSS_SIGNATURES[name]}"
            )
    if not pin.get("repo") or not pin.get("tag"):
        raise PinUnusable("leafos-adopt.pin.json: no repo or tag for the provenance header")
    return blob, pin, sorted(found)


def derive_albatross_symbols():
    """src/generated/albatross_symbols.c: the six host-projection doors.

    The shipped leafOS PLAYING page imports these from module "albatross",
    outside the 81-door leafos handshake table. WAMR resolves them by field
    name from their OWN module, and their signatures come from the very module
    bytes that guest_wasm.inc carries. The answers are this device's honest
    unbound answers (src/creative_guest.c); no noctilio transport is compiled
    into the firmware image. A fourth name or a second foreign module fails
    this derivation instead of silently gaining a binding.
    """
    blob, pin, doors = _albatross_door_facts()
    digest = hashlib.sha256(blob).hexdigest()
    wrappers = []
    rows = []
    for name, signature in doors:
        wrapper = f"wasm_door_{name}"
        # WAMR passes exec_env first; the signature describes the wasm args.
        # One wrapper per door shifts that argument, including the two int32
        # arguments of alb_as_pingpong_start ((ii)i).
        params = re.fullmatch(r"\((.*)\)i", signature).group(1)
        args = ", ".join(f"(int32_t)arg{i}" for i in range(len(params)))
        formals = "".join(f", uint32_t arg{i}" for i in range(len(params)))
        wrappers.extend(
            [
                "/* src/creative_guest.c: honest unbound answer */",
                f"static int32_t {wrapper}(wasm_exec_env_t exec_env{formals}) {{",
                "    (void)exec_env;",
                f"    return {name}({args});",
                "}",
                "",
            ]
        )
        rows.append(f'    {{"{name}", (void *)(uintptr_t){wrapper}, "{signature}", NULL}},')
    count = len(doors)
    return "\n".join(
        [
            "/* SPDX-License-Identifier: BSD-3-Clause */",
            "/* GENERATED from tools/check_generated.py - do not edit by hand.",
            " *",
            " * Provenance: assets/creative/leafos-adopt.pin.json, the adopted guest",
            f" * of {pin['repo']} {pin['tag']}; sha256 {digest}.",
            " * The doors below are the guest's ONLY imports outside module",
            ' * "leafos". Their C answers are declared in src/creative_guest.h and',
            " * implemented there as named refusals, not as a device transport.",
            " *",
            " * ONE WRAPPER PER DOOR: WAMR passes exec_env first, while the signature",
            " * string describes only the wasm parameters. The wrapper is that shift.",
            " *",
            " * Regenerate: python3 tools/check_generated.py --write",
            " * Verify:     python3 tools/check_generated.py",
            " */",
            "#include <stdbool.h>",
            "#include <stddef.h>",
            "#include <stdint.h>",
            "#include <string.h>",
            "",
            "#include <wasm_export.h>",
            "",
            '#include "creative_guest.h"',
            "",
            f'#define ALBATROSS_DOOR_MODULE "{ALBATROSS_MODULE}"',
            f"#define ALBATROSS_DOOR_COUNT {count}U",
            "",
            *wrappers,
            "/* One row per import, in the pin's sorted order. WAMR sorts this array. */",
            "/*",
            " * NOLINTBEGIN(performance-no-int-to-ptr): NativeSymbol.func_ptr is a void *",
            " * and a function pointer reaches it through uintptr_t, because a direct",
            " * function-to-object pointer cast is not ISO C and the device build compiles",
            " * with -Wpedantic -Werror.",
            " */",
            "static NativeSymbol g_albatross_doors[ALBATROSS_DOOR_COUNT] = {",
            *rows,
            "};",
            "/* NOLINTEND(performance-no-int-to-ptr) */",
            "",
            "NativeSymbol *albatross_door_table(size_t *count) {",
            "    if (count != NULL) {",
            "        *count = (size_t)ALBATROSS_DOOR_COUNT;",
            "    }",
            "    return g_albatross_doors;",
            "}",
            "",
            "const char *albatross_door_module(void) { return ALBATROSS_DOOR_MODULE; }",
            "",
            "bool albatross_door_named(const char *name) {",
            "    size_t i;",
            "",
            "    if (name == NULL) {",
            "        return false;",
            "    }",
            "    for (i = 0U; i < (size_t)ALBATROSS_DOOR_COUNT; ++i) {",
            "        if (strcmp(g_albatross_doors[i].symbol, name) == 0) {",
            "            return true;",
            "        }",
            "    }",
            "    return false;",
            "}",
            "",
        ]
    )

