#!/usr/bin/env python3
"""Run pinned clang-tidy over every application translation unit."""

import argparse
import json
import os
import pathlib
import shlex
import subprocess
import sys


def compiler_system_includes(compiler):
    queries = ("../../../../arm-none-eabi/include",)
    paths = []
    for query in queries:
        output = subprocess.check_output([compiler, f"-print-file-name={query}"], text=True).strip()
        path = pathlib.Path(output).resolve()
        if path.is_dir() and path not in paths:
            paths.append(path)
    if not paths:
        raise RuntimeError(f"could not discover system headers from {compiler}")
    return paths


def clang_resource_include(clang_tidy):
    """Find the resource headers bundled with the pinned clang-tidy wheel."""
    executable = pathlib.Path(clang_tidy).resolve()
    venv = executable.parent.parent
    candidates = sorted(
        venv.glob("lib/python*/site-packages/clang_tidy/data/lib/clang/*/include"), reverse=True
    )
    for path in candidates:
        if (path / "stdatomic.h").is_file() and (path / "arm_mve.h").is_file():
            return path
    raise RuntimeError(f"could not discover clang resource headers beside {clang_tidy}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--compile-commands", type=pathlib.Path, required=True)
    args = parser.parse_args()

    root = pathlib.Path(__file__).resolve().parents[1]
    database = args.compile_commands / "compile_commands.json"
    if not database.is_file():
        raise RuntimeError(f"compilation database missing: {database}; run make build")

    entries = json.loads(database.read_text(encoding="utf-8"))
    sources = sorted(
        {
            pathlib.Path(entry["file"]).resolve()
            for entry in entries
            if pathlib.Path(entry["file"]).resolve().is_relative_to(root / "src")
        }
    )
    # Every src/*.c must be compiled by SOMETHING. Either this configuration's
    # compilation database has it, or config/optional-sources.json declares it
    # optional and names the switch that enables it. A file in neither is in no
    # target at all — which is how catalog_mount once passed its host test while
    # the firmware image contained no catalog code.
    optional_manifest = root / "config" / "optional-sources.json"
    declared_optional = {}
    if optional_manifest.is_file():
        declared_optional = json.loads(optional_manifest.read_text(encoding="utf-8")).get(
            "optional", {}
        )

    expected = sorted((root / "src").glob("*.c"))
    missing = sorted(
        path for path in set(expected) - set(sources) if path.name not in declared_optional
    )
    if missing:
        names = ", ".join(path.name for path in missing)
        raise RuntimeError(
            "application sources in no target (absent from compile_commands.json and not "
            f"declared in config/optional-sources.json): {names}"
        )
    unknown_optional = sorted(
        name for name in declared_optional if not (root / "src" / name).is_file()
    )
    if unknown_optional:
        raise RuntimeError(
            "config/optional-sources.json names files that do not exist: "
            + ", ".join(unknown_optional)
        )

    first_command = entries[0].get("command")
    if first_command:
        compiler = shlex.split(first_command)[0]
    else:
        compiler = entries[0]["arguments"][0]
    clang_tidy = os.environ.get("CLANG_TIDY", ".venv/bin/clang-tidy")
    resource_include = clang_resource_include(clang_tidy)
    # Do not feed clang GCC's compiler-intrinsic headers: GCC arm_mve.h and
    # stdatomic.h use GCC-only builtins. Clang's matching resource headers plus
    # the target C library preserve the embedded compilation model.
    system_arguments = [
        "--extra-arg-before=-nostdinc",
        f"--extra-arg-before=-isystem{resource_include}",
        *[f"--extra-arg-before=-isystem{path}" for path in compiler_system_includes(compiler)],
    ]
    for source in sources:
        print(f"clang-tidy: {source.relative_to(root)}", flush=True)
        subprocess.run(
            [
                clang_tidy,
                "-p",
                str(args.compile_commands),
                "--warnings-as-errors=*",
                *system_arguments,
                str(source),
            ],
            cwd=root,
            check=True,
        )


if __name__ == "__main__":
    try:
        main()
    except (FileNotFoundError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"[ERROR] {error}", file=sys.stderr)
        raise SystemExit(1) from error
