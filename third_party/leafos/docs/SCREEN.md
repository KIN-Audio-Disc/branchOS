# SCREEN — one layout, one page per screen, discovered by file

The contract for how leafOS draws a screen. It exists because the previous shape
scattered one decision across four files and answered the same capability question
three different ways; the measured cost is in "Why this exists" below, and the
migration order is at the end so the change can land in steps that each keep the
frame byte-identical.

Authority split, and nothing else may answer these:

| question | authority |
|---|---|
| where is a control, what does a tap resolve to, which screen does a link reach | **kestrel** (`kestrel_resolve`, `kestrel_screen_*`; see `INTERACTION.md`) |
| what a screen IS — its name line, its capabilities, which hooks draw it | **this file**, written as the row of `screens/table.h` |
| the frame's order — wash, cover, scrim, chrome, page, quantise | `lk_draw` (`src/draw.c`) and `screens/layout.c` |
| what a pixel is | `DISPLAY.md` |

## The shape

```
screens/
  layout.c              the chrome every screen gets, drawn once
  layout.h              its declarations (internal to src/, not published)
  home/page.c           only what HOME adds
  browse/page.c
  playing/page.c
  playlist/page.c
  history/page.c
  settings/page.c
  table.h               the page table: one static const array of rows, in C,
                        beside the one accessor that reads it (`lk_page`)
```

**Adding a screen is adding a directory.** Nothing in `layers.c`, `input.c` or
`tick.c` is edited, because none of them names a screen.

### What a page file looks like

```c
/* screens/settings/page.c — a page that draws its whole frame in one hook. */
#include "leafos_screen.h"

static void menu(lk_core *c) { /* the one centre composer — below the scrim */ }
static void ctrl(lk_core *c) { /* the row's name line — above the scrim */ }

LK_PAGE(settings, LK_SCREEN_SETTINGS,
        .name  = "SETTINGS",
        .caps  = LK_CAP_MEDALLION | LK_CAP_BEZEL,
        .arc   = LK_ARC_NONE,
        .param = LK_PARAM_NONE,
        .draw = draw);   /* draw() calls menu() then scrim() then ctrl() */
```

A page that draws its WHOLE picture names one hook instead of several:

```c
/* screens/home/page.c — the ring, read top to bottom. */
static void draw(lk_core *c) {
  lk_layout_wash(c);
  lk_wedge(c, 120, 120, 116, 26, a0, a1, ink);   /* the sector */
  lk_sketch_flush(c);                             /* ops -> pixels */
  (void)lk_medallion_draw(c);
  lk_layout_scrim(c);
  lk_layer_ind(c);
}

LK_PAGE(home, LK_SCREEN_HOME, .name = "HOME",
        .caps = LK_CAP_MEDALLION, .arc = LK_ARC_VOLUME,
        .param = LK_PARAM_VOLUME, .draw = draw);
```

`.draw` is the ONLY frame slot a row has: a page that names it draws everything
it draws, and `lk_draw` brackets that one call (`API.md` is the contract for the
verbs inside it). There is no pass list left to be an alternative to.

**That sketch is the target shape, and the tree is not there yet.** Measured
state after the page moves: there is no `leafos_screen.h` and no `LK_PAGE`
macro in this tree, so a page does not register itself. What a moved page is
today, in the six files that exist (`home/`, `browse/`, `playing/`,
`playlist/`, `history/`, `settings/`): the page's hooks are ordinary functions
named `lk_<dir>_<hook>` (`lk_home_draw`, `lk_browse_page_draw`,
`lk_playing_draw`, `lk_playlist_page_draw`, `lk_history_page_draw`,
`lk_settings_page_draw`), the row in `screens/table.h` names them, in C, so the
compiler type-checks each one against the struct below and a hook whose
signature drifted does not build. Nothing invented a second registration shape
to get there; the struct below is the same struct, with `draw` as its one frame
slot.

**All six pages have moved, and EVERY row is on `draw`.** `home/page.c`,
`playing/page.c` and `settings/page.c` are cuts of what `src/layers.c` used to
hold, and `browse/page.c`, `playlist/page.c` and `history/page.c` are cuts of
the sequence `src/layers.c` and `src/draw.c` ran around their faces — the narrow
three of the six, because they own BROWSE's, PLAYLIST's and HISTORY's frames and
CALL their painters, which are still `src/browse.c`'s,
`src/screens_playlist.c`'s and `src/screens_history.c`'s (see the BROWSE,
PLAYLIST and HISTORY paragraphs below). Those three faces are exported bodies in
units this migration does not touch (`lk_browse_draw`, `lk_playlist_draw`,
`lk_history_draw`, declared in `include/leafos/leafos_browse.h` and
`include/leafos/leafos_core.h`), so each of those ports was a change to the
FRAME and not to the picture.

`settings` was the LAST of the six, and it is the one that emptied the legacy
column list: its row names `draw: lk_settings_page_draw` and neither `menu` nor
`ctrl`. **The deletion landed with it**: `leafos.screens-last-legacy-pass`
removed the four `lk_layer_*` routing functions (`lk_layer_gfx`, `lk_layer_text`,
`lk_layer_menu`, `lk_layer_ctrl`), the `gfx`/`menu`/`ctrl`/`text` columns of
`lk_screen_page`, the `face` field and the `LK_PAGE_FACE_*` enum, and `lk_draw`'s
five-pass `else` arm. So `draw` is the only frame slot a row has, and every
parity row that used to diff the old sequence against the page is a FRAME PIN
holding the numbers it proved (`tests/test_playing_parity.c`,
`test_browse_parity.c`, `test_playlist_parity.c`, `test_history_parity.c`,
`test_settings_parity.c`).

### The interface, one struct

```c
typedef struct {
  const char *name;        /* the screen's own name line; NULL draws none */
  uint16_t caps;           /* LK_CAP_* — capability flags, NEVER a screen test */
  uint8_t arc;             /* LK_ARC_* — which parameter the status arc shows */
  uint8_t param;           /* LK_PARAM_* — which parameter the wheel drives */
  void (*draw)(lk_core *); /* THE frame: the page's whole picture, one hook */
  void (*ind)(lk_core *);
  int32_t (*cursor)(const lk_core *); /* the page's own cursor readback */
} lk_screen_page;
```

**`draw` is the ONLY frame slot, and it is where the frame's order lives.** A
row that names it draws its entire picture in one function — through the sketch
verbs (`API.md`, `include/leafos/leafos_sketch.h`), calling the layout's chrome
verbs itself in the order its picture needs — and `lk_draw` runs that one hook
and closes the sketch's segment. There are no legacy passes left to replace: the
five columns (`face` and `gfx`/`menu`/`ctrl`/`text`) and the four `lk_layer_*`
routing functions were deleted in `leafos.screens-last-legacy-pass`, so a row
that names no `draw` draws nothing and `tests/test_screen_table.c` fails the gate
on it.

HOME is the first row to use it, and the reason it exists: HOME's picture is ONE
picture, read top to bottom — wash, six ring sectors as filled wedges, six
separators, blead, medallion, scrim, six labels + hub name, bezel + status band
— and splitting that across `menu` (below the scrim) and `ctrl` (above it) was a
split of the LAYOUT's pass list, not of the screen's drawing. The five passes
are deleted, with the `face` field that chose between two of them and the four
`lk_layer_*` routing functions (`leafos.screens-last-legacy-pass`): a page moved
to `draw` one screen per change, and the deletion is the commit after the last
port, so a row can never name a pass that no longer exists.

**PLAYING is the second row on `draw`, and its port is the one that had to be
PROVED rather than declared.** Three of its emissions changed substrate — the
panel rim from `c_ring` to `lk_stroke` + `lk_ring`, the four glyph bars and the
LIKED pip from `c_rect` to `lk_fill` + `lk_box`, and the CD plate from a canvas
`c_cd_disc` to op 11 `cd_disc` — and the claim is that NOT ONE PIXEL moved.
`tests/test_playing_parity.c` was how that became a measurement instead of a
sentence: it ran the frozen legacy painter and `lk_playing_draw` over the same
core in nine states — at rest, paused, a fresh touch, a scrub with the plate
armed, a liked record, each layer switch off, the menu switch off, a bound
cover — and diffed the RGB888 work buffer (57,600 positions, finer than the
panel) plus `gfx_ops`, `touched_pixels`, `cycles_est` and the RGB222 frame hash.
Zero differ. The painter is deleted now; that row is a FRAME PIN and every one
of those numbers is a constant it asserts, so "did not move" is still a gate.
The order it reads in:
wash → the 1:1 art site (a no-op on this row: PLAYING's art IS the centre
medallion) → the panel rim as one stroked ring → `lk_medallion_draw`, the shared
centre composer (rotating cover, the mounted pack's medallion, the dark disc,
or the CD plate while a rewind / fast-forward hold is live — one op, flushed by
`lk_cd_draw` itself so the scrim lands OVER it) → the touch scrim → the four
dividers, the four glyphs and the pip → the two text rows → `lk_layer_ind`. The
two layer gates are the ones the passes carried: `layers[0]` owns the face and
its controls, `layers[1]` the text rows; the menu switch owns nothing here,
because this row never had a `menu` hook.

What PLAYING deliberately still leaves on the canvas, each with the blocker
that owns it. The TWO TEXT ROWS and their black tab: the MSDF façade
(`lk_text_draw_styled` / `_shadowed`) is `leafos.text-blit-on-wire`'s fork to
decide, and a run plus the plate it sits on are one drawing. The COVER AND PACK
ART inside the composer: the resource store's 2 KiB LOD window cannot hold a
176x176 medallion (`gyrfalcon.res-store-budget`). And the 1-PX STROKES — the
twelve divider lines and the glyph marks — which are still `c_line` because the
wire's ONLY line op (`line`, 5) carries a frozen RGB565 colour and no alpha, so
the SELECTION token (80,140,255) would land as its round trip (82,142,255) and
flip the error-diffusion decision at one Bayer cell: measured, that is 252
work-buffer positions and 22 panel bytes on every PLAYING frame, which is a
repaint and not a port. The parity row's "teeth" arm measures both numbers and
asserts the drift is EXACTLY the round trip and nothing else — so the day a
line verb carries 8-bit ink, that arm goes red, and the strokes can move.

