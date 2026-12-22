# Albatross → leafOS binding boundary

Albatross is noctilio's pure transport: six states, a canonical
`(release_id, track_no)` key and signed milliseconds whose `-1` means UNKNOWN.
Under the Shape A decision (`docs/STATE.md`), **leafOS owns the transport and
queue logic** in `src/sound/transport.ts` and `src/sound/queue.ts`; the host
albatross door is the **sink / fact source**: the audible player, decoding and
the audio facts, not the owner of the leafOS machine. The host builds one
snapshot of the authority's own facts and answers the AS binding in
`src/albatross.ts`, which feeds those facts into the leafOS machine and emits
the host intents. The former C proof was retired with the core;
`tests/fixtures/albatross_binding.c` is only the native snapshot adapter that
the AS proofs replay into, not the owner of conversion or projection.

## One owned conversion, one projection, named refusals

`src/albatross.ts` owns the whole boundary:

- `durationSeconds()` / `positionSeconds()` are the ONLY signed-ms ↔ whole-second
  conversion. A negative or overflowing value stays `-1`; no host converts a
  second time. The snapshot adapter carries the authority's own facts, so a
  `-1` duration survives as UNKNOWN and an UNKNOWN position is refused, never
  printed as `0:00`. The BROWSER host is a caller too: it obtains the conversion
  through the additive i32 door `lk_wasm_alb_ms_to_s` (a pure forward in the
  published core) before calling `lk_wasm_media_set`, so no JS divides
  milliseconds by 1000. That door is not a guest import: it does not change
  the sketch door table or the handshake.
- `Albatross.load()` checks the canonical pair (`release_id` and `track_no`,
  and no other identity) and calls `lk_media_set` once with
  `(duration_s, position_s)`. It installs no key and mounts no pack.
- `toggle()` is the one toggle projection: a PLAYING/PAUSED answer flips the
  playing bit only when the core's bit differs; IDLE and UNAVAILABLE return
  `NO_AUTHORITY` and write no bit. Its answer is also fed to the leafOS
  transport machine as the host-playing fact (`reportHostPlaying`), where a
  negative answer is the named `NO_AUTHORITY` refusal and writes no fact.
- `durationSeconds()` / `positionSeconds()` answers are the host's audible-time
  facts: a measured whole-second answer is scaled by exactly 1000 into the
  transport machine's integer ms facts; `-1` is passed through as UNKNOWN and
  is never rounded to 0.
- The named refusals are an unresolved pair, `NO_AUTHORITY`, an unknown time
  and an argument refusal; the binding gives each a printable name.
  `tests/leafos-albatross-as.test.mjs` drives every one through the AS caller,
  including the unknown-time vectors and a refusal that leaves media bytes and
  the playing bit untouched.

The identity rule has no exception here: the snapshot carries only
`(release_id, track_no)`, externally `kin-track:<release_id>:<track_no>` — and
that spelling is valid ONLY inside ONE pinned catalog/bundle. Across
independently curated bundles the identity is
`(catalog/bundle pin, release_id, track_no)`; a bare pair is not a global id.
No random or independent UUID is an authority. If an opaque string is needed
outside a pinned bundle it MUST be a deterministic projection of namespace plus
pair and documented as a projection, never a second identity; this seam mints
no such string. The host that supplies the snapshot is bound to one pinned
bundle (a host precondition, not a field added here); a pair it cannot resolve
there is `an unresolved pair`. MBID and Discogs ids are external facts and
hashes are content addresses — none is an identity at this seam.

## Door counts, by commit (source is not pin)

Four different counts are in circulation; each belongs to a different tree or
release, so never substitute one for another:

- **82 `leafos` doors** is the SOURCE host table asserted by
  `AP510DL_TEMPLATE/tests/test_creative_guest.c`, introduced at template commit
  `4d006f5` (`template: migrate pins to KDP v5 ...`). It is the full door
  surface a native host can register, not what a guest imports.
