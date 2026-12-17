# miniBLE architecture

## 1. Ownership

`minible` owns the **host-neutral lifecycle and numeric state** of the BLE
stack. It is a static C11 library with caller-owned POD state. The firmware
owns the radio/HCI transport, timers and storage, and feeds this engine events
through the public ABI in `include/minible/minible_abi.h`.

## 2. The second-connection regression

The template's `ports/miniBLE/miniBLE.c` disconnect demux records the exact
Lite failure: a disconnect event read the handle at the no-plen offsets, so
`conn_remove()` missed it, `s_conns[i].in_use` stayed set and advertising was
never re-armed. A second `CONNECT_IND` therefore found no slot.

`src/minible_lifecycle.c` prevents that by construction:

1. `MB_EVT_CONNECT_IND` claims a slot (free first; then a stale slot for the
   same peer; then any stale slot) and sets `MB_STATE_CONNECTED`.
2. `MB_EVT_DISCONNECT_IND` clears the slot by handle, drops the active count
   and, at zero links, emits `MB_ACT_ADV_RESTART` and sets the intent.
3. `MB_EVT_ADV_STARTED` clears the intent and sets `MB_STATE_ADVERTISING`.
4. The next `CONNECT_IND` is accepted and lands in the same slot.

`tests/test_connection_lifecycle.c:second_connection_after_disconnect` executes
the full sequence and asserts slot 0 is reused with `connect_accepts == 2`.
Stale-slot reclamation and bond-aware reconnect (`MB_ACT_LTK_LOOKUP`) have
their own cases in the same file.

## 3. Module boundaries

- `src/minible_hci.c` normalizes `[code][plen][payload]` and clamps a declared
 plen longer than the bytes present or the ABI payload cap; it reports
 `truncated` instead of reading past the buffer. The disconnect frame uses the
 controller's `[status][handle u16][reason]` parameter order.
- `src/minible_att.c` ports the template's bounded response appends, global
 handle-slot indexing (`handle - 1`, never a service-local index), prepare/execute
 echo and CCCD/MTU callbacks. Callbacks are POD events, not function pointers.
- `src/minible_bond.c` translates SMP key bits into the fixed key mask, projects
 CCCD changes onto existing records and returns an LTK lookup/reply intent.
- `src/minible_recovery.c` is the detector half of the template's
 `ble_recovery.c`: CONN_DROP streak, advertising verify, connection stale and
 HCI-alive. Deadlines are wrap-safe and use only the caller's `now_ms`.
- `src/minible_abi.c` is the thin public wrapper layer and health counters.

## 4. Non-goals

No radio/HAL, SMP, LE Audio, BR/EDR, FreeRTOS/WSF timers, MRAM, device identity,
allocator, float or clock read lives here. A firmware host may map returned
actions onto HCI commands; that mapping is target code, not this engine.

Version boundary is the annotated tag `minible-v<version>`, per
`kin-engines/docs/VERSIONING.md`; there is no changelog in this repo.
