# The sketch contract

Authoritative for: what a sketch may import, what it must export, how it is
sandboxed, and how it is replaced at runtime.

A sketch is the **only untrusted code** on the device. Everything here exists to
keep that true without making sketches unpleasant to write.

## 1. The imports are generated, not hand-written

A sketch's imports *are* the renderer's primitive ops. The op table (owned by
`gyrfalcon`) generates the header a sketch includes, and the same table generates
the wire and the host bindings. Consequences:

- a sketch cannot call something the renderer does not implement;
- the browser and the device accept the same imports by construction;
- adding an op is one table row, not five coordinated edits.

## 2. Lifecycle

| Symbol | Required | Contract |
|---|---|---|
| `setup()` | optional | runs once, after a successful load |
| `draw(tick)` | **required** | runs every logical tick; `tick` is an integer, never milliseconds |
| `on_rotate(int32 steps)` | optional | signed steps on the 96-grid, **pre-unwrapped** — a handler never sees the 0°/360° seam |
| `on_tap()` | optional | press released before the hold threshold |
| `on_hold()` | optional | press held past the threshold, fired once |
| `on_swipe(dx, dy)` | reserved | never synthesised; the name and signature are reserved so the decision needs no ABI change |

A module without `draw` is rejected at load. A sketch that implements none of the
input handlers still loads and runs.

## 3. Why input is exports, not imports

Imports are resolved at instantiation, so **adding an import breaks every sketch
that already exists** until the firmware registers it. Exports are looked up by
name and skipped when absent. Gesture vocabulary therefore grows without ever
breaking a shipped sketch — and gesture *meaning* stays the sketch's business,
never the kernel's.

The event order is fixed: pending events drain immediately before each `draw`.

## 4. Quota

A sketch receives a **per-tick instruction budget**. Exhausting it disables the
sketch for the session; the previously running instance stays active and the
fallback scene is drawn. Memory is bounded by a fixed guest heap plus a fixed
linear-memory arena sized to hold two instances (a hot swap needs both alive for
one instant).

No sketch can starve the device, and starving it is reported rather than silent.

## 5. Resources

A sketch never holds device memory and never sees a device pointer.

- It declares resources once: `id`, `kind`, `format`, and 1..N LODs, each a
  guest-memory range copied out by the host **during the call**.
- The device decodes the highest LOD it can and streams the rest; the guest only
  ever refers to an `id`.
- Validation is two-pass: every guest range is bounds-checked before anything is
  copied.
- LOD policy (which level, when to escalate, when to stop) is a port concern.

## 6. Hot swap

1. `reload_begin(size, crc)` → stage into the inactive slot.
2. `reload_write(offset, data, size)` → contiguous, no gaps.
3. `reload_commit` → verify magic and CRC, load, instantiate, resolve `setup` and
   `draw`, run `setup`.
4. On any failure or trap: destroy **only the new instance**, keep the old one.

A swap is atomic from the outside: the panel never shows a half-swapped state.

## 7. One sketch, two hosts

A sketch never knows which side it is on. The browser runs the same C through
wasm against the same op model, so "works in the browser, fails on the device"
reduces to a difference in a port, not a difference in the sketch.

It does not know what it is reading from either: the facts a page draws arrive
as the CORE'S OWN state record, `state_core` (the table's opcode, `0xCD` in v5)
emitted in every tick, with the shell's `state_host` (`0xCB`) appended at its
tail. Both are the pin's TLV records and both are read through one generated
walk (`src/generated/state.generated.ts`), so a host supplies facts instead of writing a
byte layout — a field the record appends later is skipped by its declared width
rather than misread, and ids 16..20 now carry the core's observed nav input to
AS (screen, C-classified zone, angle, seq and the raw tap radius from which AS
classifies its own zone), through `lk_wasm_screen_req` and SETTINGS' two generic
typed-setting doors `settingGet`/`settingSet` and the guest's one authored-world
publish `worldAuthored` (`lk_wasm_world_authored`) (ABI 524374, version 8: 86
doors = 79 core imports + 7 host helpers). The doors are named in `docs/API.md`
("The state channel").

## 8. Versioning

The op surface is data, generated and gated. A change to the table is a wire
change and a SDK change in the same commit, because both come from the table.
The blob format is versioned separately (`LK01`), one-way, failure-atomic.
