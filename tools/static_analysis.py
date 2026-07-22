#!/usr/bin/env python3
"""Run the strongest available checked-in C static-analysis profile."""

import os
import pathlib
import shutil
import subprocess
import sys


def main():
    root = pathlib.Path(__file__).resolve().parents[1]
    cppcheck = os.environ.get("CPPCHECK", "cppcheck")
    if shutil.which(cppcheck):
        command = [
            cppcheck,
            "--enable=warning,style,performance,portability",
            "--error-exitcode=1",
            "--std=c11",
            "--suppress=missingIncludeSystem",
            "-Isrc",
            "src",
            "tests/test_cmsis_nn_result.c",
        ]
        print(f"Static analysis: {cppcheck}")
    elif shutil.which("arm-none-eabi-gcc"):
        command = [
            "arm-none-eabi-gcc",
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Wpedantic",
            "-Werror",
            "-fanalyzer",
            "-fsyntax-only",
            "-Isrc",
            "src/cmsis_nn_result.c",
            "tests/test_cmsis_nn_result.c",
        ]
        print("Static analysis: Arm GCC -fanalyzer fallback")
    else:
        raise RuntimeError("install cppcheck or Arm GCC for static analysis")

    subprocess.run(command, cwd=root, check=True)


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, subprocess.CalledProcessError) as error:
        print(f"[ERROR] {error}", file=sys.stderr)
        raise SystemExit(1)
