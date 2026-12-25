# STATE — the leafOS machines, and how they meet

leafOS runs the machines below. The shape is KIN Connect's `STATE.md`: every
machine answers **owns / does not own / states / legal transitions**, then
"The edge table" states who writes, who reads and what invariant holds across
every boundary, and "The defect register" lists what is still wrong or
ambiguous with its visible consequence.

Shape A (owner decision 2026-12-22, `KIN-AGENTS/docs/LEAFOS_STATE_AUDIT.md`
§9): **leafOS owns the transport and queue LOGIC** as pure AssemblyScript
machines; the **host owns the audible player, decoding and audio facts**; the
wire carries the state in the extended `state_host` record (ids 70..84) and
`state_core`'s media fields stay frozen for the pinned core and are no longer
the page read path. The pages read the state_host model through `World`
getters (`src/world.ts`); the machines publish through `worldAuthored`
(`src/world_author.ts`). No new wire opcode and no new wasm rebuild landed.

## The machines at a glance

| # | Machine | Home | Owns |
|---|---|---|---|
| M1 | Presentation | `src/runtime.ts` | tick acceptance, 30 Hz present, frame close |
| M2 | Router | `src/runtime.ts` | active page, route from `screen` |
| M3 | Nav resolver | `src/nav.ts` | `nav_seq` dedupe, hit→target/action |
| M4 | Nav stack | `src/nav.ts` | depth-8 screen history |
| M5 | Layers / gates | `src/layers.ts` | five z slots, gate visibility, crossfade scope |
| M6 | Transition sweep | core fields + `src/layers.ts` | from/to/progress readback, alpha |
| M7 | Motion | core + `src/motion.ts` + `docs/API.md` | two slots + transition pseudo-slot |
| M8 | Cursor reset | core + `src/sound/playing-view.ts` + `src/runtime.ts` | generation+target pair, latch |
| M9 | **Transport** | `src/sound/transport.ts` | status, pair, position, duration, named refusal |
| M10 | **Queue** | `src/sound/queue.ts` | entries, cursor, repeat, context |
| M11 | **Playback view** | `src/sound/playing-view.ts` | view mode, scrub window, progress latch |
| M12 | User library | core user image (`LU01`) + pages | liked bitset, playlists, history, record ordinal |
| M13 | Settings | core registry + `src/pages/settings.ts` | typed rows, crossfade, ping-pong intent |
| M14 | World store | `src/world_author.ts` | the one typed store, defaults, TLV+CRC encode |
| M15 | StreetPass avatar & charts | `src/streetpass/store.ts`, `avatar.ts`, `charts.ts`, `src/pages/home.ts`, `src/pages/history.ts` | AS-only consent-gated avatar facts, bounded encounter summary, derived chart rows |

---

## M1. Presentation — `src/runtime.ts`

**Owns.** Tick acceptance (a non-negative, even, not-repeated logical tick),
one 30 Hz presentation per accepted tick, the single flush at the end of the
frame, and the `presented` counter.

**Does not own.** Time (the tick index is the only time), page content, any
state fact, or the host's real-time schedule.

**States.** `idle` (no accepted tick yet), `presented` (the last tick was
accepted). Refused ticks are `-5` with no state change.

**Legal transitions.** accept a fresh even tick → draw and flush; odd tick,
negative tick, repeated tick or `drawPage`/`draw` → refused no-op. The page
selector runs once per accepted tick only.

## M2. Router — `src/runtime.ts`

**Owns.** The active page id (`active`), route selection from `world.screen`
(0..5) and the one navigation decision per `nav_seq`.

**Does not own.** The nav stack membership, selection encoding, screen
geometry, the shell's requested screen (the host calls the request door).

**States.** Page id `0..5`; an out-of-range screen maps to page 0 (HOME).

**Legal transitions.** route follows `world.screen` only; a nav decision with
`target >= 0` calls the screen request door once and pushes/pops the AS stack
in the same step; an `@action`, self-link or refused push leaves the stack
alone. A repeated `nav_seq` dispatches nothing.

## M3. Nav resolver — `src/nav.ts`

**Owns.** The one remembered `nav_seq` (`lastSeq`), the zone classification
from the core's radius and the generated medallion boundary, and the consumed
hit's sector/action/target decision.

