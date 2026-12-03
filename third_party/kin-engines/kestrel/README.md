# kestrel — the KIN navigation view table

Kestrel owns the KIN navigation view: six ring sectors, per-screen spoke
wedges, and the resolver that turns (screen, angle, zone) into a hit. Sector
names, screens and wedges are declared in `views/views.json`; each page's ring
angles and targets are declared in its AssemblyScript page file and copied to
`views/page-rings.generated.json` by leafos. `tools/genviews/genviews.py`
generates the C/AS tables from both inputs; `src/` is the pure integer core
that reads them.

Kestrel names no pixels: the table carries structure only (a medallion is
present or it is not). Radii — the ring band, medallion-r — live in the
leafos style surface, and the caller classifies a pointer into a zone
(medallion / spokes / ring) before resolving it.

Freestanding, integer-only, allocation-free: no float, no heap, no RNG, no
clock. A pointer resolution is a pure function of (screen, angle, zone), so
identical inputs produce byte-identical hits on every host.

## Angles

BAM16 navigation angles: **0 is 12 o'clock**, values grow **clockwise** (clock
order: 16384 is 3 o'clock, 32768 is 6 o'clock, 49152 is 9 o'clock). This
differs from gyrfalcon's 0 = +x / 3 o'clock on purpose: a nav table is read
off a clock, not a framebuffer.

## The view table (`views/views.json`)

- **sectors**: the six ring sector names in clock order — back, browse,
  play, playlist, history, settings. Kestrel owns the names and indices;
  each page declares its own BAM16 angles, so a page may move a sector.
  Every page's `back` target is `pop`; mix, eq and sleep are absent.
- **screens**: six (home, browse, play, playlist, history, settings). Each
  declares wedges tiling the full turn and a medallion flag (structure, not
  px), plus a stable `id` equal to its position (home 0 … settings 5) and a
  lowercase `module` matching its screen name.
- **page rings** (`views/page-rings.generated.json`): generated from
  `leafos/as/pages/<module>.ts` `RING` declarations by
  `leafos/tools/sync-page-rings.mjs`. Each row names a screen and one
  `{id, angle, target, gestures}` per sector. `gestures` names what the
  sector can bind (`tap`, `hold`, `motion`) and is emitted as a bitmask table.
  A target is a page id, `pop`, or `@action` — the latter emits
  `KESTREL_LINK_ACTION`, which the caller dispatches to a named page function
  without navigating. The resolver reads this row, so changing one page cannot
  move another's. A row may also carry `on`, a fixed three-slot table of action
  names (tap, hold, motion; `""` when unbound) for gestures the AS component
  dispatches as code. The C core reads only `target`: a page target still
  navigates even when a gesture is bound, so a tap that must ONLY call code
  declares an empty target.
- **wedge links**: a wedge may add `tap_link` / `hold_link`, either `pop`
  (`KESTREL_LINK_POP`) or a declared screen name. They become the
  `kestrel_action_links[screen][action]` target table. An action without a
  declared wedge link stays on its own screen.
- **PLAYING** (`play`): four 90° wedges — top back, bottom play_pause (hold
  like), left prev (hold rewind), right next (hold ff) — plus a centred
  medallion that swallows input. Leafos applies medallion-r from the style
  surface.

Regenerate: `python3 tools/genviews/genviews.py` (writes
`views/generated/views.{h,c,md}` and the AssemblyScript-compatible
`views/generated/pages.generated.ts`: page entries, per-page `RING_ANGLES` /
`RING_TARGETS`, `RING_ACTIONS`, and the action link table; ids match the C
enums). The C table is `kestrel_page_ring_actions[screen][sector][gesture]`
with `KESTREL_GESTURE_SLOTS` fixed slots. CI verifies
with `python3 tools/genviews/genviews.py --check`, which fails if any
committed artefact differs from either input. `python3
tools/genviews/genviews.py --selftest` proves the validator rejects dangling
ring/wedge links, duplicate sector angles, duplicate or non-dense screen ids,
duplicate module names, unknown gesture keys and malformed action bindings.
leafos proves the page declarations match this
checked-in generated input with `node tools/sync-page-rings.mjs --check`.

## The C API (`include/kestrel/kestrel.h`)

- Stack: `kestrel_stack_init/push/pop/current/depth`. Depth 8, caller-owned,
  no allocation. Push past full and pop at the root are *refused*
  (`KESTREL_REFUSED`): the top/root stays current, so underflow can never
  report a screen that was never pushed.
- Resolver: `kestrel_resolve(screen, angle_bam, zone)` returns a
  `kestrel_hit_t` — `KESTREL_HIT_NONE` on the medallion of a medallion screen
  (or on an unknown screen), `KESTREL_HIT_SECTOR` (sector + link target) in
  `KESTREL_ZONE_RING`, else `KESTREL_HIT_WEDGE` (tap + hold actions) in
  `KESTREL_ZONE_WEDGES`. `kestrel_screen_has_medallion(screen)` reports the
  structural fact (1 on play, 0 elsewhere).
- A hold gesture is reported, never timed: a wedge hit carries both actions
  and the caller — which owns the clock — picks by press duration.

## Gates

`ctest --preset host-debug` runs `screen-stack`, `pointer-resolution` and
`library-purity` (no heap/RNG/clock/libm/stdio symbol, no external
dependency, no float in `src/`, `include/` or `views/generated/`).