**BROWSE is the third row on `draw`, and the narrowest port of the three:
NOTHING in it changed substrate.** The page (`screens/browse/page.c`,
`lk_browse_page_draw`) owns the frame's SEQUENCE and only that — wash → the
1:1 art site (a no-op on this row) → the carousel face → the touch scrim →
`lk_layer_ind` — and the face is still `lk_browse_draw`, the EXPORTED
painter (`include/leafos/leafos_browse.h`), called by the page and named by
no row any more. `lk_browse_draw` now delegates to
`lk_coverflow_draw` (`src/coverflow.c`, `include/leafos/leafos_coverflow.h`):
BROWSE's 3x3 grid (52 px tiles at (42,42)) is gone, replaced by the iPod
CoverFlow carousel — the 128x128 medallion centred on the cursor, tilted and
scaled 52 px tile covers at +-1..+-5 wrapping mod count, a real floor
reflection under each cover (the same raster flipped, alpha fading to 0 over
`LK_COVERFLOW_REFLECT_H`), and a shadow ellipse under the centre. Reflections
and captions draw through the same blit/quantise split as the rest of the
frame: art takes the ordered dither at the blit, text and the ring take the
writer's dither 0 (below). The page, the hook and the frame's order did not move; the
picture did, by design. The hook is `lk_browse_page_draw` and not
`lk_browse_draw` for exactly that reason: one name is the picture, the other is
the frame the picture sits in, and the painter the host can still call did not
move, re-spell or rename a single emission. The two menu gates —
`reg.layers[2].visible`, then `c->menu_polar`, which the deleted menu pass
applied — are the page's now, in that order; off either, BROWSE is the wash, the
scrim and the band, which is the
frame the layer switches pinned before the port. `tests/test_browse_parity.c` is
a FRAME PIN now, and it holds the numbers that comparison produced: it builds
the same ten states (an empty catalogue, one item, twelve items, the cursor
moved, the filter off, the filter on, the cursor on the last item, the
menu layer hidden, the polar switch off, and a touched frame so the scrim is
painted at a non-zero alpha), calls the shipped `lk_browse_page_draw` once and
asserts the RGB222 frame hash, an FNV-1a digest of the RGB888 work buffer,
`gfx_ops`, `touched_pixels` and `cycles_est` — all captured before the legacy
sequence was deleted, when the two agreed in every state. The item-carrying
states were re-baselined for the carousel change (its own comment says so);
the item-less states still match, which is the confinement check that the
move is the cover only. A second arm pins both
switches against a chrome-only reference painter, so "gated off" means the three
chrome verbs and nothing else, and a third one pins HOME's boot frame and
PLAYING's settled frame BY VALUE, because a port that moved no pixel of its own
screen could still have moved another's.

