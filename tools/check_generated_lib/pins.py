"""Shared pin identity helpers for the check_generated derivation family.

The single authority for where the pins live and how pin text is read. Both
tools/check_generated.py and its extracted derivation modules import these;
nothing here derives an artefact or changes a pin.

The pinned leafOS guest and core modules live in the vendored leafOS tree
(third_party/leafos/dist, pinned by third_party/PINS.json); there is no
template-owned assets/creative copy in this repository.
"""

import json
import pathlib

# tools/check_generated_lib/pins.py -> tools/ -> repo root.
REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
PINS_PATH = REPO_ROOT / "third_party" / "PINS.json"
PIN_NAME = "kin-graphics"


class PinUnusable(Exception):
    """The pinned inputs cannot produce the artefacts: report, never repair."""


def pin_identity():
    """(commit, vendoredAt) for kin-graphics, straight from the pin manifest."""
    try:
        recorded = json.loads(PINS_PATH.read_text(encoding="utf-8"))["pins"][PIN_NAME]
    except (OSError, KeyError, ValueError) as error:
        raise PinUnusable(
            f"{PINS_PATH.relative_to(REPO_ROOT)}: cannot read the pin: {error}"
        ) from error
    return recorded["commit"], recorded["vendoredAt"]


def pin_text(relative):
    """Read one file out of the vendored kin-graphics tree."""
    _, vendored = pin_identity()
    path = REPO_ROOT / vendored / relative
    try:
        return path.read_text(encoding="utf-8")
    except OSError as error:
        raise PinUnusable(f"{path.relative_to(REPO_ROOT)}: cannot read the pin: {error}") from error
