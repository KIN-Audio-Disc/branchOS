# KIN pi harness

Project-local pi orchestrator workflow for the KIN Apollo510D Lite firmware
template. Serves this project exclusively.

## What's installed (`.pi/settings.json` packages)

- `@tintinweb/pi-subagents` — agent machinery: `Agent`, `get_subagent_result`,
  `steer_subagent` tools, background agents with auto-notify, live widget,
  FleetView (navigable agent list below the editor, `↓` from an empty prompt),
  conversation viewer, graceful turn limits, `/agents` management menu.
- `pi-web-access` — `web_search`, `fetch_content` (URLs, PDFs, GitHub clones,
  YouTube/local video), `source_check`, `get_search_content`. Zero-config via
  Exa; add keys in `~/.pi/web-search.json` for other providers.
- `.pi/extensions/orchestrator.ts` — KIN workflow layer (ours): `dispatch`
  tool with structured contracts + hard-fail envelope, and a
  `subagents:failed` listener that pushes a structured `<task-failure>` message
  into the main session (failures are never silent). Locks are enforced
  single-writer (conflicting concurrent dispatches are refused), the
  pi-subagents RPC protocol version is verified before spawn, and transcript
  paths in dispatch details point at the package's real tmpdir location.
  Also LSP tooling for agents:
  - `lsp` tool — on-demand clangd/ruff diagnostics on one file, with an
    optional `fix:true` that auto-formats (clang-format / ruff format),
    matching the `make format` tools. Firmware sources resolve against
    `build/gcc-debug/compile_commands.json`, host tests against
    `build/host-tests/compile_commands.json` (exported since 2026-08-13),
    Python against the project venv's ruff.
  - Auto-LSP watcher — watches `src/`, `tests/`, `ports/`, `platform/` for
    any `.c`/`.h` write (any tool or agent; file-system level) and surfaces
    a compact, non-interrupting clangd diagnostics summary in-session
    (custom type `lsp-diagnostics`). Clean edits stay silent.
  - Auto-continuation — a background agent that exhausts its turn budget
    mid-task (`aborted`, made progress, partial output) is **not** a
    failure: the harness spawns a fresh background continuation with a
    doubled turn cap, transfers the contract locks to it, and reports
    `task-continued` instead of `task-failure` (max 2 continuations).
  - `.clangd` — points clangd at the firmware compile DB plus the
    arm-none-eabi newlib include path, killing the classic `printf
    undeclared` noise on this freestanding target. Requires clangd
    `--enable-config` (VS Code's clangd extension passes it by default).

## Agents (`.pi/agents/`)

Subagents run **`opencode-go/deepseek-v4-flash`** (2x usage tier) and the
main orchestrator session runs **`opencode-go/deepseek-v4-pro`** (1M ctx),
both `thinking: high`, `prompt_mode: replace` (no AGENTS.md inheritance →
slim contexts).

| Agent | Role | Tools |
|---|---|---|
| `scout` | read-only recon, compressed context | read/grep/find/ls/bash + web |
| `planner` | implementation plans | read/grep/find/ls/bash + web |
| `worker` | implements tasks | full built-ins + web |
| `reviewer` | code review (read-only) | read/grep/find/ls/bash |
| `ghidra-evidence` | CM4 controller evidence, addresses | read/grep/find/ls/bash, no extensions |
| `ble-migration` | BLE host (miniBLE) migration & parity | full built-ins, no extensions |
| `verification-hil` | host tests, HIL, CI | full built-ins, no extensions |
| `app-runtime` | WASM/display/input (RTIC hardware-task runtime in branchOS; legacy scheduler is an unlinked reference) | full built-ins, no extensions |

Every agent ends with a **FAILURE-SUMMARY instruction**: a failing agent must
end with `FAILED <error-code>` + completed/blocked/remains. Empty or silent
completion is itself a failure.

## Config files

- `.pi/subagents.json` — `fallbackSubagent: none` (unknown agent = hard error,
  no silent fallback), `disableDefaultAgents: true`, `toolDescriptionMode:
  compact` (saves ~1k tokens in the main prompt), `maxConcurrent: 4`,
  `scopeModels: true`, `strictAgentFiles: true` (a broken agent file fails
  startup loudly — never silently runs a different agent).
- `.pi/APPEND_SYSTEM.md` — compact orchestrator rules for the main session:
  goal-first dispatch, contracts, you run tests/commits, never trust a silent
  success, keep context lean, CM4 RE is done, evidence over vibes.

## How to use

First run: pi prompts to trust the project (`.pi/` is project-local). Accept.

- **Dispatch one task:** `dispatch` tool with `task`, `agent`, and the
  contract fields `creates`/`modifies`/`locks`/`excludes`/`deliverables`.
  Optional `template` (docs | evidence | code | audit | review) prepends
  canned workflow rules — e.g. `code` makes the agent run `lsp` on every
  edited file and `make test-c-gcc` before reporting.
  Foreground (default) waits up to `wait_timeout_s` (default 900) and returns
  the agent's output; a failure returns an explicit FAILED report with status,
  error, and a deliverables existence check.
- **Parallel work / don't block:** `dispatch` with `run_in_background: true`
  returns the agent id immediately; you get a completion/failure notification
  when it settles. Poll with `get_subagent_result({ agent_id, wait: true })`,
  steer with `steer_subagent`.
- **Waits that outlive the call:** if a foreground wait times out or you abort
  it, the agent CONTINUES in background — the result reports its id. Nothing
  is lost. Poll `get_subagent_result` for the outcome; a later failure
  surfaces as a `<task-failure>` notification.
- **Testing the orchestrator extension:** after `npm install` in `.pi/npm`,
  run `npm test` there; the installed package's behavioral tests cover lock
  enforcement, deliverables verification, transcript paths, prompt building
  and status classification. The harness lives in the gitignored npm cache,
  so this document names no tracked `node <file>.mjs` interface for a gate
  to check.
- **Watching agents:** the widget above the editor shows running agents;
  FleetView (`↓` on an empty prompt) lists them; `Enter` opens a live
  conversation viewer; `x` stops one. `/agents` manages types/settings.
- **Web:** `web_search` for research, `fetch_content` for pages/PDFs/GitHub
  repos/videos.

## Session rhythm (prevent the CI-failure loop)

- **Before every push:** `make preflight` (lint incl. clang-tidy + host tests +
  GCC-parity tests) — it's also wired into the pre-push hook. Skip with
  `git push --no-verify` only when you know the change is docs-only or
  trivial and CI can be the gate.
- **Push cadence:** push at the end of every session (or after each
  milestone). A 46-commit backlog pushed in one go turns CI into a bomb
  site — every error in the backlog fails the same run.
- **Changelog:** keep CHANGELOG.md current per session; a 31-commit
  catch-up is a recurring tax.
- **Docs:** when a code change lands, update ROADMAP/STATUS in the same
  session — the audit showed stale docs cost more to repair than write.

## Troubleshooting

- **`Failed to load extension ... Nested mappings are not allowed`** — a
  frontmatter value contains `: ` (colon+space). Quote the value or rephrase.
  `strictAgentFiles: true` surfaces these at startup, by design.
- **Tools missing in `-p` runs** — project-local resources need trust:
  append `--approve` (or accept trust in interactive mode once).
- **"pi-subagents is not ready"** from dispatch — the package isn't installed
  or loaded in this session; check `.pi/settings.json` packages.
- **Local forks** — `.pi/patches/resume-bg.mjs` patches the installed
  `@tintinweb/pi-subagents` so `Agent` resume honors `run_in_background`
  (upstream 0.15.0 blocks until the resumed agent finishes). We fork locally
  rather than upstreaming. Re-run after any `npm ci`:
  `node .pi/patches/resume-bg.mjs` (idempotent).
- **Agent tool `resume` blocks the session ("Working…") even with
  `run_in_background: true`** — a bug in `@tintinweb/pi-subagents@0.15.0`
  (the resume branch never checks `runInBackground`; upstream is at the
  latest version with no fix). Don't use `Agent` resume in orchestrator
  flows: dispatch is the non-blocking path — turn-limited background agents
  are auto-continued, and a completed agent's work is retrieved with
  `get_subagent_result`.
- **J-Link / HIL** — agents never run J-Link targets (sandbox rules in
  `AGENTS.md`); the orchestrator runs them with
  `JLINK_ROOT=/Applications/SEGGER/JLink_V962` outside the sandbox.
- **Transcripts** — each agent streams a JSONL transcript to
  `<os-tmpdir>/pi-subagents-<uid>/<encoded-cwd>/<session>/tasks/<agent-id>.output`.