- **34 imports (31 `leafos` + 3 `albatross`)** is the PUBLISHED guest at
  `v0.39.0` — count them in `dist/leafos-creative.pin.json`. PLAYING's control
  ring binds the two queue-step doors in addition to the v8 transform,
  text-align and Albatross doors. This is the number a consumer pins; the
  source guest can be ahead of or behind it.
- **40 imports (34 `leafos` + 6 `albatross`)** is the current source guest:
  the 34 core/host doors include SETTINGS' two generic setting doors and the
  one authored-world publish, and the
  six `albatross` doors are the three PLAYING projection doors plus the three
  SETTINGS ping-pong doors below. Five of them (the two setting doors and the
  three ping-pong doors) are pending the next release rebuild; no published pin
  carries them. The intermediate **32 imports (29 `leafos` + 3 `albatross`)**
  belonged to the source guest after the two queue-step doors landed and before
  the further doors that reached `v0.39.0`; it is not what any pin says.
- **26 imports (23 `leafos` + 3 `albatross`)** belongs to the earlier guest
  built at leafos commit `2b46d7d` (`leafos: bind Albatross to the shipped
  PLAYING ring`). It is the count still named in `CHANGELOG.md` and in the
  older pin's change register, not the current one.

The `albatross` doors stay in their own import module, outside the handshake
surface: a host that has not bound an authority cannot answer them with a real
time. `/kin` answers them through the same product binding at
`WEBSITE/apps/store/src/lib/leafos/creativeBridge.ts`, and the device answers
them at `AP510DL_TEMPLATE/src/creative_guest.c`; both return NO_AUTHORITY only
when no authority is bound. Adding a guest import here never grows the
`leafos` door table, the generated façade or the 524374 core ABI handshake.

## AS-facing entry points

`src/albatross.ts` is the thin caller surface over that projection. A test
sketch calls `Albatross.load(release_id, track_no, duration_ms, position_ms)`
to install a loaded canonical key with the authority's signed milliseconds,
reads `durationSeconds()` / `positionSeconds()` from the media door, asks
`currentAudio()` / `recordOrdinal()` for the pack-backed readbacks, calls
`saveResume()` for the user-image round trip, and asks `toggle()` for the one
play/pause flip. `UNKNOWN_MS` is the authority's `-1`, passed through
untouched; `NO_AUTHORITY` (-1) is the control door's named refusal, distinct
from its `0` (paused) and `1` (playing) results. Only the first four doors are
fixture-only; the two time reads, the control door and the three ping-pong
doors are bound in the shipped guests. The logical six-state machine and the
queue are leafOS's (`src/sound/`), **not** a second copy in the host or the
pages; the albatross doors feed it facts and carry its intents out.

The same surface carries the WEBSITE bridge's three ping-pong doors:
`pingpongStatus()` answers -1 inactive or 0/1 active with the current track;
`pingpongStart(start_track, fade_ms)` and `pingpongStop()` are i32 doors that
refuse with NO_AUTHORITY (-1) when the pinned wasm lacks the local exports.
`src/pages/settings.ts` binds one SETTINGS ring `target: "@pingpong"` to a
caller that reads status first, then starts from track 0 with
`fade_ms = settingGet(LK_SETTING_CROSSFADE) * 100`, or stops when active. The
crossfade numeric row is unchanged; the page holds no loop, current track,
fade or per-draw allocation. `tests/leafos-albatross-as.test.mjs` compiles a
caller that maps those three methods to exactly those three imports, and
`tests/leafos-albatross-player.test.mjs` drives the SETTINGS ring tap through
the core to prove the status-based choice, the refusal, and that a change to
the crossfade setting reaches `fade_ms` as `value * 100`.

