# Albatross → leafOS binding boundary

Albatross is noctilio's pure transport: six states, a canonical
`(release_id, track_no)` key and signed milliseconds whose `-1` means UNKNOWN.
leafOS does not own that machine. The host compiles
`noctilio/src/core/transport.c` into the binding harness and projects only the
facts leafOS can name; the test lives in `tests/test_albatross_binding.c` with
a fixture-only adapter in `tests/fixtures/albatross_binding.c`.

- **Play/pause.** The control door reads the authority's status first:
  PLAYING asks for `noctilio_transport_pause`, LOADING/PAUSED/ENDED ask for
  `noctilio_transport_play`, and IDLE/UNAVAILABLE are refused with the named
  `NO_AUTHORITY` answer (-1). The only projection into leafOS is the resulting
  is-playing bit, through `lk_wasm_toggle_play`, and only when the core's own
  bit differs. No state machine is copied into the guest and the core is never
  flipped twice for one ring tap.
- **Time.** The adapter converts milliseconds to whole seconds with a named
  integer division. A `-1` duration stays `-1` on the way into `lk_media_set`
  (`src/playback.c`), so an unmeasured track is `--:--`, never `0:00`. There is
  no leafOS UNKNOWN *position*: an unknown position is refused, not turned into
  a zero timestamp.
- **Identity.** The key is installed as the core's current weaver entry without
  a catalog. `lk_audio_current` and `lk_record_ordinal_current`
  (`include/leafos/leafos_pack.h`, `src/pack.c`) are pack-backed readbacks: with
  no mount they answer "no descriptor" / `-1` even though the same key is
  present, because a track number is not a record ordinal. A positive
  descriptor is proved by the mounted-pack gate, not invented here.
- **Resume.** The user image (`include/leafos/leafos_user.h`) has no resume
  field. The fixture uses two playlists to carry the canonical key and the last
  whole-second position through `lk_user_save` / `lk_user_load`; that encoding
  is a test fixture, not a product format and not a new core ABI. The save →
  load → save image is byte-identical, and the resumed position re-enters
  noctilio as milliseconds through the authority's own seek verb.

## AS-facing entry points

`as/albatross.ts` is the thin caller surface over the projection above. A
sketch calls `Albatross.load(release_id, track_no, duration_ms, position_ms)`
to install a loaded canonical key with the authority's signed milliseconds,
reads `durationSeconds()` / `positionSeconds()` from the media door, asks
`currentAudio()` / `recordOrdinal()` for the pack-backed readbacks, calls
`saveResume()` for the user-image round trip, and asks `toggle()` for the one
play/pause flip. `UNKNOWN_MS` is the authority's `-1`, passed through
untouched; `NO_AUTHORITY` (-1) is the control door's named refusal, distinct
from its `0` (paused) and `1` (playing) results. The host does the one integer
division to whole seconds, and an UNKNOWN position is refused rather than
printed as 0. No six-state machine, key map or time conversion is duplicated
in AS.

The doors are in their own `albatross` import module, outside the shipped
23-door `leafos` sketch surface; a host that has not bound the authority cannot
instantiate a guest that uses them. `tests/fixtures/as-albatross-sketch.ts` is
a real asc-compiled caller that presents the read/resume view, and
`tests/leafos-albatross-as.test.mjs` replays the guest's own call log into
`tests/fixtures/albatross_as_host.c`, which compiles noctilio's authority and
the same fixture adapter. The test asserts the canonical key in the log, a
`-1` duration that survives as `-1` in `lk_media_set`, an UNKNOWN position
that returns 0, `currentAudio() == 0` and `recordOrdinal() == -1` with no pack,
and a byte-identical resume. The control door is exercised through the shipped
ring test below, where one tap is one authority call.

## Shipped-player decision

The shipped `as/pages/playing.ts` is now a caller of that surface, not a
second transport. On a PLAYING frame it calls `durationSeconds()` and, only
when that answer is measured, `positionSeconds()`. A measured pair from the
projection drives the progress knob; `-1` (UNKNOWN / no transport bound) makes
the page fall back to `world.mediaDur` / `world.mediaPos`, exactly the picture
an unbound host used to get. Its `play` ring sector has an empty target and
`on: { tap: "@togglePlay" }`; `PlayingActions.run("togglePlay")` calls only
`alb.toggle()`, and `onHit` hands the core's hit to `RingComponent.hit`. The
core records the named action link and does not navigate or toggle: the host's
one authority flips, then projects the resulting bit once. The page installs
no key, never seeks and mounts no pack: the canonical `(release_id, track_no)`
key and the milliseconds belong to the host that bound noctilio's authority.

This is the deliberate door-surface change: `WebAssembly.Module.imports` of
the compiled `as/entry.ts` now names **26** doors — the legacy 23 `leafos`
doors plus `albatross.alb_as_media_duration`,
`albatross.alb_as_media_position` and `albatross.alb_as_toggle`. The three
doors stay in their own import
module and are NOT folded into the 81-door `leafos` handshake surface: that
table describes a freestanding core a host supplies nothing to, while an
Albatross door is only meaningful when the host has bound the authority and
can answer with a signed millisecond wire. Folding them in would move the ABI
count and the façade bytes for every guest, including hosts with no transport.
The other four Albatross doors (`load`, the pack-backed readbacks and
`saveResume`) stay fixture-only: a page has no key to install, no pack to read
and no resume to own; a host with no authority answers the control door with
`NO_AUTHORITY` instead of pretending a flip happened.

`tests/leafos-albatross-player.test.mjs` compiles the shipped module, replays
its own door calls into `tests/fixtures/albatross_as_host.c` behind a canonical
key, and asserts the exact call log, the projected 65 s / 26 s answers, the
progress position they drew, and the UNKNOWN fallback. It also drives a PLAYING
ring tap through the core's nav record: the log holds exactly one
`alb_as_toggle`, the core's toggle door is called once (not twice), the key is
the canonical one, and an unbound host's `NO_AUTHORITY` answer leaves the core
untouched. Hosts that do not bind the authority must answer `-1` (as
`tools/sketch-host.mjs` does by default) or use an earlier guest; a missing
import now fails at instantiation, not at the first draw.

## Why `lk_pack_mount` is deferred

`lk_pack_mount` needs a contiguous pica image in caller memory. The template
catalog is streamed through littlefs: its records, art and audio are addressed
in place and are not available as one contiguous byte range yet. Mounting a
fake image to make the binding green would prove a pack the product does not
have and would introduce a second identity map. The binding is therefore proved
at the four narrow doors above; the asset and art step waits for a contiguous
catalog buffer, with the existing mounted-pack gate holding the descriptor and
ordinal claims meanwhile.
