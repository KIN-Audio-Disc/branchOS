# Project agent instructions

## The product

KIN is a **creative music-player platform** on the Apollo510D Lite EVB
(Apollo510L SoC, Cortex-M55): a pocket-sized, always-offline music device with
a 240×240 round LCD, a thumb-ring + pointer-click input, USB-C (drag-and-drop
MSC + CDC sync), and BLE to mirror its UI to a phone or desktop for development
and debugging.

**Engineering.** A deterministic RTIC hardware-task runtime in a 1.07 MiB app
partition: four run-to-completion tasks (native mailbox IRQ 92, UI SysTick 30 Hz,
library STimer compare0 4 Hz, USB completion IRQ 95), no scheduler and no
Rust-half allocator. A WAMR WASM sketch drives the UI through a tiny native API
onto NemaGFX (RGB565, 30 Hz); CMSIS-DSP/NN and heliaAOT cover the audio DSP path;
the shipping miniBLE BLE host talks over OpenAMP/RPMsg to the installed CM4
controller — the binary this repo reverse-engineers in Ghidra (legacy Cordio
reference: `docs/BLUETOOTH.md`). Everything is in one scheduled image; there is
no second BLE ELF. KDP is a display-list protocol
that streams the 240×240 UI over BLE (~200 bytes/frame, not the 115 KB a
framebuffer would need) — a development mirror, not a product feature.
Development companion: **KIN Sync** (raylib desktop app) for watching what the
device draws. The iOS mirror terminal that used to be the second companion was
deleted in E6 — iOS is not being ported; KIN-CONNECT is the phone-facing path.

**UX and art direction.** The display is a circle and the interface is built
for it. Interaction is physical: the thumb-ring + pointer-click are the only
inputs, with haptic feedback per detent. The aesthetic is Apple-like clean
design without the bloat: wired and deterministic, no cloud, no streaming,
no DRM. The phone/desktop mirror shows the device's *own* UI decoded from KDP
primitives — never a local copy — but it exists purely for development and
debugging, not as a product feature.

Every task in this repo — including the reverse engineering of all 1,748 CM4
controller functions in Ghidra (complete since 2026-08-08; 0 `FUN_*` remain) —
exists to make that product real. The controller RE
decides which BLE features are reachable: dual-mode (BR/EDR + LE), LE Audio
(ISO/CIS/BIG) yes, BLE 5.4 PAwR yes (feature byte 5 = `0x19`, bits 43/44; host
LE handlers `0x2082`–`0x2086`). Classic BR/EDR is supported at the controller
level but needs a BR/EDR host stack on the M55 to use.

## BLE debugging procedure (dispatch @ble-diagnostics first)

A BLE HIL failure (connect drop, no-ATT, crash, scan miss) is diagnosed with
the paired-run procedure in `docs/BLE_DEBUGGING_PLAYBOOK.md` — device RTT +
raw-pyobjc Mac trace, correlated, then a dated evidence report under the
docs/BLE_DIAG_REPORTS/ host-side artifact directory. The playbook encodes the hard-won invariants of the
P2 investigation (watchdog-fingerprint timing, never-conclude-from-absence,
cache-clean-across-reset, test-invariant drafting). Diagnostics agents run
`rtt_log`/`ble_liveness`/`ble_trace`/`rtt-send`; only the orchestrator runs
the physical gates (`flash`, `hil-test`, `ble-hil-test`,
`ble-controller-check`).

## J-Link hardware access

Any command that opens or controls a SEGGER J-Link USB probe must run outside
the sandbox with elevated hardware access. This includes:

- `JLinkExe`, `JLinkSWOViewerCLExe`, and `JLinkGDBServer*`
- PyLink-based flash, controller, RTT and diagnostic scripts
  (`tools/ap510l_flash.py`, `tools/ap510l_radio.py`, `tools/rtt_log.py`,
  `tools/hil_test.py`, `tools/wasm_hot_reload.py`, `tools/ui_preview.py`)
- Make targets that invoke those tools or `tools/run_jlink.py` /
  `tools/hil_swo_test.py`. Derive that set from the tree, never from memory:

  ```
  awk '/^[a-z][a-z0-9 -]*:/{t=$1} /run_jlink|ap510l_flash|ap510l_radio|hil_swo_test|rtt_log|hil_test|wasm_hot_reload|ui_preview/{print t}' Makefile
  ```

Never interpret a sandboxed J-Link connection failure as a probe or target
failure.

## J-Link paths (macOS)

The J-Link install path is derived from the single version pin in
`config/tool-versions.json` (the `jlink` field, e.g. "9.62" ->
`/Applications/SEGGER/JLink_V962/`); tools/devtools.py reads that value to
build the runtime-library glob, so a SEGGER upgrade is a one-line config
change, not a second hand-edit here or in the tools. Set `JLINK_ROOT` when
invoking flash/debug targets:

    make flash JLINK_ROOT=/Applications/SEGGER/JLink_V962

On-board probe: AP510DLA-CBR, SWD, 4000 kHz.

Read-only source inspection and USB/probe enumeration that do not open the
J-Link interface may remain sandboxed.

## GhidraMCP reverse-engineering workflow