**Does not own.** The detent model (`nautilus`), ring geometry (`gyrfalcon`),
the screen request door, or the core's input queue.

**States.** `idle` (no new seq), `seen` (one decision consumed for `nav_seq`).

**Legal transitions.** a new `nav_seq` with a valid hit and no wheel step →
seen, one decision; a wheel step consumes the seq as a scroll and produces no
hit; missing nav fields or an out-of-range screen/sector → no decision; a
repeated seq → no-op.

## M4. Nav stack — `src/nav.ts`

**Owns.** The AS-owned depth-8 history (`ids`, `depth`, `current`).

**Does not own.** The core's own stack (untouched on the guest path), or a
page's internal state.

**States.** `depth 1..8`; root is the single initial entry.

**Legal transitions.** `push` if `depth < 8` else `NAV_REFUSED` (-1); `pop` if
`depth > 1` else `NAV_REFUSED`; `reset(root)` sets depth 1. A refused push/pop
never adds a second navigation in the same `nav_seq`.

## M5. Layers / gates — `src/layers.ts`

**Owns.** The five fixed z slots (`background`, `page`, `ring`, `text`,
`indicator`), the shell gate bytes that hide a layer, and the one z-ordered
presentation walk.

**Does not own.** The page's content, the core state, the gate byte values
(the shell owns `layers`), or the transition alpha.

**States.** Per layer visible/hidden; crossfade scope off/on.

**Legal transitions.** a hidden layer emits no provider ops for that layer;
the outer crossfade scope opens only when the transition readback yields a
valid alpha and outlives hidden layers; an out-of-range layer slot is hidden.

## M6. Transition sweep — core fields + `src/layers.ts`

**Owns.** The `from`/`to`/`progress` readback interpretation and the 8-bit pen
alpha computation.

**Does not own.** The core transition state machine, the page content, or the
transition duration.

**States.** `inactive` (`active != 1`), fading-out (`prog < half`), fading-in
(`prog >= half`).

**Legal transitions.** a valid active sweep with distinct in-range pages and a
progress in `0..Q16_ONE` computes alpha; any invalid tuple yields `NO_SCOPE`
and never a fake alpha. Only the transition fields open a scope.

## M7. Motion — core + `src/motion.ts` + `docs/API.md`

**Owns.** Two core slots and the transition pseudo-slot; the AS tween helpers
sample the core's easing door; the core updates the sampler once per tick.

**Does not own.** Page values (a page chooses targets), the clock (injected
ticks), or the reset jump (M8).

**States.** Per slot: `idle`, `curve`, `spring`. A retarget keeps the current
value (and spring velocity).

**Legal transitions.** `to`/`spring`/`cancel` commands answer 0 on acceptance
and -1 on refusal (bad slot/arguments); an illegal command is a no-op. A
retarget keeps value continuity; a reset jump is the exception owned by M8.

## M8. Cursor reset — core + `src/sound/playing-view.ts` + `src/runtime.ts`

**Owns.** The core's generation+target pair (motion_state ids 48/49) and the
AS observatory (`CursorPresentation`) that latches a generation change until
the indicator consumes it. `PlayingViewState.frame()` consumes the pending
generation before the stale slot, the pause gate or an UNKNOWN time can decide
the frame.

**Does not own.** The sampled audio position (host fact), the tween sampler
(M7), or the core's trigger rules (accepted NEXT/PREV/seek).

**States.** `generation n` + `pending` (latched, unconsumed) or consumed.

**Legal transitions.** an accepted jump increments the generation and writes
slot 0 to the target instantly; a refused command, out-of-range seek,
unknown-duration seek or no-delta seek advances nothing; a non-zero generation
on first observation is an event; a hidden layer or crossfade cannot swallow
the pending event because runtime observes it on every presentation. The reset
frame outranks pause/UNKNOWN; the generation+target pair is always published
together.

## M9. Transport — `src/sound/transport.ts`

**Owns.** The logical transport: status (six states), the canonical
`(release_id, track_no)` pair, integer position/duration in ms, the named
`media_refusal` code, and the play/pause/stop/tick/seek/report rules. It
publishes status, pair and refusal (state_host ids 70,71,72,79) through the
authored store and consumes host facts (position/duration/ended/error/audio
asset/codec).

