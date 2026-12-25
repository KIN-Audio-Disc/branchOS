# The 40-import leafOS guest and the pure-WAMR host

The default UI (`AP510_UI_SOURCE=as`) is a pure-WAMR host: the pinned leafOS
**core wasm** and the pinned creative **guest wasm** are both instantiated in
one WAMR runtime by `src/creative_guest.c`. No native C leafOS translation unit
is compiled and there is no native `lk_core` arena any more. The guest does not
emit a frame for the host to replay: it calls doors, the host bridges them to
the core wasm's exports, and the guest draws its pages through those doors.

Both modules come from the vendored leafOS v0.41.1 release tag commit
`50a84f9` (`third_party/leafos/dist/`, the UI-framework tree), pinned by
`third_party/PINS.json` and
derived into C byte arrays by `tools/check_generated.py --write`:

| artefact | bytes | sha256 | facts |
| --- | --- | --- | --- |
| `dist/leafos-core.wasm` | 175,937 | `117abed7…` | zero imports, 57 pages, 221 exports, no `lk_wasm_abi` |
| `dist/leafos-creative.wasm` | 104,960 | `c8d4f11d…` | ABI 524374, 40 imports, 2/2 FIXED pages |

The generated C arrays are `src/generated/leafos_core_wasm.inc` and
`src/generated/guest_wasm.inc`; the firmware flashes and the host test
instantiates those exact bytes.

## What the guest imports

`third_party/leafos/dist/leafos-creative.pin.json` names **40** function
imports, and the host test reads WAMR's own import table to assert the same
split:

| module | count | what it is |
| --- | --- | --- |
| `leafos` | 34 | 30 scalar core doors (drawing, transport, motion, nav, settings, sketch flush, colour) plus 2 blob doors whose guest bytes the host stages into the core's space, plus the 4 host helpers: `lk_wasm_sketch_begin`, `lk_wasm_sketch_stream`, `lk_wasm_state_read_lane`, `lk_wasm_world_authored` |
| `albatross` | 6 | `alb_as_media_duration`, `alb_as_media_position`, `alb_as_toggle`, `alb_as_pingpong_start`, `alb_as_pingpong_stop`, `alb_as_pingpong_status` |

There is no third import module. `src/generated/leafos_symbols.c` is the
pin's FULL 86-door table (79 core doors + 7 host helpers); `int32_t
leafos_door_abi()` returns 524374 (version 8 in the high half, 86 doors in the
low half). The seven host helpers are the ones in `tools/sketch-api.json`
(`hostImports`): the four the guest imports plus `lk_wasm_sketch_frame`,
`lk_wasm_sketch_capture_open` and `lk_wasm_state_read`. The six Albatross doors
are in their own generated table, `src/generated/albatross_symbols.c`.
`tools/check_generated.py --write` derives all of it, and cross-checks every
core door against the published exports of `dist/leafos-core.wasm`.

## How a door is served

- **Core door** (79 rows): the generated wrapper forwards the i32 arguments to
  `creative_guest_core_door()`, which calls the core wasm export of the same
  name. A door whose signature leads with `(ptr, len)` (the pin's `blob` kind:
  `lk_wasm_transform`, `lk_wasm_text_p5`, `lk_wasm_coverage`,
  `lk_wasm_font_face`, `lk_wasm_res_chunk`) first copies the guest's bytes into
  the core's own sketch scratch (`lk_wasm_sketch_scratch_ptr/cap`), so the core
  only ever sees an offset in its own linear memory.
- **Host helper** (7 rows): implemented in `src/creative_guest.c` because the
  guest cannot read the core's memory. The recorder install/stream/frame doors
  read the core's sketch capture exports; `lk_wasm_state_read_lane` copies the
  core's `state_core` + `state_host` prefix or the `motion_state` tail;
  `lk_wasm_world_authored` copies the guest's encoded TLV+CRC record verbatim
  into one bounded host record (leafOS's refusal names -1 present, -2 len,
  -3 ptr).
- **Albatross doors**: the host holds one bound authority snapshot
  (`creative_guest_bind_albatross`) and projects it through the core's own
  `lk_wasm_alb_ms_to_s` / `lk_wasm_media_set` / `lk_wasm_playing` /
  `lk_wasm_toggle_play` doors. With nothing bound they answer the authority's
  own sentinels, never a fake zero: duration -1 (`UNKNOWN`), position -1
  (`UNKNOWN`), toggle -1 (`NO_AUTHORITY`), and the three ping-pong doors -1.

`src/creative_guest.c` refuses any other module or any unlisted name before
instantiate, and refuses the pin's nine `refusedDoors` (the four pointer-
retaining binds, `lk_wasm_sketch_capture_set` and the retired
`fill`/`no_fill`/`stroke`/`no_stroke`) by name.

## Tick order and the state channel

`src/ui_source_as.c` drives the host. Per 30 Hz panel frame:

1. collect input as `LK_EV_ROTATE` / `LK_EV_TAP` events and queue them with
   `creative_guest_event` (`lk_wasm_event`);
2. two core ticks, `creative_guest_core_tick` (`lk_wasm_tick`) at 60 Hz;
3. `creative_guest_tick(tick)`: append the shell's 21-field `state_host` record
   to the core's state lane (`lk_wasm_state_host` at `lk_wasm_heap_base`), call
   the guest's `present(tick)` (which reads the lane, draws through the doors
   and publishes its authored-world record), then close the frame bracket by
   replaying the captured whole-frame stream through the core's
   `lk_wasm_replay_ops` (the core's own `c_dirty_reset` + execute +
   `c_quantize_frame` + `lk_cost_fill`, so the frame hash and the cost record
   describe the frame the guest just drew);
4. pack the panel with gyrfalcon's `c_quantize_to(LK_PACK_RGB565)` over the
   core's RGB888 work plane, then `display_service_present()`.

The shell's `state_host` record is the pin's 21 fields (ids 64..84): the three
system colours and four layer gates from the core's `lk_wasm_token_get` /
`lk_wasm_layer_visible_get`, empty label + cover 0 as named zeros, ids
70,71,72,75..79 mirrored verbatim from the guest's latest `worldAuthored`
record (omitted when absent or corrupt — the CRC-32 is checked with the
`leafos_wire.h` contract), and host facts 73/74 from the bound Albatross
snapshot (else 0 / -1) with asset -1 and codec/bits/channels/rate 0.

Text metrics and the reference atlas are still absent, so the nine refused
`lk_wasm_*` doors remain refused by name.

The `creative_guest` host test (`tests/test_creative_guest.c`) instantiates the
pinned core and guest bytes, asserts the 34/6 import split, the ABI 524374
handshake, the 2/2 fixed guest memory, the 60/30 ordering, the closed frame
bracket, the extended 21-field state_host lane (mirror, host-fact defaults and
bound values, old-reader skip), the verbatim `worldAuthored` copy and the
refusals; `tools/check_generated.py` derives the tables from the same pins.
