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
        ├── ghidra-docs.md
        ├── ble-radio.md
        ├── usb-kdp.md
        ├── kdp-ios.md
        ├── kdp-desktop.md
        ├── kdp-device-media.md
        ├── storage-media.md
        ├── audio-service.md
        ├── app-runtime.md
        └── verification-hil.md
```

Start OpenCode from the repository root. `orchestrator-andreas` is selected
through `default_agent`. The orchestrator may launch only the eleven named
subagents; worker agents cannot recursively launch other agents.

OpenCode discovers project agents from `.opencode/agents/`; each Markdown
filename is its agent ID. Agent files use YAML frontmatter followed by the agent
prompt.