Active Ghidra project: `ap510l_cm4`
Program: `cm4_btdm_v1p4p0_raw.bin`
Arch: ARM Cortex-M4 LE, raw binary, 432 KB (0x00000000-0x0006bfff)
Address space: `ram` (single, default)
199 MCP tools available.

> **LIVE project location:** the Ghidra project the tooling actually uses lives at
> `/Volumes/KIN/FIRMWARE/branchOS/ghidra/ap510l_cm4`
> (outside this repo). The `ghidra/` directory in this repo holds a stale,
> gitignored Jul-25 snapshot (`ghidra/ap510l_cm4.rep`); future RE dispatches
> should target the sibling path, not the snapshot.

### Overview

- 1748 functions, 1748 custom-named — **0 `FUN_*` placeholders remain** (RE backlog fully cleared 2026-08-08; ISO/CIS/BIG path, vendor HCI, and SMP crypto all documented)
- BLE peripheral controller firmware for APOLLO510L target (type-3 BTDM v1.4.0,
  extracted to `artifacts/radio/cm4_btdm_v1p4p0_raw.bin`)
- Vector table at 0x0 with standard Cortex-M4 entries (Reset, NMI, HardFault, etc.)
- Single flash segment `ram: 00000000 - 0006bfff`

### Workflow rules

#### Function documentation (priority order)

1. **Decompile first** — use `decompile_function` to understand what a function does before renaming or commenting
2. **Rename then prototype** — use `rename_function_by_address` for the name, then `set_function_prototype` for return/param types
3. **Set a plate comment** — use `set_plate_comment` with one-line purpose summary after confirming via decompile
4. **Tag it** — use `add_function_tag` with tags like `ble`, `radio`, `nvic`, `timer`, `console`, `fault_handler`, `init`, `isr`, `syscall`, `scheduler`, `unknown` to classify functions for bulk queries
5. **Rename locals/params** — use `batch_rename_function_components` for parameter and local variable naming after understanding their roles from decompile
6. **Set variable types** — use `set_parameter_type`, `set_local_variable_type`, or `set_decompiler_variable_type` to give types to decompiler variables

#### Data type & struct workflow

1. **Detect structs** — use `suggest_field_names` at an address where a struct pointer is accessed to get AI-suggested field layouts
2. **Create or recreate structs** — use `create_struct` (first time) or `recreate_struct` (replace existing) with field JSON
3. **Import from C** — use `import_data_types` to parse existing C headers from the SDK into Ghidra's type manager
4. **Apply types** — use `set_global` for globals (name + type + plate comment in one call), `apply_data_type` for simpler cases

#### Cross-reference workflow

1. **Find callers** — use `get_function_callers` to see who calls a function before renaming it
2. **Find xrefs to data** — use `get_xrefs_to` on a global address to see all code that reads/writes it
3. **Bulk xrefs** — use `get_bulk_xrefs` with multiple addresses to batch-retrieve xrefs

#### Analysis & audit

1. **Find undocumented functions** — use `find_next_undefined_function` to walk through undocumented code by pattern
2. **Check completeness** — use `analyze_function_completeness` to score how well a function is documented
3. **Batch check** — use `batch_analyze_completeness` with comma-separated addresses
4. **Find code gaps** — use `find_code_gaps` to detect missed functions in gaps between existing ones
5. **Find similar functions** — use `find_similar_functions` to find structurally identical code (great for cloned peripheral drivers)

#### Globals

1. **Audit globals in a function** — use `audit_globals_in_function` before documenting a function to see which globals it touches
2. **Set globals** — use `set_global` for a single-call name+type+comment setup
3. **Audit a single global** — use `audit_global` to see what's missing before fixing

#### Comments

1. **Plate comments** — always add a plate comment at the function entry with one-line purpose
2. **Decompiler comments** — use `set_decompiler_comment` inline at specific addresses to explain non-obvious logic
3. **Disassembly comments** — use `set_disassembly_comment` for EOL comments on tricky assembly patterns
4. **Batch comments** — use `batch_set_comments` to set multiple comments at once
5. **Register map / peripheral struct addresses** — add plate comments on known peripheral base addresses

#### Inline scripts

Use `run_script_inline` for automation when MCP tools can't express the logic in one call.
Always prefer MCP tools over scripts when equivalent functionality exists.

#### Saving

1. Run `save_program` every ~50 documented functions to avoid losing work
2. Use `save_all_programs` before closing

### Address space note

This program has a single default address space `ram`. All addresses are used
without prefix (e.g. `00000454`, not `ram:00000454`).

### Useful quick commands

- `ghidra_list_strings filter=BLE` — find BLE-related strings
- `ghidra_search_functions_enhanced has_custom_name=false limit=10 sort_by=xrefs` — find most-referenced undocumented functions
- `ghidra_list_data_items_by_xrefs` — find globals with many references
- `ghidra_get_function_call_graph depth=3 direction=callers address=XXXX` — explore call tree

### Convention notes

- Function names: `snake_case` matching SDK style (e.g. `radio_ctrl_thread`)
- Globals: prefix `g_` for globals, `s_` for file-static
- Struct fields: lowercase with underscores, no Hungarian
- Tags: lowercase, hyphen-separated multi-word (`fault-handler`, `radio-init`)
