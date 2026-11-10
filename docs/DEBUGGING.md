# Debugging

## RTT logging

`printf()` is retargeted (`src/debug.c`) to SEGGER RTT channel 0 — a circular
buffer in SRAM that the J-Link reads directly (no ITM/TPIU/SWO pin or debug
power-domain configuration needed; SWO is not functional on this board). The
Ambiq SDK's `am_util_stdio_printf()` is routed to the same channel, so both the
app and SDK driver messages land on one terminal.

Attach with `make view`, or flash and attach in one command with `make run`:

```sh
make view        # attach to the live RTT stream
make run         # flash, reset, and attach to the RTT stream
make hil-test    # flash and require the boot markers on RTT channel 0
```

## Source debugging with GDB

Build the Debug preset:

```sh
make build-debug
```

In one terminal, start the server:

```sh
make gdbserver
```

In another, attach the configured Arm GDB client:

```sh
make gdb
```

Use `PROBE=<serial>` on the server command when multiple probes are connected.
The Debug preset uses `-Og`, preserves frame pointers, and disables fast math so
stepping and variable inspection remain understandable.

## Editor integration

The checked-in VS Code/Codium configuration provides build, test, analysis,
flash, and Cortex-Debug entries. Recommended extensions are declared in
`.vscode/extensions.json` and the dev container.

clangd reads the compilation database from
`build/apollo510dL_evb/compile_commands.json`. Run `make setup` or
`make configure` if editor diagnostics cannot find SDK headers.

## Reading the link map

`build/apollo510dL_evb/ap510dl_template.map` answers questions such as:

- Which archive object introduced a symbol?
- How much flash or RAM does a component use?
- Was a HAL driver actually linked?
- Where did the linker place a section?

Use `make size` for the supported summary before interpreting the raw map.

## Fault investigation checklist

1. Rebuild with `make build-debug`.
2. Attach GDB and inspect the exception frame, stack pointer, and fault status
   registers.
3. Confirm the image uses the intended linker script and application base.
4. Check whether a peripheral's clock and power domain were enabled before use.
5. Confirm interrupt ownership; do not let two layers install competing vector
   handlers.
6. Reproduce with the smallest peripheral operation possible.

When a flash operation itself fails, do not manually resume the halted core.
Correct power, connection, target, or DFP issues and rerun `make flash`.
