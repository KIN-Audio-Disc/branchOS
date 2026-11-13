# kestrel — the KIN navigation view table

Kestrel owns the KIN navigation view: six ring sectors, per-screen spoke
wedges, the links between screens, and the actions both can trigger. The table
is declared once in `views/views.json` and generated to C by
`tools/genviews/genviews.py`; `src/` is the pure integer core that reads it.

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

- **sectors**: the six ring sectors at 60° spacing from 12 o'clock — back,
  browse, play, playlist, history, settings (BAM16 0, 10923, 21845,
  32768, 43691, 54613). `back` is fixed at 12 o'clock and every screen
  links it. mix, eq and sleep are gone from the table: mixing lives in a
  settings row and sleep in a PLAYING mode, not in the ring.
- **screens**: six (home, browse, play, playlist, history,
  settings). Each declares wedges tiling the full turn, a medallion flag
  (present or absent — structure, not px), and one link per sector naming
  the target screen.
- **PLAYING** (`play`): four 90° wedges — top back, bottom play_pause (hold
  like), left prev (hold rewind), right next (hold ff) — plus a centred
  medallion that swallows input. Leafos applies medallion-r from the style
  surface.

Regenerate: `python3 tools/genviews/genviews.py` (writes
`views/generated/views.{h,c,md}`). CI verifies with `python3
tools/genviews/genviews.py --check`, which fails if a committed artefact
differs. `python3 tools/genviews/genviews.py --selftest` proves the validator
rejects a dangling link and a duplicate sector angle.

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
