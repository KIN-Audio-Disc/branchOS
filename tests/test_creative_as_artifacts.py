"""Pinned AS artefact and single-rasteriser structure for the device lane."""

import hashlib
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
WASM = ROOT / "assets/creative/leafos-creative.wasm"
PIN = ROOT / "assets/creative/leafos-creative.pin.json"
CM = ROOT / "CMakeLists.txt"
WAMR_CM = ROOT / "cmake/WAMR.cmake"

errors = []
data = WASM.read_bytes()
pin = json.loads(PIN.read_text())
if len(data) != 45989:
    errors.append(f"wasm bytes {len(data)} != 45989")
sha = hashlib.sha256(data).hexdigest()
if sha != pin["wasmSha256"]:
    errors.append(f"wasm sha {sha} != pin {pin['wasmSha256']}")
if sha != "db62cf3c3ea2f304f926c43f4a7d5c6f08f901da559fbdd35f972d03a72c5884":
    errors.append("wasm sha does not match the owner-pinned AS module")
for name in ["world_ptr", "drawWorld", "present", "ops_ptr", "ops_len"]:
    if name not in pin["exports"]:
        errors.append(f"pin lacks export {name}")

wamr = WAMR_CM.read_text()
if "set(WAMR_BUILD_BULK_MEMORY 1)" not in wamr:
    errors.append("WAMR bulk memory is not enabled for the data-count section")
cm = CM.read_text()
if cm.count('set(AP510_UI_SOURCE "') != 1:
    errors.append("there must be exactly one AP510_UI_SOURCE default")
if "src/ui_source_as.c" not in cm:
    errors.append("the AS UI source is not registered in CMake")
if "src/creative_as_bridge.c" not in cm or "src/creative_world.c" not in cm:
    errors.append("the AS bridge/world writer are not registered in CMake")
if "canvas" in cm.lower():
    errors.append("a canvas painter leaked into the device CMake")

if errors:
    print("CREATIVE_AS_ARTIFACTS FAIL:", *errors, sep="\n  - ")
    sys.exit(1)
print(f"CREATIVE_AS_ARTIFACTS ok=1 bytes={len(data)} exports={len(pin['exports'])}")
