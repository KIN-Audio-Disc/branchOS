"""Extracted derivation modules for tools/check_generated.py.

`pins` holds the shared pin authority; `record_machinery` holds the lifted C
template for the TLV record walk; `guest` holds the leafOS guest WASM/symbol
derivation family. tools/check_generated.py remains the single orchestration
and CLI authority.
"""

from .pins import (  # noqa: F401
    CREATIVE_DIR,
    PIN_NAME,
    PINS_PATH,
    REPO_ROOT,
    PinUnusable,
    pin_identity,
    pin_text,
)
