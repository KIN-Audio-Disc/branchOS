#!/usr/bin/env python3
"""Negative control for the streetpass ABI/golden generators.

A tampered refusal label or a stale fixture must be rejected, never silently
accepted. Python 3.8+, stdlib only.
"""

import copy
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.abspath(os.path.join(HERE, "..", "tools"))
sys.path.insert(0, TOOLS)
import gen_abi  # noqa: E402
import gen_golden  # noqa: E402


def main():
    original_abi, original_fixtures = gen_abi.ABI, gen_golden.FIXTURES
    with open(original_abi, "r", encoding="utf-8") as handle:
        doc = json.load(handle)
    try:
        bad = copy.deepcopy(doc)
        bad["enums"]["refusal"][3]["label"] = "SILENT_OK"
        gen_abi.ABI = "/tmp/streetpass-negative-abi.json"
        with open(gen_abi.ABI, "w", encoding="utf-8") as handle:
            json.dump(bad, handle)
        try:
            gen_abi.load()
        except SystemExit:
            pass
        else:
            print("FAIL: tampered refusal vocabulary was accepted", file=sys.stderr)
            return 1

        gen_abi.ABI = original_abi
        good = gen_abi.load()
        rendered = gen_golden.render(good)
        gen_golden.FIXTURES = "/tmp/streetpass-negative-fixtures"
        os.makedirs(gen_golden.FIXTURES, exist_ok=True)
        for name, text in rendered.items():
            with open(os.path.join(gen_golden.FIXTURES, name), "w",
                      encoding="utf-8", newline="\n") as handle:
                handle.write(text)
        assert gen_golden.check(good) == 0
        with open(os.path.join(gen_golden.FIXTURES, "crc-check.golden.txt"),
                  "a", encoding="utf-8") as handle:
            handle.write("00000000|00000000\n")
        if gen_golden.check(good) != 1:
            print("FAIL: stale golden fixture was accepted", file=sys.stderr)
            return 1
    finally:
        gen_abi.ABI = original_abi
        gen_golden.FIXTURES = original_fixtures
        if os.path.exists("/tmp/streetpass-negative-abi.json"):
            os.remove("/tmp/streetpass-negative-abi.json")
    print("generator-negative: tampered ABI and stale fixture both rejected")
    return 0


if __name__ == "__main__":
    sys.exit(main())
