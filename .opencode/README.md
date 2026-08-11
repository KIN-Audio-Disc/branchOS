# Apollo510D Lite Firmware — OpenCode Multi-Agent System

This package configures a primary `orchestrator` plus specialist subagents for the
KIN Apollo510D Lite firmware template and the `ap510l_cm4` BLE controller reverse
engineering effort.

## Install

Copy both items to the repository root:

```text
opencode.json
.opencode/
```

The resulting layout must be:

```text
KIN_Apollo510D_Lite_Template/
├── opencode.json
├── AGENTS.md
└── .opencode/
    ├── README.md
    └── agents/
        ├── orchestrator-andreas.md
        ├── ghidra-evidence.md
        ├── ble-migration.md
        ├── usb-kdp.md
        ├── kdp-clients.md
        ├── kdp-device-media.md
        ├── storage-media.md
        ├── audio-service.md
        ├── app-runtime.md
        ├── wasm-playground.md
        └── verification-hil.md
```

Start OpenCode from the repository root. `orchestrator-andreas` is selected
through `default_agent`. The orchestrator may launch only the eleven named
subagents; worker agents cannot recursively launch other agents.

OpenCode discovers project agents from `.opencode/agents/`; each Markdown
filename is its agent ID. Agent files use YAML frontmatter followed by the agent
prompt.

### Org chart (2026-08-11)

Roster changes made to serve the current roadmap (miniBLE migration first):

- **@ghidra-docs → @ghidra-evidence** — redeployed from "maintenance mode" to
  controller evidence consultant: answers controller-behavior questions with
  addresses and validates migration claims (RE is complete: 1748/1748 named).
- **@ble-radio → @ble-migration** — promoted to dedicated miniBLE migration
  lead; its job description is the `BLE_MIGRATION.md` §2 gap table. The Cordio
  caretaker gate (keep the fallback green until parity) moved to
  @verification-hil.
- **@kdp-ios + @kdp-desktop → @kdp-clients** — merged into one agent (both
  mirror endpoints are built; remaining work is conformance + live validation).
- **@wasm-playground — hired (2026-08-11)** — dedicated WASM UI playground
  SDK designer (design-first: `docs/PLAYGROUND_SDK.md` before code); the freed
  slot from the merge went to this hire.