**Does not own.** The audible output, decoding, bytes, the audio facts
(host-fact ids 73,74,80..84 belong to the host player), the queue order (M10)
or the view mode (M11). It never reads a clock: every tick/delta is injected.

**States.** `idle` (0), `loading` (1), `playing` (2), `paused` (3), `ended`
(4), `unavailable` (5). Invariants: `idle` implies no pair, position 0 and
unknown duration; `ended` implies a known duration and `position == duration`;
`0 <= position <= duration` when duration is known; duration `-1` is genuinely
unknown and is never coerced to 0; `unavailable` has position 0, unknown
duration and a non-zero refusal.

**Legal transitions.**

| from | `play` | `pause` | `stop` | `tick(delta)` | `seek(pos)` |
|---|---|---|---|---|---|
| `idle` | — | — | — | — | — |
| `loading` | `playing` | — | `idle` | — | `paused` at pos, `ended` at duration |
| `playing` | — | `paused` | `idle` | advance, `ended` at duration | move, `ended` at duration |
| `paused` | `playing` | — | `idle` | — | move, `ended` at duration |
| `ended` | `playing` at 0 | — | `idle` | — | move, `paused` below duration |
| `unavailable` | — | — | `idle` | — | — |

`—` is a **no-op**: the input state is returned unchanged and is not an
error. A non-local source enters `unavailable` with `NO_AUTHORITY` (the
`PLAYBACK_NO_LOCAL_FILE` equivalent on the wire enum); `NO_DESCRIPTOR`,
`UNPROVISIONED_AUDIO` and `UNSUPPORTED_FORMAT` enter `unavailable` with their
named code; `reportDuration` refuses 0/negative-other-than-unknown with
`BAD_ARGUMENT`; an UNKNOWN position/ended-without-duration answers
`UNKNOWN_TIME`, never 0. Seek from `loading` lands `paused`; leaving `ended`
for an earlier position is `paused`, never `playing`.

**Named refusals (wire `media_refusal`, state_host id 79).**

| code | name | raised when |
|---|---|---|
| 0 | none | accepted / legal no-op |
| 1 | `NO_AUTHORITY` | non-local source; host control door has no authority |
| 2 | `UNKNOWN_TIME` | UNKNOWN position fact; ended claim without a measured duration; retracting a duration from `ended` |
| 3 | `NO_DESCRIPTOR` | audio asset `-1` (no descriptor) |
| 4 | `UNPROVISIONED_AUDIO` | audio asset `0` (descriptor present, bytes not provisioned) |
| 5 | `QUEUE_END` | repeat off at a context edge (M10) |
| 6 | `NO_QUEUE` | stepping an empty queue (M10) |
| 7 | `UNSUPPORTED_FORMAT` | codec outside the wire enum, or host error report |
| 8 | `BAD_ARGUMENT` | bad pair, zero/negative duration, negative delta/position, out-of-range cursor/repeat/context, full queue |

## M10. Queue — `src/sound/queue.ts`

**Owns.** Up to 64 canonical `(release_id, track_no)` entries, the cursor
(wire `queue_index`, `0xFFFF` = no cursor), `repeat` off/all/one and the launch
context kind (`none|release|playlist|queue|history|single`). Publishes
`queue_index` (75), `queue_count` (76), `queue_repeat` (77), `queue_context`
(78) and the current pair through the authored store.

**Does not own.** Transport status (M9), library rows, the audible move (the
host executes it), or shuffle (not modelled; no shuffle claim is made).

**States.** The tuple `(entries, cursor, repeat, context)`; every entry is a
valid non-zero pair; `cursor` is `-1` (none) or `0 <= cursor < count`. Refusal
0 on success, or a named code below.

**Legal transitions.**

- `loadContext(entries, context, startPair?)`: staged with `loadBegin`/
  `loadAppend`, then committed in one atomic call. A staging refusal
  (`BAD_ARGUMENT` on bad pair/duplicate/over-64) leaves the previous queue
  untouched — never a truncated prefix. `startPair` puts the cursor on the
  pressed pair or the first entry; an empty context has no cursor.
