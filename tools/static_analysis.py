#!/usr/bin/env python3
"""Run pinned clang-tidy over every application translation unit."""

import argparse
import concurrent.futures
import json
import os
import pathlib
import shlex
import subprocess
import sys
import tempfile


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


def synthesize_missing_entries(missing, template):
    """Clone a src compile command for config-gated sources.

    The AIC3204 audio-DSP sources are compiled only when
    AP510_ENABLE_AIC3204=ON (CMake option, OFF by default), so they are
    absent from the default build's compile_commands.json. To keep
    clang-tidy coverage of every application source regardless of the
    option, synthesize their commands from a template src entry (same
    target flags) with the source swapped and the option define added.
    """
    command = template.get("command")
    if not command:
        return []
    parts = shlex.split(command)
    src_index = None
    for i, part in enumerate(parts):
        if part == "-c" and i + 1 < len(parts) and parts[i + 1].endswith(".c"):
            src_index = i
            break
    if src_index is None:
        return []
    entries = []
    root = pathlib.Path(__file__).resolve().parents[1]
    for source in missing:
        cloned = list(parts)
        cloned[src_index + 1] = str(source)
        if source.name in ("ble_mini_host.c", "ble_mini_kdp.c"):
            # miniBLE host integration (gated by AP510_BLE_HOST=miniBLE): the
            # Cordio template lacks the miniBLE include dir and the host define.
            if not any(p == f"-I{root}/ports/miniBLE" for p in cloned):
                cloned.insert(1, f"-I{root}/ports/miniBLE")
            if not any(p.startswith("-DAP510_BLE_HOST_MINI") for p in cloned):
                cloned.insert(1, "-DAP510_BLE_HOST_MINI=1")
        elif not any(p.startswith("-DAP510_ENABLE_AIC3204") for p in cloned):
            cloned.insert(1, "-DAP510_ENABLE_AIC3204=1")
        entries.append(
            {
                "directory": template.get("directory", ""),
                "command": shlex.join(cloned),
                "file": str(source),
            }
        )
    return entries


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--compile-commands", type=pathlib.Path, required=True)
    args = parser.parse_args()

    root = pathlib.Path(__file__).resolve().parents[1]
    database = args.compile_commands / "compile_commands.json"
    if not database.is_file():
        raise RuntimeError(f"compilation database missing: {database}; run make build")

    entries = json.loads(database.read_text(encoding="utf-8"))

    # Host-gated sources: only one BLE host is compiled per build tree, so the
    # other host's app source is absent from this database. Its real compile
    # command (with the right include paths and -include shims, which are far
    # too many to synthesize) lives in that host's own tree, so borrow it.
    # BLE_BUILD_DIR is suffixed with the host name; see the Makefile.
    #
    # Only cordio needs this: it is no longer the default, and it disappears
    # entirely when the legacy host is removed -- delete this block with it.
    for other_tree in (root / "build" / "gcc-release-ble-cordio",):
        other_db = other_tree / "compile_commands.json"
        if not other_db.is_file():
            continue
        have = {pathlib.Path(e["file"]).resolve() for e in entries}
        for entry in json.loads(other_db.read_text(encoding="utf-8")):
            path = pathlib.Path(entry["file"]).resolve()
            if path.is_relative_to(root / "src") and path not in have:
                entries.append(entry)
                have.add(path)

    sources = sorted(
        {
            pathlib.Path(entry["file"]).resolve()
            for entry in entries
            if pathlib.Path(entry["file"]).resolve().is_relative_to(root / "src")
        }
    )
    expected = sorted((root / "src").glob("*.c"))
    missing = sorted(set(expected) - set(sources))
    if missing:
        # The synthesizer below clones a *default-tree* command, so it can only
        # stand in for sources that differ from the default build by a define,
        # not by a whole vendor stack. Say so plainly rather than emitting a
        # command that cannot compile.
        legacy = [p for p in missing if p.name == "ble_peripheral.c"]
        if legacy:
            print(
                "static_analysis: skipping ble_peripheral.c — the legacy Cordio host is "
                "not in this build tree. Run `make build-ble BLE_HOST=cordio` to have it "
                "linted from that tree's database.",
                flush=True,
            )
            missing = [p for p in missing if p not in legacy]
    database_dir = args.compile_commands
    if missing:
        # Option-gated sources (e.g. AIC3204 audio DSP behind
        # AP510_ENABLE_AIC3204=OFF) are not in the default build's database.
        # Synthesize their commands from a template src entry so coverage of
        # every application source is preserved regardless of the option.
        template = next(
            (
                entry
                for entry in entries
                if pathlib.Path(entry["file"]).resolve().is_relative_to(root / "src")
            ),
            None,
        )
        synthesized = synthesize_missing_entries(missing, template) if template else []
        if not synthesized:
            names = ", ".join(path.name for path in missing)
            raise RuntimeError(f"application sources missing from compile_commands.json: {names}")
        temp_dir = pathlib.Path(tempfile.mkdtemp(prefix="static-analysis-"))
        (temp_dir / "compile_commands.json").write_text(
            json.dumps(entries + synthesized), encoding="utf-8"
        )
        database_dir = temp_dir
        sources = sorted(set(sources) | set(missing))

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

    # Sequential clang-tidy over ~60 TUs took 40 s of the ~90 s local preflight
    # budget, dominated by per-TU process startup. Each TU is independent: run
    # them in parallel. Default is conservative (each clang-tidy can hold ~1 GB
    # RSS), overridable via STATIC_ANALYSIS_JOBS.
    def lint_source(source):
        print(f"clang-tidy: {source.relative_to(root)}", flush=True)
        subprocess.run(
            [
                clang_tidy,
                "-p",
                str(database_dir),
                "--warnings-as-errors=*",
                *system_arguments,
                f"-header-filter={root}/src/",
                str(source),
            ],
            cwd=root,
            check=True,
        )

    jobs = int(os.environ.get("STATIC_ANALYSIS_JOBS", "4"))
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = [pool.submit(lint_source, source) for source in sources]
        for future in concurrent.futures.as_completed(futures):
            future.result()  # raises the first failure in completion order


if __name__ == "__main__":
    try:
        main()
    except (FileNotFoundError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"[ERROR] {error}", file=sys.stderr)
        raise SystemExit(1) from error
