# INTERACTION — the laws behind the wheel

Status: **contract, 2026-10-31.** This is the "why" behind the shape in
`docs/RADIAL_OS.md`. That document says the OS is a polar pie; this one names
the human-factors rules that make a pie a usable menu rather than a spinning
picture.

The rule is simple: **a named law is a design constraint, not a quote.** Every
section below says what the law predicts, where it lands in leafOS, and which
test or source file makes the claim checkable.

## 1. The laws that actually bind this product

| law | what it predicts | where it lands in leafOS | the check |
|---|---|---|---|
| **Fitts's law** — `T = a + b · log2(1 + D/W)` | Time to acquire a target grows with distance and shrinks with target width. Wide, close targets are cheap; a target that moves while it is being acquired is not a target. | The HOME ring has **six** sectors (the AS page declarations, 60° each — a 103 px chord at the label radius) fixed in screen space; the wheel never moves the selection, it drives the context parameter. A finger already on a sector never has to chase it. | `tests/leafos-nav.test.mjs`; the AS sector declarations in `src/pages/home.ts`. |
| **Hick's law** (Hick–Hyman) — `T = a + b · log2(n + 1)` | Choice time grows logarithmically with the number of equally likely choices. | Six named sectors at HOME (back/browse/play/playlist/history/settings), each a short verb or noun that fits its 103 px chord at em 12 with room to spare. Depth is **one screen at a time**; BROWSE is a cursor grid, not extra sectors competing at landing. | `LK_NAV_SECTOR_COUNT = 6`; `docs/RADIAL_OS.md` §3/§4. |
| **Steering law** — `T = a + b · (D/W)` | Passing through a narrow channel costs time proportional to length / channel width. | The retired C ring drag was an **absolute** slider sample; the wheel's detent engine (`nt_wheel`) did the seam, quantisation and hysteresis. The user never has to steer a cursor through a narrow visual channel, and there is no invisible tunnel to fall out of. | the wheel facts in `src/nav.ts` and the generated nav records; the retired `radial-scroll-*` gates are history. |
| **Doherty threshold** — ~400 ms | Feedback inside ~400 ms keeps flow; longer feels like a stall. | A detent click and an 8 ms haptic fire on the same sample that moves the selection. The panel's tick is 60 Hz (16.7 ms). The click cadence is a gear policy, not a frame-rate side effect. | the click-cadence gate (`tests/leafos-wheel.test.mjs`); `lk_tick` at 60 Hz. |
| **Miller's 7 ± 2** | Short-term memory holds a small number of chunks; more choices need grouping. | Two visible sectors, one hub label, one bezel tick per item. The ring's count can be 3..16, but a 16-item ring is a different information density and the labels stop fitting (measured in `radial-labels-rotated`). | `the retired C ring item bound/MAX`; the retired `radial-labels-rotated` gate printed label spill. |
| **Jakob's law** | Users spend most of their time on other products; familiar mental models win. | The wheel is a **clickwheel**, not a touchpad. Detents are clicks, tap is activate, back is the 12 o'clock control. The pie reads like a physical wheel because the PCB is a ring — but the PCB does not rotate. | `docs/RADIAL_OS.md` §4; the HOME page's ring layer in `src/pages/home.ts`. |
| **Tesler's law** (conservation of complexity) | Complexity cannot be removed, only moved. | The hard parts — seam unwrap, velocity, hysteresis, phase lock, detent quantisation — live in the firmware/nautilus, not in the visitor's head or in a host-side re-derivation. The dashboard exposes readback, not a second implementation. | `src/nav.ts`; the generated doors in `src/generated/sketch.generated.ts`. |
| **Recognition over recall** | Recognising an option beats remembering a command. | Labels are on the sectors; the hub repeats the focused label; the bezel marks the selected item. The dashboard's inspector shows the same numbers the device owns. | the HOME page's ring layer in `src/pages/home.ts`; `docs/LEAFOS_DASH.md`. |
| **Direct manipulation** | The object under the hand responds as if physical. | The finger's angle is the absolute Slider Position; the selection follows the nearest sector. The PCB's copper lifts under the cursor; the finger turns accent over the traces. | `kin/+page.svelte` `ringAngle`/`driveWheel`; `kin.css`. |
| **Feedback** | Every action has an immediate, perceivable result. | The accent selection, click cadence, 8 ms vibration on touch, the dashboard console line for every host call. | the AS sector ink in `src/pages/home.ts`; `clickSound.ts`; `console.ts`. |
| **Consistency** | The same gesture means the same thing everywhere. | One rotation path (`the retired C rotation verb`), one selection model (`nt_polar_i`), one detent engine (`nt_wheel`). The dashboard's rotate buttons use the same host call as the ring. | `src/nav.ts`; `DashApi.rotate`. |
| **Poka-yoke** | Make the invalid state hard or impossible. | The count clamped to 3..16 in the retired C ring; an unarmed ring drew nothing; a stale document is refused rather than guessed; a theme colour that is not a hex is repaired at the boundary. | the retired C ring's initialiser (history), plus `normaliseDoc`, `normaliseTheme`. |
| **Gestalt: proximity / similarity** | Things that belong together look together. | Bands are radial regions: hub (context), item ring (choices), bezel (position), rim (frame). The selected sector is the only accent fill and the unselected ones are BASE, so the ring is one surface with one highlight; `n` is read from the bezel's tick per item and from the labels, not from alternating hues (owner directive 2026-11-01: a tint is a fourth colour). | the retired C renderer's `band_hub` / `band_item` / `band_bezel`; `sector_ink`. |
| **Power law of practice** | Repeated actions get faster with practice. | A stable three-sector layout and a stable 24-detent grid are learnable. A layout that rotates with the finger is not: the target's screen position changes every drag. | This document; the sector angles are fixed in the AS page declaration (`src/pages/home.ts`). |
| **Serial position** | First/last items are easiest to remember. | Back is the first sector (12 o'clock, always the way out) and play is parked third; BROWSE is second and stable. The grid replaced the crate ring, and the table replaced the count macro — no sector is a hole. | `lk_nav_sector_names` in order; `tests/test_browse.c` `nav-back`. |

## 2. The fixed-sector decision (2026-10-31)

Earlier the HOME ring rotated one sector per detent and parked the selected
sector at the top slot. That is a **carousel**: the label under the finger
moves away, and the same screen position means a different item after every
click. It is a valid physical-wheel metaphor, but it violates the two laws this
product cares about most:

- **Fitts:** the target moves while it is being acquired; distance and width are
  not stable.
- **Power law:** practice cannot build a stable spatial map of a layout that
  re-labels itself.

So the shipped behaviour is (kestrel cut: the ring below is kestrel's
table, not the nautilus grid — the AS nav resolver reads the generated sector
angles derived from `src/pages/home.ts`, and a tap resolves through the same
generated records (`src/generated/nav.generated.ts`):

- **Sectors are fixed in panel space.** The six centres ARE the table's
  (`lk_nav_sector_angles`); nothing in leafos re-derives them.
- **The wheel never moves the selection.** Rotation is the context parameter
  (volume on HOME, the cursor on BROWSE, seek on PLAYING). Tap selects
  absolutely; the accent follows the tap.
- **The model is the table.** Kestrel owns the window (six sectors), the
  links and the stack, and remains the live navigation authority; `nt_polar_i`
  was the retired standalone C renderer's engine (tools, gates). `phi` is gone
  from the shipped path, which belongs to AS World and the wasm bridge.
- **12 o'clock is the back sector**, and the selected item is wherever its
  fixed sector is; the hub names it. There is no requirement that the
  selected sector be at 12 o'clock.

This is the interaction contract the C source and the dashboard both follow.
If a later change wants a carousel back, it is a new named decision, not a
silent re-use of `phi` in the renderer.

## 3. What the wheel is not

- **Not a spinner.** The PCB is static. The ring artwork never rotates.
- **Not an inertial list.** No flick coasting; the detent engine has reversal
  hysteresis, not momentum. `RADIAL_OS.md` §7.
- **Not a nested pie.** Depth is a screen replacement, not rings inside rings.
  Hick's law is the reason.
- **Not a hidden gesture surface.** Tap is the gesture and back is the 12
  o'clock control; both are named in the dashboard. SWIPE is a documented core
  stub, not a feature to discover. LONGPRESS only records a declared ring-sector hold.
- **Not a host-side physics model.** The browser sends an absolute angle and
  reads the grid steps; `nt_wheel` and `nt_polar_i` own the math. A host that
  recomputes a damp or a detent is a second implementation and a defect.

## 4. A checklist for a new interaction

Before a control ships, answer these in the change:

1. **Which law?** Name the law the control serves (Fitts, Hick, steering,
   Doherty, recognition, feedback). If none, it is decoration.
2. **What is the target, and does it move?** State the target's width and screen
   stability. A target that moves while the finger is on it needs a written
   reason.
3. **How many choices at this level?** If more than 3 at HOME, prove the labels
   fit at the smallest supported count and say what was grouped away.
4. **What is the feedback, and when?** Name the visual, the click/haptic and the
   readback. The Doherty threshold is 400 ms.
5. **What is the refusal?** A control with no possible failure is suspicious; a
   control with a failure that is not shown is worse. The dashboard prints the
   device's reason string.
6. **Where is the test?** A C gate, a node test, or a measured transcript. An
   interaction claim without one is a sketch.

## 4b. Refusals are named, drawn, and expire (v0.12.0)

§4.5 asked for it and the core did not do it: every failing verb returned a bare
negative and the panel said nothing. Owner directive: **visibly refused.**

A refusal now has three parts, and all three are required:

1. **A name.** `lk_reason` codes (`LK_REASON_BAD_BLOB`, `_BAD_VERSION`,
   `_BAD_SAVE`, `_OUT_OF_RANGE`, `_EMPTY_CRATE`, `_NO_RING`). `lk_refuse()` is the
   one way to raise one, so no verb can fail silently by accident.
2. **A line.** The hub's second line, replacing the clock while it lives
   (`LK_REASON_TICKS` = 90 ticks = 1.5 s). The hub is the only band allowed two
   lines, and a refusal is more urgent than the time of day. Four words maximum:
   "SAVE UNREADABLE", "OUT OF RANGE", "NO RECORDS", "NOT HERE".
3. **A readback.** `lk_reason_text()` is the ONE source of the words — the panel
   draws them and `lk_wasm_reason_text()` hands the same characters to a host — so
   a console log and the screen cannot disagree.

It **expires on its own**: the countdown is the only thing that clears it, so a
refusal stays readable long enough to read and then leaves without anyone
acknowledging it. A refusal is not modal, does not steal the ring, and never
moves a selection.

Two places had to be fixed to make this true rather than decorative: the wasm
bridge **pre-validated** some arguments and returned -1 without ever calling the
core (so the refusal never existed), and `lk_screen_request`'s invalid-id path was
a silent `return`.

## 4c. The way out is stated, then removed (v0.12.0; back control v0.13.0)

A circle has no back affordance, so back is a control fixed at 12 o'clock
(clock-frame BAM16 angle 0) on every non-HOME screen. Nothing on the panel said
so before v0.13.0, which was a recognition-over-recall failure (§1), not a
discoverability nit. Long-press no longer navigates (2026-11-06).

The hint is a **teaching** hint, not furniture (the back it names is sector 0, LK_NAV_LINK_POP — the bar and the hint did not move, only what they mean did):

- it arms on **arrival** at any screen that is not HOME (`lk_screen_request`) —
  the only place that knows an arrival happened, so it cannot drift from the
  navigation that makes it true;
- it holds the hub's second line for `LK_HINT_TICKS` (120 ticks = 2 s) and then
  expires, because the clock is supposed to be always available (C1) and a
  permanent hint would have displaced it;
- it reappears on every arrival, which is exactly when it is useful.
- since v0.13.0 the line reads `BACK HIGH` (not `HOLD BACK`): long-press no
  longer navigates, and the bar it names is the 13x3 SELECTION mark on the top
  bezel — the visible half of `lk_screen_back`, which pops exactly ONE screen
  off the kestrel stack (PLAYING reached from BROWSE returns to BROWSE).

PLAYING's ring is the same recognition argument in input form: six sectors
around the 88 px cover, with 12 o'clock always BACK, and no verb hidden in a
radius band. NEXT, FF, SELECT, REWIND and PREV are `@action` targets on those
sectors, using HOME's declared-target pattern; like remains a direct host
action. Inside the medallion there is no action on any page
(`lk_pointer_tap`/`lk_pointer_hold`).
BROWSE's grid is the same argument as a surface: the tiles ARE the options,
the cursor IS the selection, and an empty cell is an honest hole.

**The hub has ONE spare line and three claimants.** The order is by urgency:

| priority | line | why |
|---|---|---|
| 1 | a **refusal** (§4b) | the one thing that must not be missed |
| 2 | the **back hint** (`BACK HIGH`) | teaches the 12 o'clock control for 2 s after arrival |
| 3 | the **clock** | the default |

Only one is drawn. Stacking two 9 px lines inside a 92 px disc is not a layout.

## 5. Pointers

- Shape and bands: `docs/RADIAL_OS.md`.
- Detents, seam, velocity: `nautilus/docs/NT_SCROLL.md`, the retired C wheel TU.
- Pie render: `src/pages/home.ts`, `src/layers.ts`.
- Host contract: `docs/LEAFOS_DASH.md`; the website host is a consumer of the pin.
- The dashboard's readback: the inspector and `leafos.spark` in the /kin
  dashboard.

## 6. Where the layout laws land (UI framework)

The fixed-sector decision in §2 is enforced structurally by the UI framework
(`docs/UI_FRAMEWORK.md`): `Ring` lays sectors out on fixed declared angles by
default (carousel is an explicit `ENV_RING_STYLE` opt-in), `PolarGrid` places
cells on ring/angle regions, and hit testing answers from the same
`PolarRegion` that paint projects. A gesture therefore resolves on the surface
the user sees; a control cannot silently move its target while it is acquired.
`AlongArc` refuses a label wider than its chord (`LAYOUT_ARC_TOO_WIDE`) instead
of spilling across a neighbour. The polar-native coordinate system is defined
in §10 of `KIN-AGENTS/docs/LEAFOS_UI_FRAMEWORK.md`; the component/layout
contract lives in `docs/UI_FRAMEWORK.md`.