- `next`/`prev`: step inside the context; `repeat one` does not move; `repeat
  off` edge does not move and answers `QUEUE_END`; `repeat all` wraps when the
  context holds more than one entry (a single-entry repeat-all is a stop); an
  empty queue does not move and answers `NO_QUEUE`.
- `setRepeat(mode)`: 0/1/2 accepted; anything else `BAD_ARGUMENT`, no change.
- `moveCursor(index)`: 0..count-1 only, else `BAD_ARGUMENT`.
- `append`: refuses full/duplicate/bad pair, makes the context `queue` and
  keeps the current entry under the cursor.
- `remove`: keeps the cursor on the current pair where it remains, parks on
  the nearest entry when the current one is removed, keeps the context kind.
- `move(from, to)`: reorders entries and keeps the current pair under the
  cursor.
- `clear`: drops entries, cursor and context; keeps the repeat mode.

Capacity 64 is the hard bound: a 65th entry refuses and the old queue stands.
No shuffle rules exist unless a future change adds a documented seed; none is
claimed here.

## M11. Playback view — `src/sound/playing-view.ts`

**Owns.** The PLAYING mode, the 60-tick scrub window, the progress latch
(`lastSample`, `lastTargetQ16`), the one 60-tick LINEAR tween decision, and the
cursor-reset generation consumption (M8). It consumes the host-projected
seconds sample; it does not read a clock or the core media fields.

**Does not own.** Transport status/position/duration (M9), the audio sample
position (host fact via Albatross), the motion sampler (M7), the ring geometry
or page paint (`src/pages/playing.ts`).

**States.** `rest` (cover), `scrubbing` (CD plate, 60-tick window), `paused`,
`ended`, `unknown`. `modeFor(status, timeKnown)`: unavailable or unknown time
→ `unknown`; ended → `ended`; paused → `paused`; else `rest`.

**Legal transitions.** `armScrub` sets `scrubbing` and 60 ticks (re-arming
refreshes); `tickScrub` decrements and at 0 expires to the transport/time mode.
Each `frame`:

| frame condition | latch / command |
|---|---|
| pending cursor-reset generation | latch `resetTargetQ16` and the sample together; draw the target; NO tween, NO cancel (outranks pause/UNKNOWN) |
| unchanged ordinary sample | draw the held/live value; no tween |
| changed ordinary sample | draw first, then request ONE 60-tick LINEAR tween; latch updates only when the core accepts `motionTo` |
| paused or UNKNOWN time | stopProgress: request `motionCancel` once when a tween was commissioned; latch clears only when the core accepts |
| hidden layer / crossfade | runtime still observes the generation; the pending notice is consumed once when the indicator actually paints |

## M12. User library — core user image (`LU01`) + pages

**Owns.** The `LU01` user image: the LIKED bitset over record ordinals, eight
playlists, sixty-four history sessions, the current-record binding, and the
session boundary rules driven by host time facts.

**Does not own.** Catalogue rows and cover/audio bytes (pin/host), browser
preferences, or the transport (M9). A record ordinal is bound from the host's
named record, never guessed from the page cursor.

**States.** Image absent/loaded/refused; per-record liked bit; playlist and
history row lists.

**Legal transitions.** bind/unbind the named record; like toggle bounded to
256 records; playlist load through the weaver rules; a refused load
(`LENGTH`/`CRC`/`ARG`) writes nothing; a refused bind writes no bit.

## M13. Settings — core registry + `src/pages/settings.ts`

**Owns.** The typed setting rows (crossfade key 0), the ±5 step with clamp
0..100 (`CROSSFADE_STEP` exported by the sound model), and the ping-pong
intent: status first, then start with `fade_ms = value * 100` or stop.

**Does not own.** Host preferences (a different noun), the registry storage
(core owns the row readback/set door), the transport status, or the audio
engine.

**States.** Per-row value 0..100; ping-pong inactive (`-1`) or active (0/1
track) as reported by the host status door; the indicator reads state_host
`media_status` and `media_pos_ms`, not the frozen `state_core` media fields.

**Legal transitions.** a set step clamps; ping-pong reads status first and a
`NO_AUTHORITY` refusal writes nothing; a failed start never issues a stop.

## M14. World store — `src/world_author.ts`

