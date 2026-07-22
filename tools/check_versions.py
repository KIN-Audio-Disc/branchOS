#!/usr/bin/env python3
"""Validate the host tools against the project's verified versions."""

import argparse
import json
import pathlib
import re
import shlex
import shutil
import subprocess
import sys

from devtools import arm_pack_root, file_sha256, find_jlink_executable, find_jlink_library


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
        raise subprocess.CalledProcessError(result.returncode, command, output=result.stdout)
    return result.stdout


def shebang_command(first_line):
    """Return an executable plus optional arguments from a script shebang."""
    if not first_line.startswith("#!"):
        raise RuntimeError("script has no interpreter shebang")
    command = shlex.split(first_line[2:])
    if not command:
        raise RuntimeError("script has an empty interpreter shebang")
    return command


def nsx_version():
    executable = pathlib.Path(shutil.which("nsx") or "")
    if not executable.is_file():
        raise RuntimeError("nsx is not installed")
    first_line = executable.read_text(encoding="utf-8").splitlines()[0]
    interpreter = shebang_command(first_line)
    code = "import importlib.metadata as m; print(m.version('neuralspotx'))"
    return command_output([*interpreter, "-c", code]).strip()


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
        "--dev-tools",
        action="store_true",
        help="also require the pinned repository-local analysis tools",
    )
    parser.add_argument(
        "--allow-gcc-drift",
        action="store_true",
        help="accept another Arm GCC version (useful for compatibility CI)",
    )
    args = parser.parse_args()

    root = pathlib.Path(__file__).resolve().parents[1]
    versions = json.loads((root / "config/tool-versions.json").read_text(encoding="utf-8"))

    python_actual = ".".join(str(part) for part in sys.version_info[:3])
    minimum("Python", python_actual, versions["python_min"])
    git_actual = re.search(r"\d+(?:\.\d+)+", command_output(["git", "--version"])).group(0)
    minimum("Git", git_actual, versions["git_min"])
    exact("NeuralSPOT-X", nsx_version(), versions["neuralspotx"])

    gcc_actual = command_output(["arm-none-eabi-gcc", "-dumpfullversion"]).strip()
    if args.allow_gcc_drift:
        print(f"[OK] Arm GCC compatibility build: {gcc_actual}")
    else:
        exact("Arm GCC", gcc_actual, versions["arm_gcc"])

    cmake_actual = re.search(r"\d+(?:\.\d+)+", command_output(["cmake", "--version"])).group(0)
    ninja_actual = command_output(["ninja", "--version"]).strip()
    minimum("CMake", cmake_actual, versions["cmake_min"])
    minimum("Ninja", ninja_actual, versions["ninja_min"])

    if args.dev_tools:
        venv_bin = root / ".venv/bin"
        clang_format_actual = re.search(
            r"\d+(?:\.\d+)+",
            command_output([venv_bin / "clang-format", "--version"]),
        ).group(0)
        clang_tidy_actual = re.search(
            r"\d+(?:\.\d+)+",
            command_output([venv_bin / "clang-tidy", "--version"]),
        ).group(0)
        ruff_actual = command_output([venv_bin / "ruff", "--version"]).split()[-1]
        gcovr_actual = command_output([venv_bin / "gcovr", "--version"]).split()[1]
        pre_commit_actual = command_output([venv_bin / "pre-commit", "--version"]).split()[-1]
        uv_actual = command_output([venv_bin / "uv", "--version"]).split()[1]
        exact("clang-format", clang_format_actual, versions["clang_format"])
        exact("clang-tidy", clang_tidy_actual, versions["clang_tidy"])
        exact("Ruff", ruff_actual, versions["ruff"])
        exact("gcovr", gcovr_actual, versions["gcovr"])
        exact("pre-commit", pre_commit_actual, versions["pre_commit"])
        exact("uv", uv_actual, versions["uv"])

    if args.hardware:
        commander = find_jlink_executable("commander")
        swo = find_jlink_executable("swo")
        gdbserver = find_jlink_executable("gdbserver")
        jlink_output = command_output([commander, "-?"], check=False)
        match = re.search(r"J-Link Commander V(\d+\.\d+)", jlink_output)
        if not match:
            raise RuntimeError("could not determine J-Link version")
        exact("SEGGER J-Link", match.group(1), versions["jlink"])
        print(f"[OK] J-Link SWO viewer: {swo}")
        print(f"[OK] J-Link GDB server: {gdbserver}")
        print(f"[OK] J-Link runtime library: {find_jlink_library()}")
        gdb = shutil.which("arm-none-eabi-gdb")
        if not gdb:
            raise RuntimeError("arm-none-eabi-gdb is not installed")
        print(f"[OK] Arm GDB: {gdb}")
        flm = (
            arm_pack_root()
            / "AmbiqMicro/Apollo_DFP"
            / versions["apollo_dfp"]
            / "Flash/Apollo330P_510L.FLM"
        )
        if not flm.is_file():
            raise RuntimeError(f"Apollo DFP flash loader missing: {flm}")
        print(f"[OK] Apollo DFP: {versions['apollo_dfp']}")
        exact("Apollo DFP FLM SHA-256", file_sha256(flm), versions["apollo_dfp_flm_sha256"])


if __name__ == "__main__":
    try:
        main()
    except (
        AttributeError,
        FileNotFoundError,
        RuntimeError,
        subprocess.CalledProcessError,
    ) as error:
        print(f"[ERROR] {error}", file=sys.stderr)
        raise SystemExit(1) from error