`tests/fixtures/as-albatross-sketch.ts` is a real asc-compiled caller that
presents the read/resume view, and `tests/leafos-albatross-as.test.mjs` replays
the guest's own call log into `tests/fixtures/albatross_as_host.c`, which
compiles noctilio's authority and the same snapshot adapter. The test asserts
the canonical key in the log, a `-1` duration that survives as `-1` through
`lk_media_set`, an UNKNOWN position that returns 0, `currentAudio() == 0` and
`recordOrdinal() == -1` with no pack, and a byte-identical resume.

## Shipped-player decision

The shipped `src/pages/playing.ts` is a caller of the one projection, not a
second clock, and delegates its mode/progress latch to the leafOS
`PlayingViewState` (`src/sound/playing-view.ts`). On a PLAYING frame it reads
`durationSeconds()` and, only when that answer is measured,
`positionSeconds()` (the adapter feeds both into the leafOS transport machine
as host facts); the pause gate reads the state_host `media_status` field (id
70), not the frozen `state_core` `playing` bit. There is no
`world.mediaDur` / `world.mediaPos` fallback: an UNKNOWN pair draws no
progress knob at all, so an unbound host cannot show a measured-looking
position from another source. Its `select` ring sector has a `@select` target;
`PlayingActions.run` calls only `alb.toggle()`, and `onHit` hands the core's
hit to `RingComponent.hit`. The core records the named action link and does
not navigate or toggle: the host's one authority flips, then projects the
resulting bit once. NEXT/PREV and FF/REWIND share the same ring-target pattern
but call `Device` queue/seek verbs, not Albatross. All four
track/seek gestures are core-owned: an ACCEPTED NEXT/PREV jumps motion slot 0
instantly to zero; an ACCEPTED FF/REWIND first moves `lk_media_position` from
the seek and then jumps slot 0 instantly to the new normalised Q16 position
(`0..359` degrees). Neither leaves an active tween, and each advances the
additive `motion_cursor_reset_generation` (motion_state id 48) once, paired
with `motion_cursor_reset_target_q16` (id 49) in the same motion record; a
refused step or seek, an out-of-range seek, an unknown duration and an
in-range seek with no measured position delta advance nothing. The page
neither issues the jump nor keeps a page-local reset latch.
`src/runtime.ts` observes the generation in the state lane on every presentation
and holds the notice until PLAYING paints; a hidden IND gate or a crossfade that
shows another page cannot lose it, and a non-zero generation on the first
observation is an event. The core keeps the id-49 target beside the generation
in every later record, so the held notice reads it through the generated
`motionStateMotionCursorResetTargetQ16`, never the generic motion value. The
observed frame latches the current valid position, draws the new arc
immediately with no `motionTo`, and outranks pause and UNKNOWN. Only a later
CHANGED position commissions a LINEAR ramp.
SELECT and a play-pause flip do not clear the sweep. The page installs no key and mounts no
pack: the canonical pair and the milliseconds belong to the host that bound
noctilio's authority.

`tests/leafos-albatross-player.test.mjs` compiles the shipped module, replays
its own door calls into the native authority behind a canonical key, and
asserts the exact call log, the projected 65 s / 26 s answers, the progress
position they drew, and that an unbound guest emits no knob. It also drives a
PLAYING ring tap through the core's nav record: one tap is one authority call,
the core's toggle door is called once (not twice), and an unbound host's
`NO_AUTHORITY` answer leaves the core untouched. Hosts that do not bind the
authority answer `-1` (as `tools/sketch-host.mjs` does by default) or use an
earlier guest; a missing import fails at instantiation, not at the first draw.

## Why `lk_pack_mount` is deferred

`lk_pack_mount` needs a contiguous pica image in caller memory. The template
catalog is streamed through littlefs: its records, art and audio are addressed
in place and are not available as one contiguous byte range yet. Mounting a
fake image to make the binding green would prove a pack the product does not
have and would introduce a second identity map. The binding is therefore proved
at the narrow doors above; the asset and art step waits for a contiguous
catalog buffer, with the existing mounted-pack gate holding the descriptor and
ordinal claims meanwhile.