**Owns.** The one typed store (`AuthoredWorld`), every documented default, the
single `adoptLanes` fill point, `reset()`, `recordGift`, `authoredSet/Get`, the
TLV+CRC encode of the authored record, and `syncSoundFacts` (copies the sound
machines' leafOS-authored fields into the store before encode). The authored
record carries the 23 `state_core` fields AND the eight leafOS-authored
`state_host` fields (ids 70,71,72,75,76,77,78,79); the host-fact ids
(73,74,80..84) are **read-only** in leafOS and are never encoded.

**Does not own.** Values' meaning (each machine above owns its nouns), host
bytes, clock or arena. `World` (`src/world.ts`) is the typed view over this one
store; host-fact getters read the state_host lane with the documented defaults
(pos 0, dur -1, asset -1, codec/bits/channels/rate 0) when the lane or field is
absent.

**States.** Present/absent lane; per-field value; encoded record + trailing
CRC-32.

**Legal transitions.** `adoptLanes` fills from the generated lanes; an absent
core lane calls `reset()` so no last tick's fact survives; `encode` refuses a
short buffer (-1) and writes the CRC over exactly the record bytes; a host-fact
id passed to `authoredSet` is ignored.

---

## M15. StreetPass avatar & charts — `src/streetpass/`

**Owns.** One local owner's AS-only profile facts (`consent`, three top genres,
region, birthday) and a bounded, deduplicated receiver-side encounter SUMMARY
(8 peers keyed by `(pubkey_hash, avatar_digest, transport)`, six histogram
buckets, last-seen ticks, partial flag). Derives the consent-gated HOME avatar
readout from the zero-copy `state_host.label` bytes (`world.bytes` /
`world.labelAt` / `world.labelLen`) and the confirmed state_host media
model, and six HISTORY `ArcList` chart rows (now-playing authority, three
consent-gated genre ranks, encounter histogram peak, last-seen) from confirmed
host facts + that summary. `@gift` on HOME records the AS-only encounter INTENT
and answers the named `PAWR_TRANSPORT_UNSUPPORTED` refusal.

**Does not own.** Any wire opcode, `ops.json` field, generated `state_host` id,
state lane TLV field, nav table, second listening history store, or PaWr RF
claim. The installed Apollo510L BTDM controller has no PaWr: a real exchange
needs a vendor-signed BLE 5.4 controller and owner flash/HIL/RF.

**States.** Consent bits (birthday and region default OFF); encounter authority
`NO_AUTHORITY` (1), `PARTIAL_PROFILE` (6) for legacy adv-lite chunk 0, or
`NONE` (0). Dedupe keeps latest `seen_at_ticks` and highest-consent version;
replay is `REPLAY_REJECTED` (7), a ninth peer `STORE_FULL` (5).

**Legal transitions.** `setAvatar` refuses an out-of-range mask or clears
region/birthday consent when their values are absent; `recordEncounter`
refuses invalid transport/consent/genre, dedupes known tuples and updates the
histogram only on acceptance; `encounterIntent` names the transport refusal
without incrementing `encounterCount`. All named refusals are surfaced in the
HOME/HISTORY text layer (`NO_AUTHORITY`, `PARTIAL_PROFILE`,
`PAWR_TRANSPORT_UNSUPPORTED` via host observability probes).

## The edge table — how they meet

`→` reads "is read by". Each row is one line: writer, reader, invariant across
the boundary.

