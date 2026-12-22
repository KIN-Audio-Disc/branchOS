"""The generic TLV record walk C template lifted out of check_generated.py.

`record_machinery.inc` is verbatim C source: kept in its own file so the blob
is a template, not a Python string literal. It is emitted unconditionally and
stays INERT until the pin declares a `record`: every function takes the field
table as an argument, so a new record (IMU, world state, ...) is a re-pin with
no C change here.
"""

import pathlib

RECORD_MACHINERY = (pathlib.Path(__file__).with_name("record_machinery.inc")
                    .read_text(encoding="utf-8"))


def emit_record_machinery():
    """The generic record walk: always emitted, inert without a declared record."""
    return RECORD_MACHINERY.rstrip("\n").splitlines() + [""]
