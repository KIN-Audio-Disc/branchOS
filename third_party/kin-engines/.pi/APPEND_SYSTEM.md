# kin-engines — project delta

This is the firmware engine-libraries repo — hosted-test-first C libraries a
consumer pins — **not** `leafos`, the Apollo510D platform template, or the
website/store: each is its own repo and pins this one (`docs/REPO_TOPOLOGY.md` §1).
**`AGENTS.md` is the enforceable rulebook and wins on any conflict**; this file is
only the delta. The reasoning — territory split, dispatch contract, locks,
escalation — is `KIN-AGENTS/docs/ORCHESTRATOR.md`: read it there, never restate it.

**Engines.** Gated, each its own CMake root + presets + build tree: `gyrfalcon`
colour rasteriser + op table · `noctilio` audio DSP · `nautilus` input/animation/HID ·
`pica` music-catalog format v2 · `weaver` playback queue · `kestrel` navigation view
table · `morpho` effects→gyrfalcon ops. Spec only, no CMake root, hence no gate
entry: `arachnid` debug/logging/statistics · `luscinia` synthesizer · `sepia` font
engine (+ host baker in `sepia/tools/fontbake/`, gated by its own selftest).

**Gate.** At the repository root, one command proves every gated engine, each in its own directory:

    cmake --preset host-debug && cmake --build --preset host-debug && ctest --preset host-tests

Inside one engine, `<engine>/`: the same steps with `ctest --preset host-debug` —
except `noctilio`, whose suites are `host-tests`, `host-tests-sse`, `host-tests-neon`
(ARM64 host only), `host-tests-tools` (nightly) and `device-tests`, matching its
`host-sse` / `host-neon` / `host-tools` presets. `gyrfalcon/ops/ops.json` edits mean
`python3 gyrfalcon/tools/genops/genops.py` then the same with `--check`; a stale
committed artefact is red.

**Releases.** A consumer pins an engine, not the tree, so the tag form is
`<engine>-v<version>`, annotated, one per engine. `git tag -l` is the authority,
not a list here; bump rules are `docs/VERSIONING.md` and the tag form is
`AGENTS.md` §4. The bare `v*` tags predate this convention — do not read them as
an exception, and do not add another.