What BROWSE still leaves on the canvas, and why this port could not have moved
it: the medallion centre and the tilted side covers are `lk_pack_art` +
`lk_image_draw` (the blit dither's own canvas walk) with the fallback tile's
`c_rect` / `c_rect_outline`, and the captions and crate identity handles are
`lk_text_draw_styled` — the MSDF façade, which is `leafos.text-blit-on-wire`'s
fork to decide. All of them are inside `lk_browse_draw`, which the carousel
change did not move off the canvas: no new op, no opcode, no export. The
MOUNTED frame's proof is `tests/test_pack_bind.c`'s committed BROWSE pins
(`BROWSE_PLACEHOLDER`, `pack-mounted-frames`), re-baselined for the carousel
— a stronger statement about the tile-art path than a second parity arm,
because a committed hash cannot be re-derived from the code under test.

**PLAYLIST is the fourth row on `draw`, and it is BROWSE's port applied to a
list: NOTHING in it changed substrate.** The page
(`screens/playlist/page.c`, `lk_playlist_page_draw`) owns the frame's SEQUENCE
and only that — wash → the 1:1 art site (a no-op on this row) → the list face →
the touch scrim → `lk_layer_ind` — and the list itself is still
`lk_playlist_draw`, the EXPORTED painter in `src/screens_playlist.c`
(`include/leafos/leafos_core.h`), called by the page and named by no row any
more. The hook is `lk_playlist_page_draw` and not `lk_playlist_draw` for exactly
BROWSE's reason: one name is the picture, the other is the frame the picture
sits in, and the painter the host can still call did not move, re-spell or
rename a single emission. The two menu gates —
`reg.layers[2].visible`, then `c->menu_polar`, which the deleted menu pass
applied — are the page's now, in that order; off either, PLAYLIST is the wash,
the scrim and the band, which is the
frame the layer switches pinned before the port. `tests/test_playlist_parity.c`
is a FRAME PIN now: it builds the same ten states (an empty image, one row, more
rows than the six-row window with the viewport following, the EDIT pane open on
its first row, the EDIT pane open on the LAST row of the LAST playlist, a refused
delete, a refusal through the screen's own tap, the menu layer hidden, the polar
switch off, and a touched frame so the scrim is painted at a non-zero alpha),
calls the shipped `lk_playlist_page_draw` once and asserts the RGB222 frame hash,
an FNV-1a digest of the RGB888 work buffer, `gfx_ops`, `touched_pixels` and
`cycles_est` — all captured before the deletion. A second arm pins both switches
against a chrome-only reference painter, a third turns "a refusal writes nothing"
into a pixel claim (the refused core paints its pre-refusal twin's frame, both
now through the shipped page), a fourth pins the PACKED
cursor encoding on both sides of `LK_PLAYLIST_EDIT_BASE` — `lk_playlist_cursor_readback`
still answers the int as stored, never a decode — and a fifth pins HOME's boot
frame, PLAYING's settled frame and BROWSE's twelve-item frame BY VALUE, because
a port that moved no pixel of its own screen could still have moved another's.

What PLAYLIST still leaves on the canvas, and why this port could not have moved
it: the 3 px SELECTION cursor bar is still `c_line` in `src/screens_playlist.c`.
The wire's only line verb (`line`, op 5) carries a frozen RGB565 colour word and
no alpha, so the SELECTION token (80,140,255) would land as its round trip
(82,142,255) and flip the error-diffusion decision at a Bayer cell — the
PLAYING-divider argument, and its teeth arm measures the exact drift
(`tests/test_playing_parity.c`, arm 3). Row names, counts and the entry identity
handles are `lk_text_draw_styled`, the MSDF façade, which is
`leafos.text-blit-on-wire`'s fork to decide. All of them are inside
`lk_playlist_draw`, which this change does not touch, so nothing moved onto the
wire: no new op, no opcode, no export. And the packed cursor encoding did not
move either: `c->selection` still carries two panes in one int (below
`LK_PLAYLIST_EDIT_BASE` a LIST row, at or above it slot/row), the page neither
reads nor writes it, and the readback answers what it always answered.

**HISTORY is the fifth row on `draw`, and it is the third of the narrow ports:
NOTHING in it changed substrate either.** The page
(`screens/history/page.c`, `lk_history_page_draw`) owns the frame's SEQUENCE and
only that — wash → the 1:1 art site (a no-op on this row) → the timeline face →
the touch scrim → `lk_layer_ind` — and the timeline itself is still
`lk_history_draw`, the EXPORTED painter in `src/screens_history.c`
(`include/leafos/leafos_core.h`), called by the page and named by no row any
more. The hook is `lk_history_page_draw` and not `lk_history_draw` for exactly
BROWSE's and PLAYLIST's reason: one name is the picture, the other is the frame
the picture sits in, and the painter the host can still call did not move,
re-spell or rename a single emission. The two menu gates —
`reg.layers[2].visible`, then `c->menu_polar`, which the deleted menu pass
applied — are the page's now, in that order; off either, HISTORY is the wash,
the scrim and the band, which is the
frame the layer switches pinned before the port. `tests/test_history_parity.c` is
a FRAME PIN now: it builds the same seven states (an empty history, the
COMMITTED seven-session fixture loaded through `lk_user_load` with four rows and
their four separator rules in view, a session MID-RUN so the picture is the title
and zero rows, the cursor moved to the last row so the viewport follows and the
fixture's one UNTIMED session scrolls into view, the menu layer hidden, the polar
switch off, and a touched frame so the scrim is painted at a non-zero alpha),
calls the shipped `lk_history_page_draw` once and asserts the RGB222 frame hash,
an FNV-1a digest of the RGB888 work buffer, `gfx_ops`, `touched_pixels` and
`cycles_est` — all captured before the deletion. A second arm pins both switches
against a chrome-only reference painter, a third reads the painted frame back
rather than trusting the model
(each visible row's rule inks the full 189-position inscribed width, the 3 px
accent bar is on the cursor row and no other, and the UNTIMED stamp is in the
window only after the cursor moves), a fourth pins the ROW-INDEX cursor encoding
— `lk_history_cursor_readback` answers `c->selection` as stored, unclamped,
while `lk_history_cursor` clamps what it draws — and a fifth pins HOME's boot
frame, PLAYING's settled frame, BROWSE's twelve-item frame and PLAYLIST's
eight-row frame BY VALUE, and walks EVERY `LK_SCREEN_*` id asserting the row
names `draw` (the legacy half of that claim used to be a `k_legacy[]` array
holding SETTINGS as the last unported row; the deletion removed the columns, so
there is nothing left for a row to name and the compile carries that half),
because a port that moved no pixel of its own screen could still have moved
another's.

The fixture is TEST ONLY and is not regenerated or re-baselined by this change:
the frame pin READS `tests/fixtures/history.synthetic.bin` through `lk_user_load`,
so the picture it holds is the one the pinned module wrote.

What HISTORY still leaves on the canvas, and why this port could not have moved
it: the FOUR 1 px SEPARATOR RULES (one per visible row, x 26..214 at the row's
top) and the 3 px SELECTION accent bar on the cursor row are `c_line` in
`src/screens_history.c`. The wire's only line verb (`line`, op 5) carries a
frozen RGB565 colour word and no alpha, so the SELECTION token (80,140,255)
would land as its round trip (82,142,255) and flip the error-diffusion decision
at a Bayer cell — the PLAYING-divider argument, and its teeth arm measures the
exact drift (`tests/test_playing_parity.c`, arm 3). The title, the row stamps
(including the UNTIMED refusal to invent a `00:00`) and the `R<id>T<n>` entry
handles are `lk_text_draw_styled`, the MSDF façade, which is
`leafos.text-blit-on-wire`'s fork to decide. All of them are inside
`lk_history_draw`, which this change does not touch, so nothing moved onto the
wire: no new op, no opcode, no export. And the cursor encoding did not move
either: `c->selection` is still a plain row index on this screen, the page
neither reads nor writes it, and the readback still reports what is stored.

**SETTINGS is the SIXTH and last row on `draw`, and it is the first port whose
frame expresses the SCRIM'S POSITION rather than inheriting it.** The page
(`screens/settings/page.c`, `lk_settings_page_draw`) owns the frame's sequence —
wash → the 1:1 art site (a no-op on this row) → **the centre composer, BELOW the
scrim**, under `reg.layers[2].visible && c->menu_polar` → the touch scrim →
**the name line, ABOVE the scrim**, under the SAME two gates → `lk_layer_ind`.
The four ports before it drew a face below the scrim and had no `ctrl` hook at
all (BROWSE, PLAYLIST, HISTORY) or owned both halves for other reasons
(HOME, PLAYING); SETTINGS is the row whose whole picture is the split itself: a
wheel turn dims the composer it is about to change and never the label that
names it, because that is what `docs/INTERACTION.md` §4c says a scrim is for
(SETTINGS itself declares no wheel parameter, so the order is measured by
stamping the scrim directly — the position, not the driver, is this row's
claim). Both
halves are still the FROZEN bodies — `lk_settings_menu` (a call to
`lk_medallion_draw`) and `lk_settings_ctrl` (the uppercased name line through
`lk_text_draw_styled`) keep their bodies and their declarations, and the page
CALLS them rather than re-spelling one emission of them. So the row names
`draw: lk_settings_page_draw` and NEITHER legacy column — and it emptied the
legacy list on every row, after which the columns themselves were deleted.

`tests/test_settings_parity.c` is a FRAME PIN now: it builds the same six states
— settled with no art, settled with a bound cover (the composer draws IT and the
name line early-returns), the menu layer off, the polar switch off, a TOUCHED
frame with no art bound (the scrim at a non-zero alpha BETWEEN the two halves,
and the only state where the name line is drawn at all), and a bound cover with a
touch — calls the shipped `lk_settings_page_draw` once and asserts the RGB222
frame hash, an FNV-1a digest of the RGB888 work buffer, `gfx_ops`,
`touched_pixels` and `cycles_est`, all captured before the legacy sequence was
deleted. A second arm pins both switches against a chrome-only reference
painter, a THIRD measures the ORDER rather than asserting it (the settled frame
inks pixels, the name line inks on its own, and painting the same shapes with the
name line UNDER the scrim moves 461 of them, so the touched state has teeth), a
fourth pins the legacy selection int as stored (negative values included), and a
fifth pins HOME's boot frame, PLAYING's settled frame, BROWSE's twelve-item
frame, PLAYLIST's eight-row frame and HISTORY's empty frame BY VALUE **and walks
every `LK_SCREEN_*` id asserting the row names `draw`** — the legacy half of
that claim is the compile's now, because the columns are gone.

This is NOT a complete port, and it says so rather than implying otherwise. TWO
things still ride neither the wire nor the page's own code:

- **the centre composer's cover / medallion ART** is canvas paint inside
  `lk_medallion_draw` (`src/layers.c`) — the pack's blit dither, the cover's
  176x176 area-averaged RGB444 snapshot (undithered; the rotation quantises it
  at the destination pixel) and the unbound placeholder's two `pen_disc`
  ops. The resource store cannot hold a **61,952 B** medallion against its
  **2,048 B** LOD window (`gyrfalcon.res-store-budget`), so that art moves when
  the budget does, not when a page does;
- **the name line** is `lk_text_draw_styled`, the MSDF façade, which is
  `leafos.text-blit-on-wire`'s fork to decide.

Both are inside bodies this change does not touch, so nothing moved onto the
wire: no new op, no opcode, no export. And the legacy selection int did not move
either: this row declares `LK_PARAM_NONE`, the page neither reads nor writes
`c->selection`, and `lk_settings_cursor_readback` answers what it always
answered.

**`lk_draw` IS THE FRAME'S BRACKET, AND NOTHING ELSE.** Its whole body is
`c_dirty_reset(&c->cc)`, `if (lk_screen_draw_whole(c)) { lk_sketch_flush(c); }`,
`c_quantize_frame(...)` — reset the per-frame counters, run the page's one hook,
close the sketch segment it may have left open, write the panel. The five-pass
`else` arm is deleted with the passes, so a screen with no row draws nothing and
`lk_screen_draw_whole` answers 0. The page table itself is still included by
exactly one TU (`src/layers.c`), which is why "does this row have a `draw`" is
asked through that seam and not by a second copy of the table in `src/draw.c`.

`caps` bits are the answers to the questions the tree currently asks inline:

```
LK_CAP_MEDALLION   this screen carries the centred medallion
LK_CAP_WEDGES      this screen's wedge band is a DRAWN control
LK_CAP_COVER       this screen shows release art 1:1, not as the medallion
LK_CAP_LIST        this screen is a scrolling list (the wheel steps rows)
LK_CAP_BEZEL       the bezel/back bar is drawn
```

`arc` and `param` are separate fields because they answer separate questions,
and the list screens are where the two answers differ: a wheel that steps a row
moves a **cursor**, and a cursor has no arc — the rows under the finger already
are the position display — so `param = LK_PARAM_CURSOR, arc = LK_ARC_NONE` is a
legal row. `LK_PARAM_NONE` is a screen that claims no wheel at all, and
`LK_ARC_NONE` is a screen that owns no continuous parameter. Neither is a
default: a default is how `c->volume` became four arcs.

### The cursor: the page owns the readback, the encodings do not move

`cursor` is the READBACK slot and the only one that is not a drawing pass: it
takes the core by **const** pointer and returns an `int32_t`, because it is
*asked* rather than *called to draw*. It is otherwise the same shape as `draw` —
a field of this struct, filled by the row in `src/screens/table.h` and read
through `lk_screen_cursor` (`src/layers.c`).

`c->selection` is **one int with three encodings**, and none of them changed:

| screen | what the readback answers | where the encoding is written |
|---|---|---|
| HOME | `c->home_sel` — the ring sector, while the ring is armed (`menu_polar != 0`); otherwise the legacy field, which is the readback's fall-through | `src/input.c` sectors/links, `lk_home_select_bam`; the ring painter reads the same byte |
| BROWSE | the carousel cursor — the centred cover, returned as stored | `src/browse.c` `lk_browse_move`/`lk_browse_step` |
| PLAYING | `c->selection`, the legacy field | outside this page (no wheel; `LK_PARAM_SEEK`) |
| SETTINGS | `c->selection`, the legacy field | outside this page (no wheel; `LK_PARAM_NONE`) |
| PLAYLIST | the **packed** two-pane int, as stored: below `LK_PLAYLIST_EDIT_BASE` a LIST row; at or above it `slot = selection / 256 - 1, cursor = selection % 256` | `src/screens_playlist.c` (`lk_playlist_step`, `lk_playlist_tap`, `lk_playlist_open_slot`) |
| HISTORY | `c->selection`, the raw row index — not clamped, because a readback reports what is stored while the render clamps what it draws | `src/screens_history.c` `lk_history_step`/`lk_history_tap` |

The seam is `lk_screen_cursor` (`src/screens/layout.h`, resolved in
`src/layers.c`), and the reader is `lk_selection` (`src/tick.c`), which is what
the wasm export `lk_wasm_selection` returns. Before this change that reader did
the decoding itself: a `c->screen == LK_SCREEN_HOME` test, then a capability
test (`LK_PARAM_CURSOR` and not `LK_CAP_LIST` means the grid), then the legacy
field as the fall-through. The decode now sits in the unit that **writes** the
encoding, and the reader resolves a slot and calls it.

**Why this direction, and not unifying the encodings.** Unifying them means
picking one meaning for one field and moving every writer and reader of the
other two — and the three are not variants of one idea. HOME's sector is a
position on a ring the engine resolves by angle; BROWSE's cell index is
row-major arithmetic over a virtual grid whose row count is unbounded;
PLAYLIST's packed int is a *deliberate* union of "which pane" and "where in
it", so that neither pane needs a store — unpacking it into two fields adds
bytes to `lk_core`, whose size is pinned to the byte by
`tests/test_text_raster.c`, and adds a second thing that can disagree with the
pane the picture is drawing. A unification is therefore not a rename: it is a
model change with a save-blob consequence, and it would have to move
`home_sel`, `browse.cursor` and the packing in the same commit. The readback
direction asks nothing of any of them: it moves one *decode site* onto the page
that owns it, which is the same move this whole file is about, and it leaves
every encoding, every frame hash, the save blob's `i16` layout
(`src/save.c`) and `sizeof(lk_core)` exactly where they were. If the encodings
are ever unified, that decision is free to happen later and this seam is where
it would land — it is not blocked by, and does not pre-empt, that choice.

### Declared, not obeyed — the state this table is in

**Nothing reads `caps`, `arc` or `param`.** No predicate exists, `layout.c`
`lk_layer_ind` still paints its `param = c->volume` default, and `input.c` still
switches on `c->screen`. Every frame in the gate is therefore byte-identical to
the commit before the fields appeared, and every golden hash is unmoved — which
is the evidence that the capabilities were *named* and nothing was *redrawn*.
The pixel move step 3 owes (below) has not happened, and re-baselining a frame
to make this declaration land would be evidence that it did.

### The value each row declares, and what it was read from

Read off the code that decides today, one row at a time. `caps` is the paint
fact, `param` is what `input.c` `lk_apply_rotation` does with a turn, `arc` is
what the band is supposed to be showing.

| row | caps | arc | param | read from |
|---|---|---|---|---|
| HOME | `MEDALLION` | `VOLUME` | `VOLUME` | `screens/home/page.c` `lk_home_draw` (the row's `draw` slot; calls `lk_medallion_draw`); `input.c:100-106` (a turn adds to `c->volume`); `layout.c:551-553` (the arc starts at `c->volume`) |
| BROWSE | `BEZEL` | `NONE` | `CURSOR` | `layout.c:261` (the back bar on every non-HOME screen); `input.c:108-148` (a detent is one item, catalogue order); `coverflow.c` paints the medallion at the centre and the tile strip around it |
| PLAYING | `MEDALLION \| WEDGES \| BEZEL` | `SEEK` | `SEEK` | `screens/playing/page.c` `lk_playing_draw` (the row's `draw` slot; calls `lk_medallion_draw`; the four dividers and the glyphs ARE the drawn control and the hit region, drawn by `lk_playing_dividers`/`lk_playing_glyphs` inside it); `layout.c:261`; `input.c:150-171`; `layout.c:552` (the borrow) |
| PLAYLIST | `LIST \| BEZEL` | `NONE` | `CURSOR` | `input.c:181-184` (one detent is one row); `layout.c:261` |
| HISTORY | `LIST \| BEZEL` | `NONE` | `CURSOR` | `input.c:185-188`; `layout.c:261` |
| SETTINGS | `MEDALLION \| BEZEL` | `NONE` | `NONE` | `screens/settings/page.c` `lk_settings_menu` IS the composer, nothing else; `layout.c:261`; `input.c:190-194` (no screen claims the wheel, so a turn is refused as `LK_REASON_NO_RING`) |

`LK_CAP_COVER` is on no row, and that is a measurement rather than a hole:
`layout.c:127` (`k_screen_cover`) is all zeroes — no screen blits a full-frame
cover since v0.12.0, and art reaches a screen only through the centre medallion,
which is `LK_CAP_MEDALLION`. The row stays because "which screens show art 1:1"
is a real capability a future screen could turn on.

**These flags are not a screen id under another name, and this table proves it:**
PLAYLIST and HISTORY carry an identical `(caps, arc, param)` triple and are two
different screens. What a flag says is checkable per screen by a predicate or a
pixel count, so it can be *wrong*; an id cannot.

### Where the declaration and today's paint disagree

Four rows declare `arc = NONE` while the shipped frame paints an arc on them.
`layout.c:551-553` starts `param` at `c->volume` and guards only `param > 0`, so
BROWSE, PLAYLIST, HISTORY and SETTINGS each paint a 16,448 BAM (90.35°) volume
indicator in the bezel band — `test_frame_golden.c:80-81` says so in as many
words ("the status band's volume and battery arcs on EVERY screen"). The
declaration states the capability (none of the four owns a volume control); the
pixels still show the default. That gap is the whole of step 3's pixel move and
is filed as `leafos.phantom-volume-arc`. It is also why PLAYING declares
`SEEK` while the code draws volume there for all but the ~`LK_PARAM_TICKS` after
a turn: the arc that follows the wheel is the capability, and the persistent
volume arc under it is the same defect wearing the other value.

**CLOSED, and this paragraph is kept as the measurement of what it cost.** Step
3's wiring half landed with `leafos.phantom-volume-arc`: the value arc now reads
the row's `arc` through `lk_screen_arc_value` and the battery is skipped where
`lk_screen_declares_arc` is 0 (`src/screens/layout.c`, `lk_layer_ind`), so the
default is NONE instead of the volume and the four rows this section counted
paint no arc. The frames it moved were re-baselined by the change that names
that reason — "The status band's placement policy", below.

### The medallion: three answers, and which one this field carries

Historically three, and they are not the same question:

1. **Paint** — does a live screen's face call the centre composer?
   `screens/home/page.c` `lk_home_draw`, `screens/playing/page.c`
   `lk_playing_draw`, `screens/settings/page.c` `lk_settings_menu` (which is the
   composer and nothing else). **Three.**
2. **Hit** — is a touch in the centre zone swallowed? `kestrel_screen_medallion`
   (`third_party/kin-engines/kestrel/views/generated/views.c:46-53`, consumed at
   `third_party/kin-engines/kestrel/src/hit.c:27` and `:61`) is 1 for PLAY and 0
   for the rest, and `input.c:238-244` feeds it every screen's centre. **One.**
3. **None** — no row anywhere said a screen *lacks* a medallion, which is how the
   flag came to exist with zero adopters.

`LK_CAP_MEDALLION` carries **axis 1**, the paint fact, because that is what the
layout will read (`lk_layout`'s step 3 draws "the medallion, if
`LK_CAP_MEDALLION`") and because axis 1 is the one that is true of three rows.
Axis 2 stays kestrel's and is *not* folded in: both facts are true at once —
HOME paints a medallion and SETTINGS paints one with
no wedge at all — so a single boolean would have to lie about HOME or SETTINGS
on one axis or the other. Input, however, no longer trusts kestrel's
fallthrough: `src/input.c` swallows a medallion-zone tap on every screen that
draws no wedges, so HOME's centre is no action rather than the top wedge
(the old fallthrough is pinned by `tests/test_core.c` as a swallowed `-1`
and nothing more). **The flag is therefore proposed and not wired**, and
step 4 is where the hit axis gets its own consumer. `radial.c:1387`
(`band_hub_face`) calls the same composer and is not a fourth answer: it is the
standalone radial renderer, which never runs on a live screen.

### HOME ring, PLAYING wedges: the disjoint resolution

One physical press must resolve to exactly one vocabulary. Kestrel's table
shares four wedge positions across every screen (`views.c:70-83`), and its
resolver falls a medallion-zone tap through to that table whenever the
screen's medallion flag is 0 (`hit.c:61`), so without a gate HOME's whole
88 px disc resolves to PLAYING's transport: back / next / select / prev at
every angle, toggles and skips reachable on the menu screen. The gates in
`src/input.c` keep the two vocabularies disjoint; the rows in
`src/screens/table.h` carry the invariant (HOME: no `WEDGES`; PLAYING: the
only `WEDGES` row).

| screen | radius | zone | before | after |
|---|---|---|---|---|
| HOME | `r < 88` (medallion) | `MEDALLION` | kestrel wedge (back/next/select/prev) — media on the menu screen | swallow (`-1`, no action, no refusal) |
| HOME | `88..116` (item ring) | `RING` | sector menu link | sector menu link, unchanged |
| HOME | `> 116` (bezel) | `RING` | sector menu link | sector menu link, unchanged |
| PLAYING | `r < 88` (medallion) | `MEDALLION` | swallow in kestrel (flag 1) | swallow, unchanged |
| PLAYING | `88..116` (spoke band) | `WEDGES` | transport wedge (back/next/play-pause/prev) | transport wedge, unchanged |
| PLAYING | `> 116` (bezel) | `RING` | sector menu link | sector menu link, unchanged — the bezel is navigation chrome on every screen, not the wedge band; the 12 o'clock link is the universal back sector, and the wedge top is the other way out |

Two legacy paths carried the same overlap and carry the same gate: a
`menu_polar == 0` addressless tap toggled transport on every screen, and
the final addressless fallback toggled it on SETTINGS, PLAYLIST and
HISTORY — both now toggle only where a wedge is drawn and refuse by name
(`LK_REASON_NO_RING`) elsewhere. HOME and PLAYING draw no different pixel
for any of this; no golden moves.

### The dither split: art dithered, everything else exact

The frame writer (`c_quantize_frame` in `src/draw.c`, `lk_draw`) quantizes
with **dither 0**: text (`lk_text_draw_styled`, the MSDF sampler), the nav
ring (`lk_radial_band_fill`), chrome and the scrim are raw token colour in
the work buffer, and the writer snaps them to exact RGB222 levels — flat
glyphs and wedge edges instead of Bayer-banded ones. Photographic art
keeps the ordered dither, but at the BLIT, not the writer: `lk_image_draw`
and `lk_image_draw_reflect` (`src/image.c`) and `lk_radial_blit_medallion`
(`src/radial.c`) all quantize with `lk_color_quant_px(..., dither 1)` at the
destination pixel and hand the exact level to `c_point`, which the writer
then snaps through unchanged. `reg.tokens.dither` is retired for rendering:
no src file reads it for a quantize decision (the art blits hardcode 1, the
writer hardcodes 0). It is kept — settable and readable through
`lk_tokens_dither_set`/`get`, and exercised as storage by
`tests/leafos-dashboard.test.mjs` — purely as host/dashboard compatibility;
flipping it changes no frame.

### The screen test each capability replaces

- `MEDALLION` → `tests/test_core.c:3492-3580` ("ONE medallion on every screen",
  whose item 3 probes HOME/BROWSE/PLAYING by hand) and the per-screen face
  prose in `tests/test_frame_golden.c:746-757`.
- `WEDGES` → `tests/test_core.c:3028` ("PLAYING wedges: kestrel's table") and
  `tests/test_browse.c:287` (zone `WEDGES` resolved for PLAY).
- `LIST` → `tests/test_screens_lists.c:624` ("the input wiring: the wheel is the
  cursor, the surface is the rows").
- `param` → `tests/test_core.c:2837-2908` ("the wheel is the CONTEXT PARAMETER":
  HOME volume, PLAYING seek, BROWSE cursor, each named by screen).
- `arc` → `tests/test_frame_golden.c:80-81`, the measured statement that the
  volume arc is on every screen.
- `BEZEL` → no screen test exists. The back bar's *geometry* is pinned
  (`tests/test_layers.c:311`, `test_core.c:118`) and its per-screen rule is one
  line at `layout.c:261`; the goldens are the only witness that it is drawn on
  five screens and not on HOME. A capability with no test of its own is exactly
  what a declared flag is for.
- `COVER` → `tests/test_core.c:2372` ("HOME's cover is the medallion circle, not
  the whole frame"), the 1:1-art absence stated as a measurement.

### Why the table is C and not generated

The table was generated from a JSON declaration once, and the argument that put
it there was that a hand-written table drifts the first time someone adds an enum
value. The migration did not know it would end six rows large. At six rows that
trade is the wrong way round: a second language, a code generator and a freshness
check (a `--check` row re-running the emitter to prove the committed header
matched the JSON that produced it) all existed to keep ONE declaration in step
with itself, and the declaration is now one `static const` array of designated
initialisers in `screens/table.h`, read by `lk_page` — one accessor, in the same
file, with no artefact in between.

It is a header rather than a `table.c` for a measured reason, and the reason is
the gate's: a row's initialiser names a function, and the compiler must be able
to see it. Defined in a TU of its own the array would be an `extern const` the
compiler cannot fold at the use site, and the module this repo publishes moves
by 61 bytes because one capability predicate stops inlining — which `npm test`'s
byte-drift row reports as a stale artefact. The table therefore sits where its
accessor inlines, and the shape is the previous one minus the emitter.

The C table buys what the emitter could not: **the compiler sees the hook
signatures.** A row names a function, so the initialiser is type-checked against
`lk_screen_page` in `table.h`, and a page whose hook drifted from the struct does
not build — where the emitter copied a name as text and could only re-generate and
diff to notice anything at all. The checks that used to be the generator's job are
now the compiler's or the gate's, and each says which it is:

| claim | where it is enforced |
|---|---|
| every `LK_SCREEN_*` id has a row | `screens/table.h`'s `_Static_assert` on the element count, the explicit `[LK_SCREEN_COUNT]` bound (a row past the enum does not compile), and `tests/test_screen_table.c` walking every id through `lk_page` — a gap row is zeroed, and that test rejects a row that draws nothing |
| row index == `LK_SCREEN_*` value | `_Static_assert` per id in `screens/table.h`: the enum is **wire-visible** (`input_state`, the wasm exports), so its order is frozen |
| every hook is callable with `lk_core *` | the compiler: a row's initialiser is checked against the struct, so no runtime check is added |
| a row that draws nothing is a build failure | `tests/test_screen_table.c`: a row with no `draw` names no frame slot at all, so the gate rejects it. It is a gate, not a `_Static_assert`, because reading a member of a `const` aggregate is not an integer constant expression to `arm-none-eabi-gcc` (measured: "expression in static assertion is not constant"); `screens/table.h`'s header carries the same note

### Inheritance, concretely

**The page is the caller; the layout is the library.** `src/screens/layout.c`
owns the chrome verbs and the status band — `lk_layout_wash`, `lk_layout_cover`,
`lk_layout_scrim`, `lk_layout_bezel`, `lk_layer_ind` (declared in
`screens/layout.h` and, for the band, `include/leafos/leafos_core.h`) — and each
page CALLS them in the order its picture needs:

```c
void lk_playing_draw(lk_core *c) {
  lk_layout_wash(c);          /* 1  the backdrop */
  lk_layout_cover(c);         /* 2  the 1:1 art site, where the row allows it */
  if (face_on) {              /* 3  the page's own face and centre */
    playing_rim(c);
    (void)lk_medallion_draw(c);
  }
  lk_layout_scrim(c);         /* 4  the touch scrim, OVER the face */
  if (face_on) {              /* 5  the controls, ABOVE the scrim */
    playing_controls(c);
    (void)lk_sketch_flush(c);
  }
  if (rows_on) { ... }        /* 6  the page's text rows */
  lk_layer_ind(c);            /* 7  the bezel and status band */
}
```

`lk_draw` (`src/draw.c`) no longer sequences any of that: it resets the
per-frame counters, calls the row's one hook through `lk_screen_draw_whole`,
closes the sketch segment the page may have left open and quantises. What the
layout still owns for EVERY screen is the chrome itself — the wash, the art
site, the scrim, the bezel and the band, with the status arc chosen by the row's
`arc` — and the ONE circle composer `lk_medallion_draw`. What the PAGE owns is
the ORDER, in particular where the scrim sits, which is an interaction decision
(`INTERACTION.md` §4c) and is MEASURED by `tests/test_settings_parity.c` rather
than trusted.

A page therefore draws its own picture and calls the layout's verbs; it chooses
the order, and there is no pass list left that could impose one.

### The chrome, verb by verb — what each one owns and what it only paints

**The hoist was a move, not a redraw.** The five pieces of chrome every screen
gets were drawn inline, in the middle of two functions that also did other work:
the wash, the 1:1 art site and the scrim sat inside `lk_draw` (`src/draw.c`, with
`lk_scrim_alpha`'s curve beside them) and the bezel and the status band inside
`lk_layer_ind` (`src/layers.c`, with its placement policy `lk_status_arc_bam` /
`lk_status_refusal_centre`). They were cut out into `screens/layout.c` with their
bodies unchanged, and every committed frame hash stayed where it was — which is
the whole proof that it was a refactor. The palette reader `tok` travelled too,
as a local copy: `src/layers.c`'s is static to that unit and exporting a
four-line struct fill would put a renderer internal on the library surface, so
the layout has its own — two readers, ONE palette row. Its consequence for the
gate was a clean one: the two entries that pin this band's literals became a FILE
move in `tests/style-allowlist.json`, and the match text is unchanged, which is
what makes the move checkable.

**The verb is a WHAT; the page is the WHEN.** The order did not come along with
the bodies, on purpose: the scrim's position is an interaction decision
(`INTERACTION.md` §4c), so `lk_draw` kept sequencing the passes and called these
verbs in the frame's one order until each page took its frame over ("Move one
page at a time", below). The verb set is what a page calls:
`lk_layout_wash`, `lk_layout_cover`, `lk_layout_scrim`, `lk_layout_bezel`, plus
`lk_layer_ind` — which keeps its published name (`include/leafos/leafos_core.h`)
because the hoist was a move, so renaming it would have been a second change with
no pixel to show for it. The `ind` hook on every row is still NULL: a per-screen
indicator pass does not exist and the hoist invented none.

**The wash is one flat BASE rect, and the gradient is gone by directive**
(2026-10-31, LEAFOS no gradient). The old `lk_cpaint_gradient(bgwash,
{24,32,72,255}, 1)` laid a second, unthemeable colour system under every screen;
a gradient is not a palette entry a 64-colour panel can express, so it went
rather than being retuned. Nothing else in the frame is decorative paint.

**The 1:1 art site carries its own capability row** (`k_screen_cover`, in
`screens/layout.c`): "which screen shows 1:1 art" IS the question the site asks,
and leaving the row behind in the frame writer would mean the layout calling back
into it for a policy. The registry's screen rows (`src/registry.c`,
`lk_screen_desc`) carry a name, a layer window and an entry transition but not
this, so it is a committed data row here, read instead of a hardcoded id. **NO
SCREEN BLITS A FULL-FRAME COVER SINCE v0.12.0, and the all-zero row is a fix,
not a hole:** (1) BROWSE's predecessor stopped being the cover screen when it
became a ring and then a grid, and because the blit runs BEFORE the layers a 1:1
cover there was not a backdrop but 45,223 px of art with navigation painted over
it, the ring's BASE sectors vanishing into it; (2) PLAYING (then NOW PLAY) carried
the cover AND the CD face, the face was left parked, and the only live visual was
a fixed sample photograph. Art reaches every screen as the centre medallion —
HOME's included, area-averaged into the 176x176 UNDITHERED RGB444 snapshot at
bind, rotated and dithered at the destination pixel (`lk_cover_resample`,
`lk_cover_blit_medallion`) — so on HOME the art was never
1:1 either. The row stays because "which screens show art 1:1" is a real
capability a future screen could turn on, and it is what the registry flag would
replace if the registry grew one.

**The scrim's curve is the pinned reader's** (`lk_scrim_alpha`, public and still
what the tests read): 0 with no wheel turn; ticks since the stamp in the tick's
own wrapping arithmetic, so a real stamp at tick 0 (the stamp is tick+1) reads
age 0 rather than "never"; fade IN over the first four ticks (32, 64, 96, full),
hold, fade OUT linearly over the last 32; 0 past `LK_SCRIM_IDLE_TICKS`. Alpha 0
paints nothing, which is why an untouched frame is byte-identical to one from
before the scrim existed.

**The scrim covers the medallion only, and only a wheel turn fades it.**
`lk_layout_scrim` paints ONE disc (`c_disc`) — r88 at (120,120), the medallion
radius, or r64 on BROWSE where the CoverFlow centre is the smaller circle —
never the 240x240 frame the old `c_rect` covered. The stamp (`scrim_touch` in
`src/input.c`) is taken in exactly two places: the volume and seek branches of
`lk_apply_param`, i.e. a wheel/rotate turn changing a continuous parameter on
HOME or PLAYING. No tap, hold, screen arrival or BROWSE cursor walk stamps it:
arriving on a page carries no fade, and scrolling the CoverFlow cursor is
selection, not a parameter. That is why the nine committed scene frames that
moved for this change are exactly the ones with a wheel turn in their log
(rotate_cw, rotate_seam, polar_rotate, polar_settle, save_roundtrip) or with a
tap/hold that used to stamp (to_library, nowplay, cd_hover, cd_spin) — and
boot, idle_60, tap_toggle, polar_enable and polar_roundtrip, with no wheel
turn in them, did not move.

**The bezel is three rows ON THE WIRE.** One 13x3 accent bar at 12 o'clock on
every non-HOME screen (x `CX-6..CX+6`, three rows at `CY-118..CY-116`, so it
starts one pixel outside the bezel's r 117): inside the aperture, in the bezel
band, straddling the reading slot; three system colours, SELECTION on BASE,
geometry and never tint. `pen_rect` (81) draws in the FILL pen, so this could be
ONE op — it is written as three 13x1 boxes because that is the bar's own shape and
because `c_rect`'s coverage rule (it excludes the far edge) makes three 13x1 rows
exactly the same pixels as one 13x3, which the committed non-HOME hashes prove.
The three calls sit in one place, off one variable. It is drawn from INSIDE the
band, at the point it was always drawn — above the context arc, below the battery
arc — because hoisting it into its own verb must not reorder two overlapping
strokes, or a golden moves.

**TEXT IS NOW ON THE WIRE, AS INTENT — AND IT DRAWS NOTHING THERE.** The status
LINE (refusal, hint, clock) used to be the one thing in this band with no op
(`leafos.text-blit-on-wire`, "op 6 needs the font-resource machine"), and that
machine is the pin's `font_face` (0x84) plus `text` (0x06) and its additive
rotation row `text_angle` (0xC2), which the seam in
`src/text_raster.c` (`lk_text_draw_shadowed`, through the styled wrapper) now
emits: ONE text op per GLYPH RUN, chosen by that run's own `angle_bam16` and by
nothing else — `text` (0x06) when it is upright, `text_angle` (0xC2) when it is
not, carrying the angle in the table's own field order — plus ONE `font_face`
per segment naming font 1 / weight 400 / fallback 0xFF / "PP Neue Montreal". It
rides the sketch segment the frame already has — no new segment, no new arena
region, no new export — and no call site changed, so the band, the pages and the
radial labels state what they draw without knowing the wire exists.

**THE CORE KEEPS ITS MSDF FOR ITS OWN PIXELS.** The wire op is not how a glyph
reaches this panel: the sampler still renders every run from the bound atlas,
through `c_blit_a8`, exactly as before. The op is the same draw SAID, for a
mirror, a browser or a KDP transport.

**TWO OPCODES, TWO NAMED REFUSALS, AND THE PIXELS DO NOT MOVE.** The size field
is `em_q8 >> 8` on both ops (the runs here are 9..26, so never 1), and the
pinned executor refuses both BY NAME, counting the refusal and continuing the
frame (`ops_exec.c`): 0x06 because its size is not 1 — "the 6x8 face and every
streamed atlas have one size; scaled text has no engine verb" — and 0xC2 because
its `engine` is null — "the engine has no rotated-text verb: c_text draws upright
and this build does not rotate its glyph path, so a host-side consumer renders
it". So the frame's pixels are byte-identical to the frame before the seam, which
the gate proves by executing the segment into a copy of the canvas
(`text-wire-execute`, one arm per opcode): `ops_skipped` grows by the runs of
that opcode, `gfx_ops` and `touched_pixels` do not move. **A device that learns
scaled or rotated text would start DRAWING these ops, and that is a deliberate
re-baseline decided in that change** — never a quiet re-pin here. An em of 1 px
is refused at the emitter for 0x06, because that is the one size this build's
executor would paint; 0xC2 needs no such guard because no size of it draws.

**ROTATION IS NO LONGER A LOSS, AND THE ARENA IS THE ONLY ONE LEFT.** A rotated
run used to be counted and dropped; it is now one 0xC2 op carrying the run's own
BAM16 angle, so the tangential band lines and the polar labels are on the wire
like everything else. `lk_sketch_text_stats` carries `ops` (both opcodes) and
the one remaining `dropped`: a run that does not fit the 1,536 B sketch arena.
The segment is ONE CRC'd frame, so it cannot be flushed mid-picture to make
room, and the run is lost and counted — and the loss draws nothing, so it cannot
move a pixel either. Two further refusals are counted in the same field and are
unreachable with the layout as it stands (an em of 1 px, and a run the walk
cannot pair with its code point); they are counted rather than silenced so a
layout change that reaches either one is visible.

**THE FACE IS PER SEGMENT, NOT PER FRAME.** A segment inherits no state, so a
page that flushes mid-frame — HOME does, before its medallion — opens a SECOND
segment that declares the face again. That is a property of one frame rather
than of a page, and `text-wire-face` measures it on a two-segment frame: one
`font_face` in each.

**A BROWSER AND THE DEVICE MAY RESOLVE DIFFERENT FACES.** The wire carries the
family NAME (what the frame asked for); which face actually answers is the
reader's — the device has its system face, a browser has whatever it has installed
— so two mirrors of one frame can differ in glyph outlines while agreeing
completely about position, size and colour. That is the honest contract of a
font request, and it is why the family travels even though this build cannot
resolve it (`res_store` keeps the declaration and the executor draws with the
system face).

**What is still not on the wire, and why.** The wash, the art site and the scrim
stay canvas calls because they are the frame's backdrop and its z-order seam, not
band furniture. And one sentence of `src/draw.c`'s note
needs reading twice here: "no op is emitted and no flush runs on a screen without
a `draw`" stays true of the five legacy PASSES, which are gone and never reached a
sketch verb; the BAND was never one of the passes — it is this file — and it
emits ops for whatever calls it, because there is one implementation of it.

### The frame each page draws, and the gates on its face

Six pages, one shape: `draw` is the row's only frame slot, the page calls the
chrome verbs in the order its picture reads, and `lk_draw` brackets the single
call (reset, hook, flush, quantise). The six sequences and the gates each face
still carries:

| page | the sequence it owns | the gates on its face |
|---|---|---|
| HOME | wash → cover → twelve ring ops → **flush** → medallion → scrim → six labels + hub name → band | `layers[2].visible` **and** `menu_polar` own the ring, its labels AND the medallion |
| PLAYING | wash → cover → rim + medallion → scrim → dividers/glyphs/pip → **flush** → two text rows → band | `layers[0]` owns the face and its controls, `layers[1]` the text rows; the menu switch owns nothing |
| BROWSE | wash → cover → carousel face → scrim → band | `layers[2].visible` **and** `menu_polar` |
| PLAYLIST | wash → cover → list face → scrim → band | same two, same order |
| HISTORY | wash → cover → timeline face → scrim → band | same two, same order |
| SETTINGS | wash → cover → composer → scrim → name line → band | the same two gates, applied ONCE to both halves |

The gates are the deleted `lk_layer_menu` / `lk_layer_ctrl` refusals, kept in
that order and read once into one expression, so a half is either drawn once or
not at all. Off either, each of those four screens is the wash, the scrim and the
band — the frame the layer switches pinned before the port. The other three
passes (`gfx`, `ctrl`, `text`) are **not** gates a page forgot: a BROWSE,
PLAYLIST or HISTORY row names none of them and never did, so there is nothing for
them to draw, and `lk_layer_ind` is not a row hook at all.

**The flush is a z-order fact per page, not housekeeping.** HOME flushes the
ring's twelve ops before the scrim, because that is the point the ring becomes
pixels and the scrim composites OVER them. PLAYING closes the controls' segment
before the rows and the band, because a glyph or a pip left as an open op would
execute on top of the status band at the frame's end. BROWSE, PLAYLIST and
HISTORY take NO flush between the face and the scrim, and that is a fact about
those pages rather than an omission: their faces are immediate canvas paint
(`c_rect`, `c_line`, `lk_text_draw_styled`), so they open no segment that could
land out of order, and the frame's one segment is the band's, which closes inside
`lk_layer_ind`. SETTINGS takes none between its halves either: the composer
flushes its own ground before the art and its own disc before the pip, and the
name line is immediate paint. Whatever a page leaves open, `lk_draw` closes.

**HOME's medallion and ring cannot overlap** (the band is r 91..116, the
medallion r ≤ 90 including its 89..90 rim), so their order is free — it is stated
anyway, face then hub, because an unstated free order is one that drifts.

**The hook names carry the distinction between a picture and a frame.**
`lk_browse_page_draw`, `lk_playlist_page_draw`, `lk_history_page_draw` are the
FRAME; `lk_browse_draw`, `lk_playlist_draw`, `lk_history_draw` are the exported
PAINTERS the pages call. A row that named the painter would make an exported body
a row hook and the published signature a thing that can drift. SETTINGS' two
bodies are frozen the same way: `lk_settings_menu` is a call to
`lk_medallion_draw` and nothing else — the medallion IS the album-art surface, so
a stub with a bound cover still shows the record, and the screen chrome (back bar,
status, hint) lives in `lk_layer_ind`. Neither stub may invent an affordance the
router does not dispatch: no glyphs, no ring, no grid. `lk_settings_ctrl`
uppercases the registry row's own name (the table is lowercase vocabulary, case is
presentation) into a stack buffer, centred in the hub at the label step capped at
14 — the same cap the HOME hub keeps — and **draws only when the art is not
showing**, because the composer owns those pixels.

**SETTINGS is the row whose whole picture IS the scrim's position.** A stamped
scrim dims the composer it is about to change and never the label that names
it, which is what `INTERACTION.md` §4c says a scrim is for. Draw that name line
under the scrim and a stamped frame is a different picture: the ink lands over
the glyph run
instead of under it. `tests/test_settings_parity.c` has a state for exactly that
— a touched frame with NO art bound, the only state where the name line is drawn
at all, since `lk_settings_ctrl` early-returns while a 1:1 cover is bound — and it
measures the order rather than asserting it: painting the same shapes with the
name line under the scrim moves 461 pixels.

### HOME's ring: clock BAM into arc BAM, and the gap that came back

The ring is **kestrel's**, and its boundaries are DERIVED, never restated:
`kestrel_sector_angles` gives six centres at 60°, and `lk_kestrel_bounds` gives
the midpoint between consecutive centres — the same equidistant point
`kestrel_resolve` compares on a tap. So `edge[0]` is the wrap boundary
(settings | back) and `edge[i+1]` is the boundary between sectors `i` and `i+1`:
one list, six sectors, six separators, no second copy of the geometry.

**TWO FRAMES, ONE CONVERSION.** A kestrel angle is CLOCK BAM (0 = up, increasing
clockwise on the y-down panel: the unit vector is `(sin b, -cos b)`). An ARC
angle is PANEL BAM (0 = +x, increasing towards +y). They are the same rotation, a
quarter turn apart:

```
    arc = clock + 270 deg  (mod one turn)   ->   clock + 49152
```

which is arithmetic on the table's numbers, not a second table.

**THE BOUNDARY GAP IS BACK, and it is `RADIAL_OS.md` §10's `sp_rays` ornament.**
A thick stroked arc spans `a0..a1` **inclusive** at both ends and `arc` always
emits its far endpoint so a sweep lands on `a1` (`gyrfalcon` `prims_ring.c`
`c_arc_sweep`). With a wedge spanning `edge[i]..edge[i+1]` that meant the
boundary itself carried a full-thickness radial hairline of the SECTOR's own ink:
six bright spokes where §10 puts a 0.6° wash gap and a dim spike. The fix is the
ornament's own number, not a new one — each span is INSET by
`LK_RADIAL_GAP_HALF_BAM` (109 BAM = 0.6°) at both ends, so the wash shows through
as the gap exactly where the band fill's `lk_radial_in_gap` test leaves it, and
the separators are then drawn at the boundary in `lk_radial_spike_ink`, over both
neighbours' gaps. The wedge keeps its outer radius and its 26 px weight
(`RING_OUT - SLICE_IN + 1` = 116 - 91 + 1, the inclusive span of the annulus,
because `arc`'s thickness walks INWARD from the outer radius), so the slice
annulus below `LK_RADIAL_SLICE_IN` stays unpainted — which is what the band
fill's `r2 <= r_slice2` skip leaves. `tests/test_home_band_parity.c` is the
measurement: it runs `radial.c`'s reference walk (`lk_radial_band_fill`) and this
painter over the same model and diffs the frames.

**THE WEDGES ARE NOT A BAND FILL, and that is the design change.** The old face
walked the annulus one `c_point` per pixel through `lk_radial_band_fill`: a gap
at each boundary, a spike triangle over it, ~4,000 composites. A sector is now
ONE op — a thick stroked arc, which is what `arc` (76) draws: its thickness walks
inward from the outer radius at `LK_TURN/(8r)` angular steps, so weight
`OUT - IN + 1` is a gap-free annulus sector in the exact 8-bit ink
(`include/leafos/leafos_sketch.h`, "WHY fill/stroke CARRY THREE OPS"). A filled
sector is a thick STROKED arc; nothing here re-derives that.

**THE INK IS STILL ONE AUTHORITY.** Sectors take `lk_radial_sector_ink`
(selected = full accent, unselected = the slice dim) and separators
`lk_radial_spike_ink` (SELECTION at the spike dim) — the same two functions the
band fill and the nautilus grid paint from, at alpha 255 — and no palette literal
appears in the page. The kestrel tables and both ink functions stay `radial.c`'s
(`lk_kestrel_bounds`, `lk_kestrel_point`, `lk_radial_sector_ink`,
`lk_radial_spike_ink`): the page reads them and invents no second ink or angle
authority. Both inks are opaque exact RGB222 levels — the dimmed blend snapped
to its nearest level ((0,0,85) unselected, (0,85,85) spike, (85,170,255)
selected for the default token) — because a translucent ink composites over the
wash to a non-exact 888 (unselected (14,24,44), spike (30,53,96), and the
selected token (80,140,255) verbatim) and the Bayer pass checkers every one of
those, selected and unselected alike. Exact levels snap verbatim at either
dither setting. For a single composite they are the bytes the dither-0
writer already printed; the HOME wedge's repeated composites no longer
brighten a pixel, so wedge pixels that used to land on a brighter byte
flatten to the single-composite byte (the 8 HOME scene hashes move —
re-baselining them is outside this change). `tests/test_navbar_dither.c`
dumps the band and asserts one exact work colour and one frame byte per bucket.

**The twelve ops are ONE named function** (`lk_home_ring`) and not a block
inside the draw, so the parity test drives the code that ships instead of a second
spelling of the six `lk_wedge` calls. It emits ops and nothing else: no flush, no
immediate draw, no ordering decision — `lk_home_draw` owns both.

**The aperture edge carries NO outline.** There used to be a 1 px accent ring at
r 118 and it read as a border painted on the glass: the panel already ends at
r 120, so a lit ring 2 px inside it competes with the bezel ticks and the mask
edge instead of separating anything. The ring band marks the edge now, and
nothing draws in the rim.

**The labels are the table's, read tangentially.** Each sits at the band's mid
radius on its sector's centre, flipped by half a turn in the lower half by an
ANGLE comparison (the reading direction points into the left half exactly when
`cos < 0`, i.e. ang in `(16384, 49152)`) and never by a rounded cosine — the same
predicate `radial.c`'s `runs_backwards` used. The pen sits ON the baseline and
caps sit ABOVE it, so the baseline is `cap` on the glyph side of the anchor:
local `(0, cap)` rotated by the RUN angle. In clock terms the run angle is the
sector's centre itself (panel tangent = centre + a quarter turn + the y-down
frame's quarter turn = centre mod one turn). The vocabulary is
`kestrel_sector_names` verbatim, lowercase — case is the table's, not the
painter's. The selected sector reads BASE on the accent and every other label
reads TEXT, shadowed through the core's ring record (off by default,
byte-identical until armed). The hub's line keeps em capped at 14 so it never
outgrows the 92 px hub, and is drawn only when the art is not showing, the same
rule the old hub label kept.

### The status band's placement policy

**The band is a RING, because the panel is a disc.** The stub's coordinates were
unreachable: "battery shell x 200..224, y 8..18" and "clock row at (16, 8)" are
rectangle corners on a round panel, and (16,8) is 152 px from the centre against
an aperture of r = 120, so `gyrfalcon`'s round clip would have cropped both away.
The band lives where the geometry leaves room: r 116..117, INSIDE the bezel's 1 px
outline at 118 and OUTSIDE the item ticks at 106..111, so nothing competes with
the position ring. The rim (118..120) still paints nothing (`RADIAL_OS.md` §3).
Two pixels rather than one, because one was invisible on a 240 px panel at a 2.6x
aperture scale (owner report: "I can't see any icons you claimed you added") —
thickness is a WEIGHT, not a colour.

**The transient status line rides the item band's free arc, tangentially** —
mid radius, `LK_RADIAL_LABEL_CAP_Q8` cap, `lk_text_draw_styled` with an angle,
through `lk_status_band_pen` (`src/radial.c`), the sector labels' own
machinery. The media time is the exception: it is upright (angle 0) at
(`CX`, `CY + 50`), never through this pen. The angle
is per screen because the band's occupants differ, and it is exposed for the gates
(`lk_status_arc_bam`) rather than re-derived by them:

| screen | clock angle | the space it fits in |
|---|---|---|
| HOME | 17° (`LK_STATUS_HOME_BAM`) | the back/browse boundary gap — the two shortest labels, so the widest gap; clear of the boundary spike (30° ± ~2°) and both label edges. The only HOME band string is a refusal: the hint never arms on HOME and a refusal keeps the centre. The time sits at (`CX`, `CY + 50`), not on this arc |
| PLAYING | 65° (`LK_STATUS_PLAYING_BAM`) | the right quadrant between the diagonal divider (45°) and the next glyph (90°); clear of the top chevron and back bar (0°), both corner text rows, the bottom transport glyph and the liked pip |
| BROWSE, HISTORY, PLAYLIST, SETTINGS | 180° (`LK_STATUS_BOTTOM_BAM`) | the bottom arc: below the carousel (the medallion bottom edge is y 184; the shadow ellipse reaches y 198) and the row blocks (end y ~156 / ~136) and every title, above the bezel arcs (r 117) |

The line used to print axis-aligned across the hub (`CY + 22`) — over the
medallion art on HOME and PLAYING, through row 3 on HISTORY and PLAYLIST — and
moved out for exactly that reason.

**Transient vs persistent, and what gives.** A refusal and the hold hint EXPIRE
(`LK_REASON_TICKS` / `LK_HINT_TICKS`); the time does not. The persistent time
sits at its one upright slot (`CX`, `CY + 50`) on every screen, and it is
suppressed wherever a COVER owns the centre: the hub/medallion IS the album
(`lk_medallion_draw`) and a timestamp printed over the artwork is noise, not
status (and the cover suppresses it). A transient may
cover content only where there is truly no free arc: on HOME and PLAYING the
longest refusal ("SAVE UNREADABLE", 14 glyphs ≈ 39° of arc) fits no gap without
striking a sector word, a divider or a glyph, so there the refusal keeps the
centre (`CY + 22`, `lk_status_refusal_centre`) — a transient refusal over art
beats an invisible refusal. Everywhere else the bottom arc is empty, so the
refusal rides the band too and the centre stays clean on every screen with room.
The priority is by urgency, not preference: a REFUSAL, then the HOLD HINT, then
the TIME, one of them drawn. The hint is "BACK HIGH" — every character in the
test fixture's A..P + space set, so the gate can prove the line reaches pixels
instead of trusting it; HIGH means the top bezel, where back lives now that
long-press no longer navigates (2026-11-06).

**THE ONE TIME STRING: elapsed/total `X:XX/X:XX`, at (120, 170) upright, on
every screen.** The persistent line is the currently-playing time — elapsed
`MM:SS` `/` total `MM:SS`, with NO spaces, drawn by `lk_layer_ind`
(`src/screens/layout.c`) directly at (`CX`, `CY + 50`) = (120, 170), angle 0,
11 px, CENTRE, TEXT token — the same pen, em and align on HOME, PLAYING and
every other screen. It never goes through `lk_status_band_pen`: no polar
rotation, so the ring overlay reads upright. The refusal and the hint still
ride the band above; only the time left it. **Elapsed/total, not elapsed/remaining, by choice:** the total is the
element's own reported fact, the remainder is derived from it, and elapsed/total
is what PLAYING's row already printed, so the change is a unification rather
than a new convention. An UNKNOWN total renders `--:--` (`0:00/--:--` at rest),
never an invented `0:00` total. The string is hand-rolled, integer only, no
snprintf (the core has no libc), with minutes saturating at 99, so the longest
line is ever `99:59/99:59` (11 glyphs) and the arc budget cannot grow with the
track. What this REPLACES, and where each variant lived: the bare tick `mm:ss`
clock that used to ride this same band slot (`c->tick / tick_hz` — the wall
clock is gone from the draw path; the tick still drives the medallion and the
transient timers), and PLAYING's second copy in the bottom-right lobe
(`lk_playing_text_time` in `src/screens/playing/page.c`: `m:ss / m:ss` on a
translucent tab, label-small, LEFT, at (136,216)) — deleted, not moved, because
the band string carries the identical elapsed/total and `lk_playing_draw` calls
`lk_layer_ind`. There is no seek-% or progress-bar time row anywhere in
`src/screens/`: the seek itself is the row's declared arc
(`LK_ARC_SEEK` on PLAYING), which is a ring, not a string. **11 px is the
time's own row:** no type step is 11 (the steps are 9/12/13/16/22), so it stays
a literal pinned by `tests/style-allowlist.json` rather than being rounded to a
step.

**The play-state mark lives in the HUB.** It used to be a segment at 12 o'clock
on the bezel, which was wrong and invisible: the bezel paints one tick per item AT
the bisectors, and item 0's bisector for a two-sector ring IS 12 o'clock, so the
mark landed exactly on the selected tick and changed nothing measurable (531 px
of arc with and without it, measured). The hub is the band that owns "what is
happening" (`RADIAL_OS.md` §3) and it has room beside the clock: a 5x5 accent
square at `CX-22..CX-18` by `CY+19..CY+23`, present while playing. PLAYING is
exempt — its transport state is the bottom quadrant's own glyph (pause bars
against the play triangle), so a pip would be the same information twice.

**The battery is 12 o'clock COUNTER-clockwise**, `level/100` of a quarter turn,
at r 117, 2 px, SELECTION. Volume and battery run in opposite directions from the
same origin, which is what makes two arcs on one thin ring readable: they can
never overlap and each grows away from 12 o'clock while the value arc was capped
at a half turn.

- **It is drawn only where the row declares an arc** (`lk_screen_declares_arc`).
  It is the second caller of `c_arc` in this band and it used to be
  unconditional, which is why a row saying `arc = LK_ARC_NONE` still painted a
  quarter arc in the top-left — the same radius, weight and token as the phantom
  volume arc, which is what it read as. A row that owns no part of the ring owns
  none of it: the battery shares this annulus and has nowhere else to live, so it
  is skipped there. That is a declared fact and not a screen test.
- **An unknown level draws NOTHING.** The browser sends no `LK_EV_POWER`, so the
  level is unknown there, and a hollow quarter-arc placeholder used to be painted
  in its place — a gauge that merely "occupies its place" asserts a reading
  nobody has, and on the host it reads as a rendering bug rather than as an
  absence. The consequence, stated rather than discovered later: an unknown level
  is now pixel-identical to a KNOWN 0%, because a 0% value arc has a zero span
  and paints nothing either. Both mean "nothing to show", and it is measured
  rather than assumed (dev-host wasm: HOME, no `LK_EV_POWER` and `pct = 0` both
  hash `0x700c1ef800c435f5`).
- **It is painted FIRST, UNDER THE RING.** The order used to be value arc, bezel,
  battery, with the battery last "because the two overlap at 12 o'clock". They
  only ever touched there while the value arc was capped at a half turn; now that
  it spans the whole turn the two OVERLAP BY A QUARTER wherever the value is above
  75%, and a status overlay on top would cut a dim 90° notch out of a full ring —
  the ring looking broken at exactly the moment it is complete. The page's
  declared parameter is the ring and the battery is furniture on it, so the value
  paints over the battery and not the other way round. At 0 the battery is fully
  visible, and it stays visible under a mid-range ring because the two occupy
  opposite ends of the annulus.
- **A "counter-clockwise" arc is two angles in ascending order.** `lk_arc`
  SWEEPS FORWARD from `ang0` to `ang1` (`prims_ring.c`: the base is `ang0` mod a
  turn and the span is `(ang1 - ang0)` mod a turn), so the smaller angle goes
  first. Passing `(SLOT, SLOT - span)` draws `TURN - span` — a 270° sweep for a
  full battery instead of 90°: measured, then fixed.
- **The charging stub is the frame's ONE `lk_line`** (op 5), a second inner
  stub at 12 o'clock in the same token and width — a weight difference, not a
  fourth colour. That op is COLOUR-BEARING and has no alpha field, so the stub is
  the one chrome pixel that does not carry the pen's exact triple
  (`leafos_sketch.h`, `lk_line`). An `arc` is not a substitute: this is a
  straight two-point run, not a sweep on a ring, and the wire has no pen-fed line
  to pair with `lk_stroke`.

**The value arc is whatever the row's `arc` declares** — HOME volume, PLAYING
seek, BROWSE nothing, because the centred cover already IS the position display and a
second progress arc there would be the same information twice in a band with no
room for it.

- **The span is the RING, not half of it:** `LK_TURN * param / 255`, so 255
  closes the ring and 128 fills exactly half. It was `/(255 * 2)`, a half-turn
  gauge, and the visible result was a ring that stopped at 6 o'clock at the top of
  the range and could never close — HOME at volume 255 swept 32768 BAM = 180.0°
  and the other 32768 BAM of range did not exist. **Nothing clipped it and
  nothing painted over it: the divisor computed the missing half away.** Measured
  on the wasm module (the artefact the browser and the device run), committed
  against rebuilt, same log, 240x240 RGB222: volume 255 went from 12 o'clock →
  6 o'clock (90.0° rim ink) to 12 → 12 (359.99°, all 24 buckets); volume 128 from
  12 → 3 (90.35°) to 12 → 6 (180.71°). The half turn had a reason — it kept the
  arc clear of the battery's quarter turn on the other side of 12 o'clock — and
  the cost was HALF THE GAUGE. The fix keeps both indicators and gives the range
  back: battery first, value ring over it, one annulus, no notch.
- **ONE BAM LESS THAN A WHOLE TURN, so "full" is a CLOSED ring and not an empty
  one.** `arc` takes `(ang0, ang1)` and sweeps `(ang1 - ang0)` MOD a turn, so
  `SLOT + LK_TURN` at param 255 would wrap to a span of ZERO and a full-volume
  ring would silently disappear — the worse half of the same bug. 65535 lights
  all 360° the rasteriser can reach and leaves the seam sub-pixel.
- **Three colours, no exception:** the arcs and the play mark are the SELECTION
  token, the clock is the TEXT token, and the ground is whatever is already there.
  Nothing in this layer blends. A call site passes a palette ROLE's alpha
  (`LEAFOS_STYLE_*_ALPHA`), never a bare number, for the concepts the roles name —
  ink, ground, accent, accent-dim; what has no role keeps its literal and is
  pinned by `tests/style-allowlist.json` instead of being rounded to one. (The
  hint's dim 128 is a WEIGHT, not a fourth colour — the same rule the bezel's
  unselected ticks already use.)

**The band's seam is the flush at the end of `lk_layer_ind`.** Every shape above
is a sketch op, so closing the segment there executes them exactly where the
canvas calls they replaced executed: after the status line, after the face and
the scrim, before the frame is quantised. That is why the six screens' frames are
byte-identical across the hoist, and why it is a seam rather than housekeeping —
the sketch header says the flush is the caller's, and the band is the caller here.
A band with nothing to draw (no declared arc, an unknown battery, no charging, no
pip, HOME's absent bezel) closes and does not execute: the empty-segment rule in
`src/sketch.c` makes that free.

**The one fact the page table cannot declare**, and so the one place a screen id
survives: there is no RING capability, so HOME's item ring — the one a legacy
addressless tap indexes by sector — stays keyed by screen id in `src/input.c` and
`src/tick.c`. That is a gap in the declaration, not in `screens/layout.h`;
adding the bit is a change to the table.

## Why this exists — the measured cost of the old shape

Counted in the tree before this architecture, not estimated:

- **43 decisions on `c->screen`** in four files that are not a screen unit:
  19 `layers.c`, 19 `input.c`, 2 `tick.c`, 1 `draw.c`, plus 2 in `screens.c`.
  By kind: 22 page-dispatch, 20 capability-query, 1 guard. **Only 4 behind a
  named predicate.** A seventh screen needed six edits.
- **Six implementations of "this screen names itself"**: three centred hub copies
  (`layers.c` `home_hub_label`, `stub_name`, `radial.c` `band_hub_label`) and three
  left-lobe copies (`lk_playing_text_state`, `screens_playlist.c` `pl_title`,
  `screens_history.c`'s draw), and **BROWSE had none**.
- **Three disagreeing answers about the medallion**: the engine's
  `kestrel_screen_has_medallion()` says one screen, the renderer drew it on three,
  `draw.c`'s table said none, and the engine function had **zero adopters**.
- **Two disagreeing answers about wedges**: the renderer said PLAYING only, the
  input path said every screen except HOME and BROWSE — so SETTINGS was live
  transport while drawing nothing.
- **A volume arc on four screens that should not show one**, because
  `param` defaulted to the volume and the gate was only `param > 0`.
- **One cursor field with three meanings**, decoded by none of them in the shared
  readback.

Each of those is a question the page could have answered about itself. That is the
architecture argument, and it is why the migration below moves the answers into
the page rather than tidying the switches.

## The migration, in steps — numbered the queue's way

Never a rewrite. The numbers below are `queue.json`'s items, so a step can be
dispatched by name: `leafos.screen-table`, `leafos.screen-layout-hoist`,
`leafos.screen-caps`, `leafos.screen-input-caps`. Three of them are refactors:
they end with `./scripts/gate.sh` green and every committed frame hash unmoved,
and if one of them needs a re-baseline it was not a refactor. Step 3 is the one
step where pixels are MEANT to move, and it says which and why.

1. **The table, over the existing functions.** The five hooks pointed at the
   functions that already exist (`home_ring_face`, `lk_browse_draw`, …).
   `lk_layer_*` keep their bodies and read the table instead of switching. No
   pixel may move; this step only replaces the *decisions*. (It landed with the
   table emitted from a JSON declaration; the rows are C now — see "Why the table
   is C and not generated" — and the rows themselves are unmoved.)
2. **Hoist the layout.** Move wash, cover, scrim, bezel and status band into
   `screens/layout.c` and delete them from `lk_draw` and `lk_layer_ind`. Still
   byte-identical. The bodies travelled verbatim and the ORDER did not travel
   with them — `lk_draw` still sequenced the passes, because the page hooks run
   between them and the scrim's position is an interaction decision — and the
   provenance table that `screens/layout.c`'s header carried for this step (which
   block came out of which function, at which line of the commit before the move)
   lived there only until the deletion landed and the line numbers stopped
   meaning anything. What the step left behind is the argument, not the
   archaeology: "The chrome, verb by verb", below. The one piece of
   `src/layers.c` that travelled as a COPY rather than a move is the palette
   reader `tok`, and the reason is `src/layers.c`'s own: exporting it would put a
   renderer internal on the library surface for a four-line struct fill.
3. **Capabilities get names.** `caps`, `arc` and `param` are declared in the
   rows of `src/screens/table.h`, so medallion, wedge band and parameter
   presence are each answered once instead of decided inline (three answers for
   the medallion, two for the wedges, and a parameter that is a DEFAULT rather
   than a capability).

   **IT LANDS IN TWO HALVES, AND THE FIRST HAS ALREADY LANDED WITHOUT MOVING A
   PIXEL.** The declaration half is in the table and nothing reads it yet
   (`lk_screen_page`'s `caps`/`arc`/`param`, and the section above naming the
   value each row carries and the code it was read from); every frame hash is
   unmoved, which is what proves it was a declaration. The wiring half is the
   one that MOVES PIXELS, BY DESIGN: the phantom volume arc that four screens
   paint because `param` starts at `c->volume` and is guarded only by `param > 0`
   (`src/screens/layout.c:551-553`, `lk_layer_ind`) goes out with it, so the frames it
   touched are re-baselined in the same change that names that reason — never to
   make a red run green. Do not re-baseline a frame while landing a declaration.
4. **Delete the switches in `input.c` and `tick.c`**, reading `param`/`caps` from
   the page instead. This is where the interaction bugs die: the arc follows
   `arc`, the medallion follows `caps`, and `kestrel_screen_has_medallion` — which
   exists in the pin, `third_party/kin-engines/kestrel/include/kestrel/kestrel.h`,
   with zero adopters in leafOS — gets its first adopter or is deleted as wrong.
   It changes what a tap resolves to, not what the frame paints.

Two pieces of the migration are NOT queue-numbered, because the queue carries no
item for them:

- **Move one page at a time** into `screens/<name>/page.c` — a pure move, one
  screen per change, gate green each time and every frame hash unmoved. It can
  run any time after step 1, since the table already names the hooks. (The
  table's own header used to call this "step 3": that is the old numbering, and
  under the queue's numbering it is this item.)

  **IT IS FINISHED: six of six ported, and THE DELETION LANDED.** HOME, PLAYING,
  BROWSE, PLAYLIST, HISTORY and SETTINGS each name a whole-frame hook. The
  SETTINGS port emptied the legacy column list; `leafos.screens-last-legacy-pass`
  was the commit after it, a deletion with its own gate and not a seventh port:
  it removed the four `lk_layer_*` routing functions (`lk_layer_gfx`,
  `lk_layer_text`, `lk_layer_menu`, `lk_layer_ctrl`) from `src/layers.c` and from
  `include/leafos/leafos_core.h`, the `gfx`/`menu`/`ctrl`/`text` columns and the
  `face` field from `lk_screen_page`, the `LK_PAGE_FACE_*` enum and the
  `lk_page_face` typedef, `lk_playing_gfx`/`lk_playing_ctrl`/`lk_playing_text`
  from `src/screens/playing/page.c`, and `lk_draw`'s five-pass `else` arm. So a
  row can never name a pass that no longer exists, and the five parity rows
  became FRAME PINS holding the numbers their comparisons proved.
- **The cursor** (one int, three meanings) was the last one and needed its own
  decision: either the page owns its cursor readback, or the encodings are
  unified. **It landed on the readback**, and the section above, 'The cursor:
  the page owns the readback, the encodings do not move', is the record: the
  `cursor` slot in `lk_screen_page`, one function per page in the unit
  that writes that page's encoding, `lk_screen_cursor` as the seam and
  `lk_selection` as its reader. Nothing was re-encoded, no field was added, and
  the gate's frame hashes, the save blob and `sizeof(lk_core)` are unmoved. It is
  the only slot besides `draw` that a row names besides `ind` (which is NULL on
  every row): `cursor` is asked, `draw` is called.

## What must not move

- the `LK_SCREEN_*` numbering (wire-visible)
- the three encodings of `c->selection`: HOME's ring sector, BROWSE's
  `row * LK_BROWSE_COLS + col`, and PLAYLIST's two panes packed into one int
  (a readback that needs to unpack it, or a field to hold a decoded pane, is a
  different change with a save-blob consequence)
- any committed frame hash, and now the FRAME PINS the parity rows became: the
  RGB222 panel hash, the RGB888 work-buffer digest, `gfx_ops`, `touched_pixels`
  and `cycles_est` for every state of every screen
  (`tests/test_*_parity.c`). Byte-identity is the gate for every refactor step
  above; step 3 re-baselines the frames it is meant to change, and names them —
  a pin is re-baselined only by a change that says which pixels it means to move
- the INTERACTION ORDER as a PAGE fact: the scrim sits between the page's face and
  its controls (`INTERACTION.md` §4c) because the page calls the layout's verbs in
  that order, and `tests/test_settings_parity.c` measures the position rather than
  trusting it
- integer-only, allocation-free, no clock in the draw path (`AGENTS.md` §2)

## The design-goldens switch: one environment variable, ctest's and node's own skip counts

While the composition is being redesigned the pins that hold its PIXELS are
what churn, and re-baselining them is a deliberate act in the commit that shows
what moved. `LEAFOS_DESIGN_GOLDENS` is the one switch that excuses them. It is
**opt-in**: unset, empty, or any value outside `1,true,yes,on` is the enforced
behaviour — exactly what every gate did before the switch existed — and the
tokens are the same in all five C test binaries and in `tests/leafos.test.mjs`.
Nothing was deleted to make room for it: each pin moved to where its runner can
count a skip, and every property beside it stays where it was.

**How a skip is made visible (the part the first attempt got wrong).** Both
runners have a skip primitive of their own, and both of them COUNT it:

- ctest — the pins are their own rows, and `SKIP_RETURN_CODE 77` is on each
  (`CMakeLists.txt`). Switched on, the binary returns 77, ctest records the row
  `***Skipped` and prints, WITHOUT `-V`, `The following tests did not run:` with
  the row names.
- node — the pins are their own `test(...)` calls with `{ skip: DESIGN_SKIP }`
  (`tests/leafos.test.mjs`), so node prints one `﹣ <name>` per skipped pin and
  `ℹ skipped N` in its own summary.

A `printf` from inside a PASSING test is discarded by ctest unless `-V`, and
that is why the previous attempt was invisible. Nothing here prints a count.

**The gate says it in one line.** `scripts/gate.sh` runs ctest (with
`--output-junit`) and then `node --test tests/*.test.mjs`, adds the two
runners' OWN skipped counts, and prints:

```
DESIGN MODE: 16 design golden(s) SKIPPED — green does not mean verified
```

With the switch unset the same line prints `0`, and a non-zero count there
FAILS the gate: an excused pin nobody asked to excuse. The count is never a
hand-kept list.

### What the switch may excuse — the DESIGN goldens

| row / test | pin | where |
|---|---|---|
| `golden-frames-core` | 10 core + 4 polar unbound scene hashes | `tests/test_core.c:261`, `:275` |
| ″ | bound PLAYING / PAUSED frames | `tests/test_core.c:1656`, `:1668` |
| `frame-golden-home-clock` | HOME + clock frame | `tests/test_frame_golden.c:342` |
| `frame-golden-playing-refusal` | PLAYING + refusal frame | `tests/test_frame_golden.c:343` |
| `radial-cover-hub` | the medallion rim's exact r 89..90 geometry | `tests/test_radial.c:1287` |
| `radial-armed-flash-golden` | armed-flash frame | `tests/test_radial.c:1822` |
| `radial-shadow-off-golden` | five polar label frames | `tests/test_radial.c:2699` |
| `status-band-label-pin` | HOME composed with the six sector words | `tests/test_layers.c:625` |
| `pack-no-mount-golden` | unmounted BROWSE + PLAYING frames | `tests/test_pack_bind.c:106`, `:107` |
| `pack-medallion`, `pack-medallion-fallback` | the decoded medallion frames | `tests/test_pack_bind.c:1008`, `:1095` |
| `pack-mounted-frames` | a mounted pack's BROWSE + PLAYING frames | `tests/test_pack_bind.c:1218`, `:1219` |
| node `native runner scenes: the 14 committed frames are pinned` | the 14 scene hashes | `tests/leafos.test.mjs:428`, `:195` |
| node `text-playing: unbound PLAYING is the committed frame` | unbound PLAYING | `tests/leafos.test.mjs:2121` |
| node `text-playing: the bound PLAYING and PAUSED frames are pinned` | `TEXT_BOUND_NOWPLAY` / `_PAUSED` | `tests/leafos.test.mjs:2128` |
| node `text-playing: the scrub frames carry the rows too` | `TEXT_BOUND_CD_HOVER` / `_CD_SPIN` | `tests/leafos.test.mjs:2180` |
| node `history fixture: the committed image is the locked sha256` | the committed image's sha256 | `tests/leafos.test.mjs:2530` |

### What it may never excuse — CORRECTNESS, enforced in every mode

These rows carry no `SKIP_RETURN_CODE` and never read the variable, and where a
pin shared a binary with them the binary was split in two (`core-gate` vs
`golden-frames-core`, `status-band-placement` vs `status-band-label-pin`)
rather than excusing the whole file:

- wasm parity and byte drift — `tests/leafos-wasm-parity.test.mjs` (the
  committed `dist/leafos-core.wasm` against a fresh build), and the
  native-vs-wasm comparisons in `tests/leafos.test.mjs`;
- the pin / op-surface record — `tests/leafos-op-surface.test.mjs`, run as its
  own gate step;
- pack integrity — `pack-mount`, `pack-refusals`, `pack-tiles`,
  `pack-tile-fallback`, `pack-reach`, `pack-remount` (`tests/test_pack_bind.c`);
- the work counts — `radial-budget`, `radial-scroll-budget`, and the scroll
  rows' tick counts (`tests/test_radial.c`);
- the glyph pins — `TEXT_GOLDEN_HASH`, `RASTER_FRAME`, `RASTER_SHADOW_FRAME`,
  and the `text-run-*` / `text-raster-*` / `text-shadow-*` rows: they pin a
  component's own output, which a composition change does not move;
- every PROPERTY stated next to a pin: the aperture, the flush edge, the rim's
  bucket count, `textAnalyseDiff`'s band/hub/tab partition, the `notEqual`
  "ink appears" checks, the D5 determinism `memcmp`, the two `--gate status`
  holders above, and ctest's `math-gate`, `pen-gate`, `status-band-clock`,
  `status-band-placement` and the rest of the property rows.

### What a design change still owes

Green under the switch is NOT a verified green, and it is not a design change:
a pixel change also moves `dist/leafos-core.wasm`, so the artefact must be
re-published (`scripts/build-leafos-wasm.mjs`, then `npm run pin` — AGENTS.md
§3: the pin is derived, never hand-edited) or the byte-drift gate stays red,
and the pins excused here must be re-baselined by the commit that shows what
moved.
