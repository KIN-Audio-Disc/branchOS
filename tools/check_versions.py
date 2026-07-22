#!/usr/bin/env python3
"""Validate the host tools against the project's verified versions."""

import argparse
import importlib.metadata
import json
import pathlib
import re
import shutil
import subprocess
import sys


def version_tuple(value):
    return tuple(int(part) for part in re.findall(r"\d+", value)[:3])


def command_output(command, check=True):
    result = subprocess.run(
        command,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    if check and result.returncode != 0:
        raise subprocess.CalledProcessError(
            result.returncode, command, output=result.stdout
        )
    return result.stdout


def nsx_version():
    executable = pathlib.Path(shutil.which("nsx") or "")
    if not executable.is_file():
        raise RuntimeError("nsx is not installed")
    first_line = executable.read_text(encoding="utf-8").splitlines()[0]
    if not first_line.startswith("#!"):
        raise RuntimeError(f"cannot determine interpreter for {executable}")
    interpreter = first_line[2:]
    code = "import importlib.metadata as m; print(m.version('neuralspotx'))"
    return command_output([interpreter, "-c", code]).strip()


def exact(label, actual, expected):
    if actual != expected:
        raise RuntimeError(f"{label}: expected {expected}, found {actual}")
    print(f"[OK] {label}: {actual}")


def minimum(label, actual, expected):
    if version_tuple(actual) < version_tuple(expected):
        raise RuntimeError(f"{label}: need >= {expected}, found {actual}")
    print(f"[OK] {label}: {actual} (minimum {expected})")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--hardware",
        action="store_true",
        help="also require the pinned J-Link and Apollo DFP",
    )
    parser.add_argument(
        "--allow-gcc-drift",
        action="store_true",
        help="accept another Arm GCC version (useful for compatibility CI)",
    )
    args = parser.parse_args()

    root = pathlib.Path(__file__).resolve().parents[1]
    versions = json.loads(
        (root / "config/tool-versions.json").read_text(encoding="utf-8")
    )

    python_actual = ".".join(str(part) for part in sys.version_info[:3])
    minimum("Python", python_actual, versions["python_min"])
    exact("NeuralSPOT-X", nsx_version(), versions["neuralspotx"])

    gcc_actual = command_output(["arm-none-eabi-gcc", "-dumpfullversion"]).strip()
    if args.allow_gcc_drift:
        print(f"[OK] Arm GCC compatibility build: {gcc_actual}")
    else:
        exact("Arm GCC", gcc_actual, versions["arm_gcc"])

    cmake_actual = re.search(
        r"\d+(?:\.\d+)+", command_output(["cmake", "--version"])
    ).group(0)
    ninja_actual = command_output(["ninja", "--version"]).strip()
    minimum("CMake", cmake_actual, versions["cmake_min"])
    minimum("Ninja", ninja_actual, versions["ninja_min"])

    if args.hardware:
        jlink_output = command_output(["JLinkExe", "-?"], check=False)
        match = re.search(r"J-Link Commander V(\d+\.\d+)", jlink_output)
        if not match:
            raise RuntimeError("could not determine J-Link version")
        exact("SEGGER J-Link", match.group(1), versions["jlink"])
        flm = (
            pathlib.Path.home()
            / ".cache/arm/packs/AmbiqMicro/Apollo_DFP"
            / versions["apollo_dfp"]
            / "Flash/Apollo330P_510L.FLM"
        )
        if not flm.is_file():
            raise RuntimeError(f"Apollo DFP flash loader missing: {flm}")
        print(f"[OK] Apollo DFP: {versions['apollo_dfp']}")


if __name__ == "__main__":
    try:
        main()
    except (FileNotFoundError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"[ERROR] {error}", file=sys.stderr)
        raise SystemExit(1)
