"""The pure-WAMR leafOS host derivation family, split out of check_generated.py.

Produces src/generated/guest_wasm.inc, src/generated/leafos_core_wasm.inc,
src/generated/leafos_symbols.c and src/generated/albatross_symbols.c from the
pinned leafOS dist artefacts (third_party/leafos/dist and their pin JSONs);
never an authority of its own, and never reads src/ or tools/ as one.
"""

import hashlib
import json
import re

from .pins import PINS_PATH, REPO_ROOT, PinUnusable

# ---------------------------------------------------------------------------
# The pure-WAMR leafOS host derivation family (leafOS v0.41.0, C-free):
# src/generated/guest_wasm.inc, src/generated/leafos_core_wasm.inc,
# src/generated/leafos_symbols.c and src/generated/albatross_symbols.c
#
# Both modules come from the pinned leafOS dist/ artefacts and their pin JSONs
# (third_party/leafos/dist): the freestanding CORE wasm (zero imports, one
# memory, the published exports) and the creative GUEST wasm (ABI 524374,
# 34 leafos + 6 albatross imports, 2/2 FIXED pages). Four artefacts come out
# of those two pinned modules:
#
#   guest_wasm.inc        the guest's bytes as C, plus the abi and the memory
#                         limits the derivation reads out of those same bytes.
#   leafos_core_wasm.inc  the core wasm's bytes as C, plus its import/export
#                         counts, page count and the generated handshake ABI.
#   leafos_symbols.c      the NativeSymbol[] WAMR binds module "leafos" with:
#                         86 doors (79 core doors bridged to the core wasm
#                         exports by src/creative_guest.c + 7 host helpers it
#                         implements) and the pin's refused names.
#   albatross_symbols.c   the six host-projection doors the shipped player
#                         imports from module "albatross" instead; they stay
#                         out of the 86-door handshake table.
#
# Nothing here trusts a download. The bytes are checked against the pin JSON's
# own size and sha256; the pin's abi, memory limits and import/export lists are
# re-derived from the module's sections; every core door is cross-checked
# against the published exports of leafos-core.wasm; and every signature the
# table hands WAMR is cross-checked against BOTH the pin's generated AS facade
# (what the guest compiled against) and the declared result kind in
# leafos_wasm.h / src/creative_guest.h.
# ---------------------------------------------------------------------------
LEAFOS_DIR = REPO_ROOT / "third_party" / "leafos"
SKETCH_API = LEAFOS_DIR / "tools" / "sketch-api.json"
SKETCH_FACADE = LEAFOS_DIR / "src" / "generated" / "sketch.generated.ts"
LEAFOS_WASM_H = LEAFOS_DIR / "include" / "leafos" / "leafos_wasm.h"
LEAFOS_ABI_H = LEAFOS_DIR / "include" / "leafos" / "leafos_abi.generated.h"
ADOPT_WASM = LEAFOS_DIR / "dist" / "leafos-creative.wasm"
ADOPT_PIN = LEAFOS_DIR / "dist" / "leafos-creative.pin.json"
CORE_WASM = LEAFOS_DIR / "dist" / "leafos-core.wasm"
CORE_PIN = LEAFOS_DIR / "dist" / "leafos-core.pin.json"
ADOPT_INC = REPO_ROOT / "src" / "generated" / "guest_wasm.inc"
CORE_INC = REPO_ROOT / "src" / "generated" / "leafos_core_wasm.inc"
SYMBOLS_C = REPO_ROOT / "src" / "generated" / "leafos_symbols.c"
ALBATROSS_SYMBOLS_C = REPO_ROOT / "src" / "generated" / "albatross_symbols.c"
# This template's own header: it declares the seven leafos host helpers, the
# core-door bridge entry and the three albatross doors, because leafOS no
# longer ships a C bridge of its own.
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
        raise PinUnusable(f"third_party/leafos/dist: {error}") from error
    digest = hashlib.sha256(blob).hexdigest()
    if len(blob) != pin.get("wasmBytes") or digest != pin.get("wasmSha256"):
        raise PinUnusable(
            "third_party/leafos/dist/leafos-creative.wasm disagrees with its pin: "
            f"{len(blob)} B / {digest}, pin says {pin.get('wasmBytes')} B / "
            f"{pin.get('wasmSha256')}"
        )
    facts = _guest_wasm_facts(blob)
    declared = sorted(pin.get("imports") or [])
    actual = sorted(f"{module}.{name}" for module, name, _signature in facts["imports"])
    if declared != actual:
        raise PinUnusable(
            "leafos-creative.pin.json: the pin's import list is not the module's "
            f"(pin {len(declared)}, module {len(actual)})"
        )
    if sorted(pin.get("exports") or []) != sorted(facts["exports"]):
        raise PinUnusable("leafos-creative.pin.json: the pin's export list is not the module's")
    pinned_memory = pin.get("memory") or {}
    if facts["memory"] is None:
        raise PinUnusable("guest wasm: the module declares no memory")
    initial, maximum = facts["memory"]
    if (initial, maximum) != (pinned_memory.get("initialPages"), pinned_memory.get("maximumPages")):
        raise PinUnusable(
            "leafos-creative.pin.json: the pin's memory limits are not the module's "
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


def _adopted_core():
    """The pinned core wasm bytes, its pin, and the facts read out of the bytes.

    The core module is the freestanding leafOS core: zero imports, one memory,
    and the published export surface the guest's doors are bridged to. Both
    the size/sha256 and the import list are re-derived from the bytes, so a
    swapped module or a hand-edited pin fails here by name.
    """
    try:
        blob = CORE_WASM.read_bytes()
        pin = json.loads(CORE_PIN.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PinUnusable(f"third_party/leafos/dist: {error}") from error
    digest = hashlib.sha256(blob).hexdigest()
    if len(blob) != pin.get("wasmBytes") or digest != pin.get("wasmSha256"):
        raise PinUnusable(
            "third_party/leafos/dist/leafos-core.wasm disagrees with its pin: "
            f"{len(blob)} B / {digest}, pin says {pin.get('wasmBytes')} B / "
            f"{pin.get('wasmSha256')}"
        )
    facts = _guest_wasm_facts(blob)
    if facts["imports"]:
        raise PinUnusable(
            "leafos-core.wasm: the core must stay freestanding (zero imports); the module "
            f"imports {sorted(f'{m}.{n}' for m, n, _s in facts['imports'])}"
        )
    if sorted(pin.get("exports") or []) != sorted(facts["exports"]):
        raise PinUnusable("leafos-core.pin.json: the pin's export list is not the module's")
    if facts["memory"] is None:
        raise PinUnusable("leafos-core.wasm: the module declares no memory")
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
    """The 86-door table and the refused names, cross-checked against the pin.

    Three authorities, and a disagreement between any two is a refusal:

      sketch-api.json            the door surface: names, parameters, cArity,
                                 the blob marker, the refused list, the abi and
                                 the module name.
      sketch.generated.ts        the wasm signature of every door (see
                                 _sketch_facade_signatures).
      leafos-core.wasm + its pin every core door must be a published export of
                                 the freestanding core, and no host helper may
                                 be one. leafos_wasm.h still names the door's
                                 declared result kind (i32/u32/void).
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
    _core_blob, _core_pin, core_facts = _adopted_core()
    published = set(core_facts["exports"])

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
            blob = row.get("kind") == "blob"
            if blob and [p[0] for p in params[:2]] != ["ptr", "len"]:
                raise PinUnusable(
                    f"{name}: a blob door must lead with (ptr, len), pin declares "
                    f"{[p[0] for p in params[:2]]}"
                )
            if kind == "core":
                if name not in declarations:
                    raise PinUnusable(
                        f"{name}: a core door must be an LK_WASM_EXPORT in leafos_wasm.h "
                        "(the published core export it is bridged to)"
                    )
                if name not in published:
                    raise PinUnusable(
                        f"{name}: a core door must be a published export of "
                        "third_party/leafos/dist/leafos-core.wasm"
                    )
                result, args = declarations[name]
                if len(args) != len(params):
                    raise PinUnusable(
                        f"{name}: leafos_wasm.h declares {len(args)} parameter(s), the door "
                        f"table {len(params)}"
                    )
                for arg in args:
                    if arg.split()[0] not in ("int32_t", "uint32_t", "void", "int"):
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
                if name in declarations or name in published:
                    raise PinUnusable(
                        f"{name}: a host helper must not also be a leafos core export"
                    )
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
            doors.append((name, signature, kind, result, blob))

    names = [row[0] for row in doors]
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
        if name not in published:
            raise PinUnusable(f"{name}: refusedDoors must name a real export in leafos-core.wasm")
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
    # The slot count the host caches bridged core doors in (creative_guest.h).
    try:
        guest_header = CREATIVE_GUEST_H.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{CREATIVE_GUEST_H.relative_to(REPO_ROOT)}: {error}") from error
    slots = re.search(r"#define\s+CREATIVE_GUEST_CORE_DOOR_SLOTS\s+(\d+)U?", guest_header)
    if not slots:
        raise PinUnusable(
            "creative_guest.h: no CREATIVE_GUEST_CORE_DOOR_SLOTS to bound the bridge cache"
        )
    core_count = sum(1 for row in doors if row[2] == "core")
    if core_count > int(slots.group(1)):
        raise PinUnusable(
            f"creative_guest.h: {core_count} core doors exceed the {slots.group(1)} bridge slots"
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
            f"leafos-creative.pin.json: abi {pin.get('abi')} is not the door table's {table['abi']}"
        )
    if pin.get("module") != table["module"]:
        raise PinUnusable(
            f"leafos-creative.pin.json: module {pin.get('module')!r} is not the door table's "
            f"{table['module']!r}"
        )
    by_name = {name: signature for name, signature, _kind, _result, _blob in table["doors"]}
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
        "/* Provenance: third_party/leafos/dist/leafos-creative.pin.json, the",
        f" * {pin.get('artefact')} of {pin.get('repo')} {pin.get('tag')}; sha256 {digest}.",
        " *",
        " * The creative GUEST: it draws by CALLING DOORS on the core wasm, so this",
        " * array is instantiated (src/creative_guest.c) beside the pinned core",
        " * module (src/generated/leafos_core_wasm.inc), not replayed. It is the",
        " * DEFAULT UI's module (src/ui_source_as.c).",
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


def derive_core_wasm():
    """src/generated/leafos_core_wasm.inc: the pinned core wasm as C bytes.

    The core module is the freestanding leafOS state machine. The device cannot
    open a file and must not fetch an unpinned module at boot, so the bytes the
    host test instantiates are the bytes flashed in the image. The import count,
    export count and memory pages beside them are re-derived from these bytes.
    """
    blob, pin, facts = _adopted_core()
    table = _leafos_door_table()
    digest = hashlib.sha256(blob).hexdigest()
    initial, maximum = facts["memory"]
    rows = []
    for at in range(0, len(blob), 16):
        rows.append("    " + ", ".join(f"0x{byte:02X}U" for byte in blob[at : at + 16]) + ",")
    header = [
        "/* GENERATED from tools/check_generated.py - do not edit by hand. */",
        "/* Provenance: third_party/leafos/dist/leafos-core.pin.json, the",
        f" * leafos-core.wasm of {pin.get('repo')} {pin.get('tag')}; sha256 {digest}.",
        " *",
        " * The freestanding leafOS CORE wasm: zero imports, one linear memory, the",
        " * published export surface the guest's `leafos` imports are bridged to by",
        " * src/creative_guest.c. The core wasm carries no lk_wasm_abi export: the",
        " * handshake number is the door table's ABI (tools/sketch-api.json, 524374),",
        " * emitted below as LEAFOS_CORE_ABI.",
        " *",
        " * The import count, export count and memory pages below are re-derived",
        " * from these bytes on every check_generated run, so a swapped module and",
        " * a matching-looking pin fail this gate by name.",
        " */",
        "#ifndef AP510_GENERATED_LEAFOS_CORE_WASM_INC",
        "#define AP510_GENERATED_LEAFOS_CORE_WASM_INC",
        "",
        "#include <stdint.h>",
        "",
        f"#define LEAFOS_CORE_WASM_BYTES {len(blob)}U",
        f'#define LEAFOS_CORE_WASM_SHA256 "{digest}"',
        f"#define LEAFOS_CORE_ABI {table['abi']}U",
        f"#define LEAFOS_CORE_WASM_IMPORT_COUNT {len(facts['imports'])}U",
        f"#define LEAFOS_CORE_WASM_EXPORT_COUNT {len(facts['exports'])}U",
        f"#define LEAFOS_CORE_WASM_MEMORY_PAGES {initial}U",
        f"#define LEAFOS_CORE_WASM_MEMORY_MAX_PAGES {maximum if maximum is not None else 0}U",
        "",
        "static const uint8_t g_leafos_core_wasm[LEAFOS_CORE_WASM_BYTES] = {",
        *rows,
        "};",
        "",
        "#endif /* AP510_GENERATED_LEAFOS_CORE_WASM_INC */",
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

    The pure-WAMR host is C-free: every CORE door is a thin wrapper forwarding
    to the pinned leafos-core.wasm export through creative_guest_core_door()
    (the host owns the core instance; a blob door's guest bytes are staged into
    the core's own scratch first), and every HOST HELPER is the C function
    src/creative_guest.c implements because a guest cannot read the core's
    memory. The table is the FULL 86-door surface (79 core doors + 7 host
    helpers), not the 34 the shipped guest imports: WAMR resolves what the
    module asks for and a guest built against a narrower surface must not need
    a second table here. `.symbol` is the pin's `export` (lk_wasm_*), never the
    AS name -- WAMR resolves an import by its wasm field name.
    """
    table = _leafos_door_table()
    commit, tag = _leafos_pin_identity()
    doors = table["doors"]
    core_count = sum(1 for _n, _s, kind, _r, _b in doors if kind == "core")
    host_count = len(doors) - core_count

    # ONE WRAPPER PER DOOR, and the wrapper is not optional. WAMR's native
    # calling convention puts the exec_env pointer FIRST
    # (wasm_runtime_common.c wasm_runtime_invoke_native: "argv1[j++] = exec_env"
    # before the wasm parameters) and the signature string describes the WASM
    # parameters only. A door registered bare would therefore be handed
    # exec_env as its first argument and every parameter one place to the left.
    wrappers = []
    rows = []
    slot = -1
    for name, signature, kind, declared_result, blob in doors:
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
        n = len(letters)
        params = ", ".join(f"uint32_t arg{i}" for i in range(n))
        formals = "wasm_exec_env_t exec_env" + (f", {params}" if params else "")
        wrapper = f"wasm_door_{name}"
        if kind == "core":
            slot += 1
            inits = ", ".join(f"arg{i}" for i in range(n)) if n else "0U"
            call = f'creative_guest_core_door({slot}U, "{name}", {n}U, argv, {1 if blob else 0})'
            if c_result == "void":
                body = f"(void){call};"
            elif c_result == "uint32_t":
                body = f"return (uint32_t){call};"
            else:
                body = f"return (int32_t){call};"
            source = "core door: bridged to the pinned leafos-core.wasm export"
            lines = [
                f"/* {source} */",
                f"static {c_result} {wrapper}({formals}) {{",
                "    (void)exec_env;",
                f"    uint32_t argv[{max(n, 1)}] = {{{inits}}};",
                f"    {body}",
                "}",
                "",
            ]
        else:
            args = ", ".join(f"(int32_t)arg{i}" for i in range(n))
            forward = f"{name}({args})" if args else f"{name}()"
            body = f"return {forward};" if c_result != "void" else f"{forward};"
            source = "host helper: src/creative_guest.c"
            lines = [
                f"/* {source} */",
                f"static {c_result} {wrapper}({formals}) {{",
                "    (void)exec_env;",
                f"    {body}",
                "}",
                "",
            ]
        wrappers.extend(lines)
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
            f" * compiled against), {LEAFOS_WASM_H.relative_to(REPO_ROOT)} (the",
            " * declared result kind) and the published exports of",
            " * third_party/leafos/dist/leafos-core.wasm.",
            " *",
            f" * {count} doors: {core_count} core doors (leafos's own lk_wasm_* wire",
            " * doors, bridged to the core wasm exports by src/creative_guest.c)",
            f" * plus {host_count} HOST HELPERS this device implements (src/creative_guest.c),",
            " * because a guest cannot read the core's memory: the copy-out doors and",
            " * the recorder doors a sketch calls to read the core's state and the",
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
            " * stages into bridge statics, and the retired fill/stroke doors are",
            " * refused by the pin. Refusing them by name BEFORE instantiate is what",
            " * keeps a device-incompatible guest out of the image instead of drawing",
            " * a wrong picture. */",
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
        raise PinUnusable("leafos-creative.pin.json: no repo or tag for the provenance header")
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
            " * Provenance: third_party/leafos/dist/leafos-creative.pin.json, the adopted guest",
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
