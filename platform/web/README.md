# KIN sketch host (browser half of the creative SDK)

Runs a sketch `.wasm` against the same `player` ABI the device implements
(`src/wasm_engine.c`), into a real RGB565 240x240 framebuffer, integer-scaled
with the Touch Ring drawn around the round display. Zero dependencies, no
build step: `platform/web` is plain ES modules plus a static server.

The creative loop (no hardware):

1. Edit a sketch, e.g. `sketches/blank/sketch.c`.
2. `make WASM_CC=/opt/homebrew/bin/wasm32-clang WASM=sketches/blank/sketch.wasm sketch`
3. `make web-preview WEB_WASM=sketches/blank/sketch.wasm` (or `node platform/web/serve.mjs`), then reload the page.

Point the host at any sketch with `?wasm=/path/to/sketch.wasm` in the URL
(paths are server-root-relative). `node --test platform/web/host.test.mjs`
proves the imports pixel-for-pixel without a browser.

## Ring input (exports, not imports)

This SDK is a P5.JS-style sketch layer for the Sharp LS012 display, one
layer above Gyrfalcon; LeafOS is built on this WASM foundation, with draw
work split across layers (text, gfx, menus/UI, indicator icons). Input
sits underneath all of those layers as pure transport: it delivers
events, never meaning. What a tap does or what rotation selects is the
sketch's design work; the SDK has no opinions about UX.

The Touch Ring around the display is the only HID besides the power
switch, and the owner's spec demands first-class support for it: *"Touch
Ring around the display is our only HID, outside a power switch. it needs
first class support as a input source with nice wrap aware parsing, for
clean inputs."* That wrap-aware parsing is why `on_rotate` delivers
pre-unwrapped signed steps — the host owns the 0°/360° seam (KIN_SPEC O7),
so a handler never sees a wrap jump when the finger crosses 12 o'clock.

A sketch receives input by implementing any of these exports (all
optional; absent ones are skipped, exactly like `setup`):

| Export | Signature | Units / meaning |
|---|---|---|
| `on_rotate` | `void on_rotate(int32_t steps)` | Signed steps on the **96-steps-per-turn** wheel grid, clockwise positive. Pre-unwrapped: small deltas across the seam. |
| `on_tap` | `void on_tap(void)` | A press released before the hold threshold. |
| `on_hold` | `void on_hold(void)` | A press held at/past the hold threshold; fired once (at the crossing while held, else at release). |
| `on_swipe` | `void on_swipe(int32_t dx, int32_t dy)` | **RESERVED — do not implement.** No host synthesises it (see below). |

Rules that hold everywhere:

- **Integer-only.** Steps, never degrees or pixels; no floats in event values.
- **Detection thresholds are named constants** in `platform/web/input.js` (`HOLD_THRESHOLD_MS`, `ROTATION_MIN_STEPS`): transport-level detection only, not gesture meaning.
- **Ordering.** Pending events drain in order immediately **before** each `draw(elapsed_ms)` — the device's drain-events-then-draw tick model.
- **No new import.** Input arrives as exports the sketch implements, so sketches that ignore input keep loading unchanged, with zero firmware registration needed.

`on_swipe` is reserved and deliberately not synthesised: whether a fast
rotation counts as a flick, and what a flick means, is undecided design
that belongs to the owner. The ABI reserves the name and signature so that
decision needs no ABI change; the host will not guess the
detection-vs-meaning boundary.

Device side: the firmware event vocabulary (rotate / tap / long-press /
swipe, `LK_EV_*`) is the same event set, so once the driver for the
Azoteq touch IC (IQS7222C) exists it can adopt these exports with no ABI
change — the `wasm_engine`
only needs to look up each `on_*` export by name at load and call it on
events, exactly as this host's `drainInputEvents` does. Until that driver
lands, the browser ring (the `<svg>` element is the pointer target;
`input.js` holds the DOM-free state machine) is the reference behaviour.

Viewer note: this local host executes the sketch itself — the no-hardware
path. A device-driven viewer (same surface, frames arriving over a transport)
is the other side of the seam in `host.js`: it is intended to arrive over USB
(`docs/CREATIVE_PLATFORM.md` names TinyUSB vendor bulk as the high-rate
mirror, alongside UAC2), and KDP (`docs/KDP.md`) is the display-list option
for constrained links.
