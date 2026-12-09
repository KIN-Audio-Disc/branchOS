# miniBLE ABI

## Authority and generated views

`abi/abi.json` is the only place enum values, limits, struct byte widths and
golden bytes are written. `tools/gen_abi.py` writes exactly:

- `abi/generated/minible_abi.h` — enums, limits, version and struct widths
- `abi/generated/minible_events.inc` — `{value, name}` event/action pairs
- `abi/generated/minible_status.inc` — `{value, name}` status pairs

`tools/gen_golden.py` writes `tests/fixtures/connection-lifecycle.golden.txt`,
`tests/fixtures/hci.golden.txt` and `tests/fixtures/att.golden.txt`, validating
the encoded packets against the ABI limits. Both generators support `--check`
(verify, write nothing) and are CTest rows (`abi-authority`, `golden-authority`).
Never hand-edit a generated file: change `abi.json` and rerun the generator.

## C surface

`include/minible/minible_abi.h` includes the generated header and declares only
integer/POD records and `int32_t` entry points:

| Prefix | Purpose |
|---|---|
| `mb_init`, `mb_shutdown`, `mb_abi_version` | caller-owned engine lifetime |
| `mb_lifecycle_*` | event step, state/slot query, accept gate, intent drain |
| `mb_hci_*` | `[code][plen][payload]` normalization and event demux |
| `mb_att_*` | attribute registration, bounded PDU processing, CCCD query |
| `mb_bond_*` | pair/CCCD projection, LTK lookup, LTK-reply intent |
| `mb_health_*` | recovery event/tick with a caller-supplied `now_ms`, counters |

`mb_lifecycle_step` and `mb_health_event`/`mb_health_tick` return the number of
actions written, or a negative-from-authority status (`MB_ERR_*`) when an
argument or the caller's action capacity is invalid. No function allocates,
reads a clock, performs I/O or invokes a host callback.

`tests/test_abi.c` pins the four public struct byte widths to the generated
`MB_ABI_BYTES_*` constants. `tests/test_golden.c` replays the generated lifecycle
trace and re-derives the generated HCI/ATT bytes through the engine.
