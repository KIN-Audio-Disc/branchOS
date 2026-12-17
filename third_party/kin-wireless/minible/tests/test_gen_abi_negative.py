#!/usr/bin/env python3
"""Negative control for the gen_abi enum authority check.

The authority itself must pass; a non-additive numbering edit must be refused
before any generator can render it. This test does not write artefacts.
"""

import copy
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.abspath(os.path.join(HERE, "..", "tools")))
import gen_abi  # noqa: E402  (local module, not a dependency)


def expect_refusal(doc, needle):
    try:
        gen_abi.validate_enums(doc)
    except SystemExit as exc:
        if needle not in str(exc):
            raise SystemExit("test_gen_abi_negative: wrong refusal: %s" % exc)
        return
    raise SystemExit("test_gen_abi_negative: invalid enum numbering was accepted")


def main():
    doc = gen_abi.load()
    gen_abi.validate_enums(doc)  # positive control

    decreasing = copy.deepcopy(doc)
    rows = decreasing["enums"]["event"]
    if len(rows) < 4:
        raise SystemExit("test_gen_abi_negative: event enum is too small")
    rows[2]["value"], rows[3]["value"] = rows[3]["value"], rows[2]["value"]
    expect_refusal(decreasing, "strictly increasing")

    duplicate = copy.deepcopy(doc)
    duplicate["enums"]["event"][3]["value"] = duplicate["enums"]["event"][2]["value"]
    expect_refusal(duplicate, "duplicate")

    print("test_gen_abi_negative: non-additive enum numbering refused")
    return 0


if __name__ == "__main__":
    sys.exit(main())