| # | Edge | Writer | Reader | Invariant across the boundary |
|---|---|---|---|---|
| E1 | `state_core` → `AuthoredWorld` | core tick | `world.ts` adopt | absent core lane → documented defaults, never last tick |
| E2 | `state_host` → `AuthoredWorld` / `World` | host append (shell mirror + host facts) | `world.ts` getters | shell lane cannot overwrite core/motion; host-fact absent → defaults (dur -1, asset -1) |
| E3 | `state_host` → `World` leafOS-authored fields | shell mirrors `worldAuthored` verbatim | pages via `World` getters | shell never decides them; one writer per field |
| E4 | Albatross `durationSeconds`/`positionSeconds` → transport facts | `src/albatross.ts` adapter | `src/sound/transport.ts` | UNKNOWN (`-1`) stays unknown/refused; never 0; only measured seconds feed ms facts |
| E5 | Albatross/Device control answers → transport status | `albatross.ts`/`device.ts` adapters | transport machine | `playing` is claimed only from `playing`; `NO_AUTHORITY` changes no bit |
| E6 | transport status/refusal → `state_host` ids 70,71,72,79 | transport machine via `syncSoundFacts` → authored record | shell mirror, pages, host consumers | status is one of 6; refusal is one of 0..8; ended implies pos==dur |
| E7 | host facts pos/dur/asset/codec → transport machine | host player / Albatross doors | transport machine | `0 <= pos <= dur` when known; duration never guessed; asset `-1`/`0` named |
| E8 | host-fact ids 73,74,80..84 → `World` getters | host player (state_host lane) | settings indicator / future pages | read-only in leafOS; absent uses documented defaults; never encoded in `worldAuthored` |
| E9 | queue machine → `state_host` ids 75..78 | queue machine via `syncSoundFacts` | shell mirror, pages | `queue_index < queue_count` when count > 0; cursor `0xFFFF` iff none |
| E10 | transport pair ↔ queue current pair | queue machine / transport machine | `syncSoundFacts` | when the queue has a cursor, media pair equals the queue's current pair; else transport pair |
| E11 | queue cursor → transport load | host fact / next-prev adapter | transport machine | `next`/`prev` inside context; cursor never points outside; no wander outside context |
| E12 | playing-view reset consumption → tween | runtime observe + view frame | page's `motionTo` | generation+target consumed once; reset frame snapshots both, no tween |
| E13 | progress sample → one tween | Albatross projection | playing-view machine | changed sample commissions one 60-tick LINEAR tween; unchanged sample none |
| E14 | pause/UNKNOWN → stopProgress | transport status / host time facts | playing-view machine | latch clears only when the core accepted `motionCancel` |
| E15 | cursor jump → motion lane | core | runtime / playing-view | pair published together; hidden layer/crossfade cannot swallow it |
| E16 | transition readback → layer scope | core transition fields | `src/layers.ts` | invalid tuple → `NO_SCOPE`, never fake alpha |
| E17 | nav decision → screen request | `src/nav.ts` / router | core request door | one request per `nav_seq`; push/pop never double-navigates |
| E18 | selection → per-screen projection | current screen | pages | encoding valid for the active screen; never shared across screens |
| E19 | layer gate byte → provider ops | shell `layers` word | `src/layers.ts` | hidden layer emits no provider ops; wrapper scope still balances |
| E20 | ping-pong status → SETTINGS action | host bridge | `src/pages/settings.ts` | status read first; `NO_AUTHORITY` writes nothing; fade = value * 100 |
| E21 | settings step → registry value | SETTINGS ring pair | core registry | clamp 0..100 in the core; saved byte is a copy-out |
| E22 | record ordinal → LIKED bit | host named record | core user image | unnamed/out-of-range record refuses; no guessed ordinal |
| E23 | nav hit → sector action | core nav record | page ring dispatch | one hit per `nav_seq`; hold/medallion/self-link navigates nowhere |
| E24 | authored store → `worldAuthored` | `world_author.ts` encode | host shell | TLV+CRC matches the pinned ids/widths; host-fact ids absent; short buffer refuses |
| E25 | authored encode → sound publish | `syncSoundFacts` then `encode` in `src/entry.ts` | shell mirror | published fields are the machines' current facts, not a stale lane copy |
| E26 | `state_host.label` + confirmed media facts → Avatar readout | host lane | `src/streetpass/avatar.ts` → `src/pages/home.ts` | zero-copy label span, every poster field gated by its consent bit, birthday/region default OFF |
| E27 | AS-only encounter summary → Charts | host AS-only guest exports | `src/streetpass/charts.ts` → `src/pages/history.ts` | six derived rows, never a second history store; `NO_AUTHORITY` / `PARTIAL_PROFILE` named when encounter authority is missing or partial |

## The defect register

Numbered, with the visible consequence and current status.

1. **Legacy `state_core` media fields still exist for the pinned core.**
   `playing`, `media_pos`, `media_dur`, `seek`, `scrub`, `volume`,
   `queue_index`, `queue_count`, `repeat` remain in the generated reader and the
   frozen artefact. *Status:* **FIXED for the read path** — no page reads them;
   they stay for the pinned core's compatibility and the shared queue/repeat
   value lives in `state_host` ids 75..78. *Consequence:* a host that still
   reads only `state_core` sees the old bit; it must read `state_host` 70..84.
