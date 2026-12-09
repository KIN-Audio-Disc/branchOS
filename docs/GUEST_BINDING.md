# The 34-import leafOS guest on this device

The default UI instantiates a GUEST beside a native leafOS core. The guest does
not emit a frame for the host to replay: it calls doors into the caller's core.
The pinned module was built from the exact local leafOS commit
`bbcde32d90343f6f45ba3711fb3a47dac51f5451` (untagged branch head) by leafOS's
own `scripts/build-creative-guest.mjs`; its pin is derived by that tree's
`scripts/gen-guest-pin.mjs`. Nothing here hand-writes the module or its manifest.

## What the module imports

`assets/creative/leafos-adopt.pin.json` names **34** function imports, and the
host test reads WAMR's own import table to assert the same split:

| module | count | what it is |
| --- | --- | --- |
| `leafos` | 31 | the 31 sketch doors, including `lk_wasm_screen_req`, `lk_wasm_text_align`, the lane-selective `lk_wasm_state_read_lane` and the two v8 `lk_wasm_transform*` doors, bound to the caller's core by `lk_wasm_attach()` |
| `albatross` | 3 | `alb_as_media_duration`, `alb_as_media_position`, `alb_as_toggle` |

There is no third import module. The `leafos` table in
`src/generated/leafos_symbols.c` is 83 doors (77 core + 6 host helpers);
the three Albatross doors are in their own generated table,
`src/generated/albatross_symbols.c`, and do not move `LK_WASM_ABI` (524371).
`tools/check_generated.py --write` derives both tables and the C byte array from
the pinned module; `tools/check_pins.py --write --only leafos` regenerates
`third_party/PINS.json`.

## What is bound, and what is honest refusal

`src/creative_guest.c` registers both tables with WAMR before instantiation and
refuses any other module or any fourth name by name. This firmware image does
**not** compile noctilio's transport or an Albatross projection, so the three
host answers are the authority's own sentinels, not device playback:

| door | answer | meaning |
| --- | --- | --- |
| `alb_as_media_duration` | `-1` | NOCTILIO UNKNOWN milliseconds: the page shows `--:--` / falls back |
| `alb_as_media_position` | `0` | not a measured position; the guest refuses it as a pair with UNKNOWN |
| `alb_as_toggle` | `-1` | `NO_AUTHORITY`: no transport exists here to flip |

The two time reads are the signed-seconds projection leafOS's
`tools/sketch-host.mjs` uses for an unbound host; the control door's `-1` is
named, never `0` (paused) or `1` (playing). Binding a real transport later
replaces these three C functions and leaves the generated tables and the guest
bytes alone.

Everything else stays as before: the caller ticks the core first, the guest
presents on even ticks, and the host closes the frame bracket after the guest.
Text metrics and the reference atlas are still absent, so the nine refused
`lk_wasm_*` doors remain refused by name.

The `creative_guest` host test instantiates the 34-import module and asserts
the exact 31/3 split and all three names; `tools/check_generated.py` derives
both door tables from the same pin.
