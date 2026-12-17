#!/usr/bin/env python3
"""gen_golden — derive miniuwb golden fixtures from abi.json.

Uses gen_abi.load() as the authority validator. --check compares the rendered
fixtures in memory and writes nothing (including no bytecode cache).
"""

import argparse
import sys
from pathlib import Path

sys.dont_write_bytecode = True

import gen_abi  # noqa: E402  (after dont_write_bytecode)

ROOT = gen_abi.ROOT
FIXTURES = ROOT / "tests" / "fixtures"


def render(data, regression):
    version = data["version"]
    frame = data["frame"]
    lines = [
        f"# miniuwb golden regression: {regression['name']}",
        f"# {regression['description']}",
        "schema 1",
        f"abi {version['major']}.{version['minor']}.{version['patch']}",
        f"frame min={frame['min_bytes']} max={frame['max_bytes']} checksum=xor",
    ]
    for index, step in enumerate(regression["steps"], 1):
        lines.append(
            "step {index} type=MU_ACT_{type} role=MU_STATE_{role} "
            "flags={flags} session_id={session_id} peer_id={peer_id} "
            "now_ms={now_ms} value={value} bytes={bytes} "
            "status=MU_STATUS_{status} event={event} event_session={event_session}".format(
                index=index,
                type=step["type"],
                role=step["role"],
                flags=step["flags"],
                session_id=step["session_id"],
                peer_id=step["peer_id"],
                now_ms=step["now_ms"],
                value=step["value"],
                bytes=step["bytes"],
                status=step["status"],
                event=step["event"],
                event_session=step["event_session"],
            )
        )
    return "\n".join(lines) + "\n"


def outputs(data):
    return {
        FIXTURES / f"{regression['name']}.golden.txt": render(data, regression)
        for regression in data["golden"]["regressions"]
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="compare golden fixtures, write nothing")
    args = parser.parse_args()
    try:
        data = gen_abi.load()
        expected = outputs(data)
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f"gen_golden: FAIL {error}", file=sys.stderr)
        return 1
    if args.check:
        bad = False
        for path, content in expected.items():
            actual = path.read_text(encoding="utf-8") if path.exists() else None
            if actual != content:
                print(f"gen_golden: DRIFT {path.relative_to(ROOT)}", file=sys.stderr)
                bad = True
        if bad:
            return 1
        print("gen_golden: check OK (6 golden fixtures, 6 named regressions)")
        return 0
    FIXTURES.mkdir(parents=True, exist_ok=True)
    for path, content in expected.items():
        path.write_text(content, encoding="utf-8")
        print(f"gen_golden: wrote {path.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