2. **The shell mirror is an adapter contract, not part of this repo.**
   `state_host` ids 70..72,75..79 are leafOS-authored and must be mirrored
   verbatim by the shell; a shell that drops them leaves `World` on the
   documented defaults. *Status:* **OPEN** for branchOS/WEBSITE consumers (their
   lane updates are a separate step per the audit's sequence). *Consequence:*
   the guest still computes and publishes correctly; a consumer reading the
   lane sees idle/none until it mirrors.
3. **Scrub arming has no shipped gesture yet.** The view machine implements
   `armScrub`/`tickScrub` with the 60-tick window, but no ring sector or drag
   binding calls `armScrub` in `src/pages/playing.ts`. *Status:* **OPEN**
   (component/gesture refactor, audit §9.3). *Consequence:* `scrubbing` is
   reachable by a caller/test but not by a current tap.
4. **No shuffle in the queue machine.** Entries are canonical pairs and the
   order is the entry order; shuffle/seed is deliberately not modelled.
   *Status:* **OPEN by decision** — no shuffle claim is made on the wire or in
   the pages. *Consequence:* `repeat all` wraps the context in entry order;
   nothing pretends a shuffled order exists.
5. **The host still owns the audible move and the audio facts.** leafOS
   publishes intents and owns status/queue; `albatross`/host executes them.
   *Status:* **BY DESIGN (Shape A)** — `src/device.ts` and `src/albatross.ts`
   are thin adapters feeding facts and emitting the existing host doors.
   *Consequence:* a host with no authority answers `NO_AUTHORITY` and the
   machine records the refusal, never a guessed playing bit.
6. **`queue_index` is `0xFFFF` for "none".** A consumer that treats the field
   as a signed i16 sees `-1`; the wire type is u16 and the documented sentinel is
   `0xFFFF`. *Status:* **FIXED by documentation and getter** — `World.queueIndex`
   exposes the u16 contract; `queue_index < queue_count` only when count > 0.
7. **`UNKNOWN_TIME` has two honest triggers.** A `reportPosition(-1)` fact and
   an `ended` claim with unknown duration both answer `UNKNOWN_TIME` (code 2);
   they never write 0. *Status:* **FIXED** — tested in
   `tests/leafos-state-model.test.mjs`. *Consequence:* a page can show the named
   refusal instead of a fabricated `0:00`.
8. **The pinned core's `media_pos`/`media_dur` remain seconds; the new model is
   milliseconds.** The host-fact ids 73/74 are ms; `state_core` stays seconds.
   *Status:* **DOCUMENTED** — `src/albatross.ts` converts projected whole
   seconds to ms only for the transport machine's facts; no page reads the
   `state_core` pair. *Consequence:* a mixed-unit consumer must use the
   state_host lane for ms.
9. **Component contract and layout framework are still ahead (audit §6.4,
   §9.3).** Geometry still lives in page declarations; states are still
   implicit in drawing code. *Status:* **FIXED** — the polar-first UI
   framework (docs/UI_FRAMEWORK.md) gives one Environment defaults home,
   PolarRegion layout/hit geometry, and `src/ui/components/` components; pages
   build static view specs at init and keep `RING`/`ROWS` as their
   declarations. *Consequence:* new pages compose components/environment
   defaults instead of duplicating layout literals.
11. **No PaWr transport in Phase 1.** The installed BTDM v1.4.0 has no PaWr
    support. *Status:* **OPEN** — the AS-only codec/store/UI exist with the
    named `PAWR_TRANSPORT_UNSUPPORTED` refusal; real on-device exchange needs
    a vendor-signed BLE 5.4 controller plus owner flash/HIL/RF. *Consequence:*
    a `@gift` tap emits an intent only and never claims a reception.
10. **No host buffer-health/underrun state.** The transport six states
    describe what may be claimed, not the audio pipeline (loading, refill,
    DMA). *Status:* **OPEN** — audit §6.5 item 3; a future `buffering`/
    `underrun` fact would need its own documented state. *Consequence:* an
    audible glitch is not visible as a named state yet.
