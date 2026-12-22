# API — the sketch language, stolen from p5 where p5 is right

The contract for what a sketch author writes. It is deliberately shaped like p5.js,
and the shapes are named below with the file to read if you disagree. Where p5's
answer does not survive contact with a fixed-memory device, this file says so and
says what replaces it — an honest refusal, not a silent difference.

Read with `SCREEN.md` (one layout, one page per screen). That file owns *where* a
screen lives; this one owns *what you write inside it*.

## The one thing to steal first

p5 has no Screens. What it has, and what this file is about, is an **object model**:
a small handle over a buffer you can modify in place, with methods that take the
object and return the object mutated. That is the whole of `p5.Image`
(`src/image/p5.Image.js`):

```js
class Image {
  constructor(width, height) { this.width…; this.height…; this.pixels = []; }
  loadPixels()            { /* fill this.pixels from the backing store  */ }
  updatePixels(x, y, w, h){ /* commit ONLY that rectangle back           */ }
  get(x, y)      { return [r, g, b, a]; }   /* one pixel  */
  set(x, y, c)               { /* write one pixel into this.pixels */ }
  get(x, y, w, h){ return new Image(…) }    /* a REGION — allocates   */
  resize(w, h) · copy(…) · mask(…) · filter(…) · blend(…)
}
```

Three properties of that design are why it is worth copying:

1. **The handle is not the pixels.** `width`/`height`/format describe a buffer the
   object borrows. Copying the handle is cheap; the bytes never move.
2. **Mutation is in place, and the mutator is the object.** You do not build a new
   image to change one; you call a method on the one you have.
3. **Region discipline is explicit.** `updatePixels(x,y,w,h)` exists because
   committing a rectangle is the difference between fast and unusable. p5 makes
   you say which rectangle, and the docs say why.

## The leafOS translation

C has no classes, so "methods" become functions taking the handle by pointer, and
the pure ones take it by value. That is the whole translation; the *shape* is p5's.

```c
typedef struct {
  uint16_t      w, h;
  uint8_t       format;   /* LK_FMT_RGB444 | LK_FMT_RGB222 | LK_FMT_RGB888 */
  uint16_t      stride;   /* bytes per row — the source may be padded      */
  const uint8_t *px;      /* BORROWED. never owned, never freed, never copied */
} lk_image;
```

| p5 | leafOS | why |
|---|---|---|
| `createImage(w,h)` | `lk_image_new(buf, w, h, fmt)` — **the caller owns the buffer** | no allocation after init (`AGENTS.md` §2) |
| `img.width`, `img.pixels` | `img.w`, `img.px` | fields are the interface; no accessor ceremony |
| `img.loadPixels()` | nothing — the buffer *is* the pixels | there is no canvas read-back to pay for |
| `img.updatePixels(x,y,w,h)` | `lk_image_touch(img, x, y, w, h)` marks dirty lines | the canvas already tracks dirty lines; this is the same idea, named |
| `img.get(x,y)` → `[r,g,b,a]` | `lk_rgba c = lk_image_at(img, x, y)` | by value, one pixel, no array |
| `img.set(x,y,c)` | `lk_image_put(writable, x, y, c)` | same, in place |
| `img.get(x,y,w,h)` → new Image | `lk_image_region(dst, src, …)` — **you supply dst** | the p5 version allocates; ours cannot |
| `image(img, x, y)` | `lk_image_draw(canvas, img, x, y, opacity)` | p5's global draw call |
| `img.resize(w,h)` | `lk_image_draw(..., dst_rect)` — the draw scales | resizing a handle would need a second buffer |
| `img.filter(F)` | **refused** | a filter is a per-pixel pass over a buffer we do not own; if wanted it is a `lk_image_filter(dst, src, F)` with an explicit destination |
| `_modified` | `img.rev` — bumped by `lk_image_put`/`touch` | invalidation without a GL texture to upload |

**Chaining is NOT copied.** `v.add(w).mult(2)` needs a return-by-reference idiom C
does not have, and the workspace already learned that lesson in `lk_vec2`: provide
a by-value pure form (`lk_vec2_add(a, b)`) and, where mutation reads better, a
by-pointer form with an explicit name (`lk_vec2_add_to(&a, b)`). Chaining is
syntax sugar; the mutation model is the substance, and we take the substance.

**`p5.Graphics` is NOT copied yet.** An offscreen render target is a real gap, and
inventing one before a screen needs it would be the "unused primitive is dead code"
mistake this workspace made three times in one session.

## The rest of the p5 object set

| p5 | leafOS | state |
|---|---|---|
| `p5.Vector` | `lk_vec2` | **exists** (`leafos_vec2.h`), composes from `lk_math` |
| `p5.Color` | `lk_rgba`, `lk_cpaint` | **exists**; `lk_hsb` for the HSB modes |
| `p5.Image` | `lk_image` | **missing — this file is its contract** |
| `p5.Font` | the `font_face` op + `lk_text_draw_styled` | exists; a face is bound, not loaded at draw time |
| `p5.Table` | the pack (pica rows) | exists as the pack reader; not exposed as a sketch type |
| `p5.Element`, `p5.MediaElement` | **refused** | no DOM, no network (`SCREEN.md`, `AGENTS.md` §2) |
| `p5.Framebuffer`, `p5.Shader` | **refused** | no GPU |

## The sketch language

One prefix, p5's names, p5's semantics. The pen is state; the draws consume it.

**THE RENAME HAS HAPPENED WHERE A PAGE CAN REACH IT** — the rule below said it
would ride the page migration, and HOME's `draw()` is that migration
(`SCREEN.md`, 'the interface, one struct'). What exists today, with the pen
IMPLICIT (the page is handed the core, and the pen is the core's):

```c
/* state — p5 names, one prefix, no exceptions. The alpha rides fill/stroke:
 * the wire has ONE pen alpha, so `lk_fill(ink)`/`lk_stroke(ink, w)` emit it
 * from the ink they are given (an alpha-0 ink draws nothing, as p5 would). */
lk_fill(c, rgba)      lk_no_fill(c)
lk_stroke(c, rgba, weight)   lk_no_stroke(c)

/* draws */
lk_ring(c, cx,cy,r)             /* the full sweep, in the pen's stroke */
lk_arc(c, cx,cy,r,a0,a1)        /* an arc; a0 == a1 is exactly one spoke */
lk_wedge(c, cx,cy,r,w,a0,a1,ink)/* p5 arc(PIE): a filled sector, ONE op     */
lk_ellipse(c, cx,cy,rx,ry)      /* in the pen's fill                        */
lk_polygon(c, pts,n)            /* ONE op, one vertex blob                  */

/* the frame */
lk_sketch_flush(c)              /* close the segment and execute it         */
lk_sketch_frame(c, &len)        /* the last closed frame: the mirror surface */
```

### text is INTENT on the wire — you do not call this, `lk_text_draw*` does

Text was the one thing a page drew that no mirror could see. It does not get a
p5 verb (there is still no `lk_text`: a draw is `lk_text_draw_styled` /
`lk_text_draw_shadowed`, which take the style and shadow records they need, and
the SAMPLER still paints the pixels from the bound MSDF atlas). What text gets is
a WIRE, emitted from that one façade so every existing call site — every page,
the radial labels, the layout's band — states its runs without changing:

```c
/* one text op per GLYPH RUN — `text` (KDP 0xD0: i16 x,y · u16 angle_bam16,
 * em_q8 · u8 font,align,n · i16 tracking_q8,word_q8 · u8 flags · blob utf8),
 * one 12-byte `text_shadow` (0xD5) STATE op when armed, plus one `font_face`
 * (0x84) PER SEGMENT */
lk_sketch_text(c, x, y, size, colour, utf8, n)   /* one upright legacy run   */
lk_sketch_text_angle(c, x, y, size, colour, angle_bam16, utf8, n)
                                                 /* one rotated legacy run   */
lk_sketch_text_p5(c, utf8, x, y, em_q8, n, angle_bam16, align, tracking_q8,
                  word_q8, flags, colour)        /* the full v7 scalar door  */
lk_sketch_text_lost(c, dropped)                  /* the one counted loss     */
lk_sketch_text_stats_get(c, &stats)              /* ops / dropped / face     */
lk_sketch_text_reset(c)                          /* lk_draw's frame bracket  */
```

Wire v8 adds one canvas-state pair beside the run: `lk_sketch_transform(c,
matrix36)` emits `transform` (0x43) from a row-major 16.16 3x3 blob (nine words,
third row `{0,0,ONE}`), and `lk_sketch_transform_reset(c)` emits `transform_reset`
(0x44). The guest composes the matrix in AS and crosses exactly 36 bytes; the
door refuses any other length, and the executor names every map Sepia cannot
represent (shear, mirror, non-uniform scale, singular). The matrix moves text
anchors and glyph origins in Q16 and composes its table-recovered BAM16 angle
and uniform scale into the run, so a rotated label needs no host-side trig.
The p5 semantic layer sits ABOVE this transport: `Graphics` and the five C
sketch verbs (`lk_sketch_translate`, `_rotate`, `_scale`, `_shear`,
`_reset_matrix`) compose one 2x3 Q16 matrix in call order and emit one state op
per change, with no ABI or wire change and no second core mirror. `lk_sketch_text_width`
answers a run's measured Q16 width from the bound face's real advances and kern
pairs; it refuses when no face is bound rather than guessing a width.

`Graphics.textLetters(utf8, x, y, styles)` is DECORATIVE per-character art:
six i32 words per letter (em, faceRGBA, bandRGBA, bandWeight, dx, dy), one text
run per UTF-8 scalar, no kerning or shaping. `g.text()` remains the typographic
path.

The text seam appends to the sketch segment that is already open — no new
segment, no second buffer and no new arena region; the two transform doors
above are the only export addition, and `lk_sketch_frame` already answers their
bytes. `leafos_sketch.h`, "text on the wire", is the
contract; `tests/test_text_wire.c` is the judge.

Three facts make it safe, and each is a rule rather than a hope:

1. **THE RUN CARRIES ITS OWN ANGLE AND TRUE Q8 EM.** At wire v7 every run takes
   the ONE `text` (0xD0) row: angle is BAM16, `em_q8` is a real Q8 u16, and
   `align`, `tracking_q8`, `word_q8` and `flags` (bit 0 trim-left, bit 1
   no-optical) travel in the same 16 fixed bytes before the blob. The legacy
   whole-pixel size is scaled to Q8 by the producer; the p5 door takes `em_q8`
   directly and refuses 0, >65535 and undefined flag bits by name. Face ink is
   `style.fill`, the band is `style.text`, and `text_shadow` (0xD5) is 12 bytes
   of STATE — off by default and saved by push/pop/frame unwind.
2. **ROTATION IS NOT A LOSS; THE ARENA IS THE ONLY ONE.** A rotated run is the
   same 0xD0 op with a nonzero angle. `lk_sketch_text_stats` therefore has no
   rotation counter: it carries `ops` and the one remaining `dropped` — a run
   that does not fit the sketch arena. The segment is one CRC'd frame and
   cannot be flushed mid-picture, so that run is lost and counted, and the
   loss draws nothing either.
3. **THE FACE IS A REQUEST, DECLARED PER SEGMENT.** `font_face` (0x84) declares
   font 1, weight 400, fallback 0xFF and the family “PP Neue Montreal” once per
   segment — not once per frame, because a segment inherits no state and a page
   that flushes mid-frame (HOME, before its medallion) opens a second one that
   declares it again. Which face answers is the READER's: a device resolves its
   system face, a browser resolves what it has installed, so two mirrors of one
   frame can differ in outlines while agreeing about position, size and colour.

`include/leafos/leafos_sketch.h` is that contract, one line per verb with the
opcode it appends and what it costs. **A filled sector is a thick STROKED arc**,
not a new op and not a polygon: `arc` consumes the pen's stroke colour and
weight, and its thickness walks inward at `LK_TURN/(8r)` angular steps, so
weight `out - in + 1` is a gap-free annulus sector in one op, in the exact 8-bit
ink (no RGB565 shift, no vertex budget, no new wire opcode).

`lk_circle` / `lk_box` (the pin's `pen_disc`/`pen_rect`, ops 82/81) and `lk_line`
(5) landed WITH their first consumers — the medallion's ground and the status
band's chrome — which is the rule this file keeps: a verb lands when a picture
calls it (`leafos_sketch.h`, "a verb lands with its first consumer").

NOT THERE YET, for the same reason: `lk_triangle`, `lk_curve`, `lk_image_draw`
and a C-side `lk_push`/`lk_pop` transform mirror — the pin's `transform` op is
canvas state scoped by the executor, and a second mirror in the core would be
the second vocabulary this layer refuses to own. The five p5 transform doors
landed instead as composers over the caller's matrix (AS façade and
`lk_sketch_*`), because that is the layer a page actually calls.

`lk_pen_*` remains the vocabulary UNDERNEATH (`leafos_pen.h`), unchanged and
public: `lk_*` is a two-line wrapper over it for the verbs above, not a second
implementation. A verb that emitted an op the pen kit does not emit would mean
the wrapper was doing something the wire does not.

## What a page receives

Not a pen and not a canvas: a typed `World` view and the `Graphics` facade.
The page implements `drawLayer(g, world, tick, layer)`
(`src/pages/interface.ts`) and reads the same facts the host reads through the
generated state reader (`src/generated/state.generated.ts`).

Inside that call the page draws the content assigned to one layer slot in
`src/layers.ts`. Its ops go through the one facade, so a page cannot invent a
second pen and disagree with the frame. The shared chrome verbs (wash, cover
site, scrim) are called by the page in the order its picture needs; the
retired pass list and its layer-body names are history, not a draw path.

## The state channel: what a page READS

A page draws from facts, not from a copy of them. The core emits the pin's
`state_core` record (the table's opcode, `0xCD` in v5) into its arena in every
tick, including ids 16..20 as its observed nav input (the radius lets AS choose
its own zone), then the core-owned `motion_state` (`0xCF`). The shell appends
`state_host` (`0xCB`) BETWEEN them; all three are TLV records — repeated
`(id u8, width u8, value[width])` — so a reader skips an id it does not know by
that id's declared width, a field appended later is non-breaking, and AS
resolves page targets from the nav fields through `lk_wasm_screen_req`, and
SETTINGS reads and writes the typed settings registry through `settingGet` /
`settingSet` (`lk_wasm_setting_get` / `lk_wasm_setting_set`)
(ABI 524374, version 8: 86 doors = 79 core imports + 7 host helpers).

The AS guest authors its own typed state in `src/world_author.ts` and sends
those bytes back through the one guest→host door `worldAuthored`
(`lk_wasm_world_authored(ptr, len, present)`). The host copies that TLV+CRC
record verbatim; it does not re-encode it or keep a second copy of the store.

The lane order is `state_core` → `state_host` → `motion_state`. A motion lane
holds one 17-field record per active registry slot plus one transition
pseudo-slot (`motion_slot` 255); `transition_prog_q16` is the core's honest
`c->tr.prog_q16` readback, not a paint command. The shell's append preserves
the motion bytes, and an old reader that knows only the first two lanes walks
them exactly as before.

| door | what it answers |
|---|---|
| `lk_wasm_state_ptr` | the channel's linear-memory offset (arena-carved) |
| `lk_wasm_state_len` | bytes PRESENT this tick: the core lane, plus the shell's |
| `lk_wasm_state_core_len` | the core lane's own bytes — the offset the shell appends at |
| `lk_wasm_state_host(ptr, len)` | the shell's append: validates the walk, inserts it before motion, returns the new total, or `LK_STATE_REFUSED` / `_MALFORMED` / `_FULL` |

The shell's lane cannot reach either core-owned half: the append writes at
`lk_wasm_state_core_len()`, moves the motion bytes after its record and refuses
a source that overlaps the channel. The next tick clears the shell's lane and
rebuilds the core's and motion lanes — so a record never outlives the state it
describes, and the shell appends once per tick, after the tick.

### Motion, owned by the core

`include/leafos/leafos_motion.h` names the two-slot registry: `lk_motion_init`,
`lk_motion_tick`, `lk_motion_to(slot, to_q16, duration_ticks, curve)`,
`lk_motion_spring(slot, to_q16, duration_ticks, bounce_q16)`,
`lk_motion_cancel(slot)`, `lk_motion_value`, `lk_motion_velocity`,
`lk_motion_active_mask`, `lk_motion_cursor_jump(target_q16)`,
`lk_motion_cursor_reset_target`, `lk_motion_cursor_reset` and
`lk_motion_cursor_reset_generation`. A slot is
either a named curve tween or an analytical spring, never both; a retarget
keeps the current value (and the current velocity for a spring). The jump is
the exception: it cancels the sampler and writes the Q16 target straight into
slot 0, leaving no active motion. The registry lives in the arena tail, so two
cores in one process share no state and `sizeof(lk_core)` does not move. All
arguments are integers, durations are tick counts, and no sampler paints a
pixel.

### The core-owned cursor reset state machine

The cursor has ONE authority. The transport verbs that accept NEXT, PREV,
NEXT and PREV (`the core queue-step door` on an accepted entry move) call
`lk_motion_cursor_reset`, which jumps slot 0 INSTANTLY to `0`. FAST-FORWARD
and REWIND (`lk_seek_set` on an in-range seek with a known duration) first
derive the new tab position from the seek, then jump slot 0 instantly to that
position's normalised Q16 target, clamped to `0..359` degrees. The jump is
published only when the measured position MOVED: a clamped seek, a short
track with no whole-second delta and a host re-derived seek that lands on the
same second move `seek` without moving the tab. No slot is active and no curve
remains after either jump; the registry's `u16` generation and its paired
Q16 target advance once per accepted command. A refused step, an out-of-range
seek, an unknown duration, a no-delta seek and a SELECT/toggle leave the slot,
the tab, the generation and the target alone. The accepted jump rebuilds the
motion lane with the generated record writers: every record carries
`motion_cursor_reset_generation` (id 48) AND
`motion_cursor_reset_target_q16` (id 49) together, so a read through
`lk_wasm_state_read` on the command's own frame sees both without another
tick, a new opcode, a new door or an erased shell lane. Later ticks keep that
pair in every record, so a generation held across hidden pages still reads
the same target when it is finally consumed.

| state before | command | state after | generation |
|---|---|---|---|
| any slot 0 value; queue can move | NEXT / PREV | slot 0 → 0 instantly, idle | +1 |
| any slot 0 value; `0 <= seek <= 255`, known duration, position moved | FF / REWIND | slot 0 → new seeked position instantly, idle | +1 |
| any | empty crate / catalogue end; out-of-range, unknown-duration or no-delta seek | slot 0 unchanged | unchanged |
| any | SELECT / play-pause toggle | slot 0 unchanged | unchanged |

AS never commands the jump. `src/runtime.ts` watches the generation on every
presentation and holds an observation until `src/pages/playing.ts` paints the
indicator, so a hidden IND gate or a crossfade that presents another page
cannot swallow it. A non-zero generation on the FIRST observation is also an
event, not a baseline to discard. On the observed frame `drawProgress` reads
the generation-scoped target through the generated
`motionStateMotionCursorResetTargetQ16`, latches `lastSample` to the current
valid `alb.positionSeconds()` and draws that target immediately with no
`motionTo`; pause and UNKNOWN are outranked for that frame. The next CHANGED
ordinary sample may commission one 60-tick LINEAR ramp from there.

The guest gets three integer COMMAND doors and deliberately NO read doors:
`motionTo`, `motionSpring` and `motionCancel` (C exports
`lk_wasm_motion_to`, `lk_wasm_motion_spring`, `lk_wasm_motion_cancel`). They
return 0 on acceptance and -1 on refusal. Pages read motion and transition
through the generated `src/generated/state.generated.ts` accessors (`motionState*`), never
by mirroring a second model in TypeScript.

`src/generated/state.generated.ts` is that reader, generated from the pinned table
(`node tools/gen-sketch-bindings.mjs --check`); `src/world.ts` is the typed view
over it. **No record is a NAMED answer** (`statePresent`), not a zero: the pages
then draw the documented defaults (white ink on black, every layer on, no
label, no cover) rather than last tick's facts.

The transport verbs a sketch needs have their own doors, because the
addressless pointer tap is routed BY SCREEN: `lk_wasm_toggle_play` (play/pause
anywhere), `lk_wasm_queue_next` / `_prev` (the queue cursor, the release when
it cannot move, `-1` when nothing moved), `lk_wasm_queue_index` / `_track` /
`_release` / `_count`, `lk_wasm_queue_repeat` / `_set_repeat`,
`lk_wasm_playing_scrub` and `lk_wasm_seek_take` (the user's scrub, exactly
once).
`lk_wasm_queue_next` / `_prev` and `lk_wasm_seek_set` are the reset-command
doors; the page's `motionTo` / `motionCancel` doors remain the ordinary tween
commands and are never used for a reset.

## The state_host media/queue model (ids 70..84)

Shape A (`docs/STATE.md`): leafOS owns the transport and queue **logic**; the
host owns the audible player, decoding and audio facts. The extended
`state_host` record (`0xCB`, additive ids 70..84 — no new opcode and no wire
version bump) carries the state. The pinned core accepts unknown ids, so the
frozen core wasm needs no rebuild. One writer per field:

| id | field | type | owner | meaning |
|---|---|---|---|---|
| 70 | `media_status` | u8 | leafOS | 0 idle, 1 loading, 2 playing, 3 paused, 4 ended, 5 unavailable |
| 71 | `media_release_id` | u32 | leafOS | current canonical pair `release_id` (0 with track 0 = none) |
| 72 | `media_track_no` | u16 | leafOS | current canonical pair `track_no` (0 = none) |
| 73 | `media_pos_ms` | u32 | host fact | audible position in ms |
| 74 | `media_dur_ms` | i32 | host fact | duration in ms; `-1` unknown |
| 75 | `queue_index` | u16 | leafOS | cursor in the queue (`0xFFFF` = none) |
| 76 | `queue_count` | u16 | leafOS | queue entries |
| 77 | `queue_repeat` | u8 | leafOS | 0 off, 1 all, 2 one |
| 78 | `queue_context` | u8 | leafOS | 0 none, 1 release/album, 2 playlist, 3 queue/free, 4 history, 5 single |
| 79 | `media_refusal` | u8 | leafOS | 0 none; 1 `NO_AUTHORITY`, 2 `UNKNOWN_TIME`, 3 `NO_DESCRIPTOR`, 4 `UNPROVISIONED_AUDIO`, 5 `QUEUE_END`, 6 `NO_QUEUE`, 7 `UNSUPPORTED_FORMAT`, 8 `BAD_ARGUMENT` |
| 80 | `media_audio_asset` | i32 | host fact | pica audio asset id (`-1` no descriptor, `0` unprovisioned) |
| 81 | `media_codec` | u8 | host fact | 0 none, 1 mp3, 2 wav, 3 flac, 4 aac, 5 opus, 6 vorbis, 7 alac |
| 82 | `media_bits` | u8 | host fact | bits per sample (0 unknown) |
| 83 | `media_channels` | u8 | host fact | 1 or 2 (0 unknown) |
| 84 | `media_rate` | u32 | host fact | sample rate Hz (0 unknown) |

leafOS-authored ids 70,71,72,75,76,77,78,79 are stored in
`AuthoredWorld` (`src/world_author.ts`) and encoded in the same TLV+CRC
`worldAuthored` record as the 23 `state_core` fields; the shell mirrors them
verbatim into the lane. Host-fact ids 73,74,80..84 are **read-only** in leafOS:
`World` getters read the state_host lane with documented defaults when the lane
or field is absent (`media_pos_ms` 0, `media_dur_ms` -1, `media_audio_asset`
-1, codec/bits/channels/rate 0). The old `state_core` media fields (`playing`,
`media_pos`, `media_dur`, `seek`, `scrub`, `volume`, `queue_index`,
`queue_count`, `repeat`) stay frozen for the pinned core and are no longer the
page read path.

### The sound machines' command surface

| machine | file | commands / facts |
|---|---|---|
| transport | `src/sound/transport.ts` | `loadTrack(release, track, durationMs, source, audioAsset, codec)`, `adoptAuthorityLoad`, `play`, `pause`, `stop`, `tick(deltaMs)`, `seek(positionMs)`, `reportDuration(ms)`, `reportPosition(ms)`, `reportEnded`, `reportError(code)`, `reportHostPlaying(bit)`; constants `SEEK_STEP` (32), `CROSSFADE_STEP` (5), `CROSSFADE_FADE_MS_PER_UNIT` (100) |
| queue | `src/sound/queue.ts` | `loadBegin` / `loadAppend` / `loadContext(context, startPair?)`, `next`, `prev`, `setRepeat`, `moveCursor`, `append`, `remove`, `move`, `clear`; `QUEUE_CAPACITY` 64; no shuffle |
| playing view | `src/sound/playing-view.ts` | view modes `rest`/`scrubbing`/`paused`/`ended`/`unknown`, `armScrub`/`tickScrub` (60-tick window), `frame(...)` progress latch (one 60-tick LINEAR tween on a changed sample; reset frame latches target+sample with no tween; pause/UNKNOWN stops once), `CursorPresentation` generation observe/consume |

`src/device.ts` and `src/albatross.ts` are thin adapters: they keep the
existing host doors and feed their answers/facts into the leafOS machines
(transport status/position/duration/refusal; queue cursor/repeat). A legal
transport edge is a state change; an illegal edge is a no-op returning the
input unchanged; caller bugs and unplayable tracks answer the named refusal
code above. The full table, the edge map and the defect register are in
`docs/STATE.md`.

## The C guarantees we do not spend

p5's ergonomics come from a language with garbage collection, dynamic typing,
closures and an interpreter. **None of that is the part we are copying.** Every
line below is a guarantee the API must keep, with the mechanism that keeps it —
and every p5 convenience that would cost one is refused by name.

| guarantee | mechanism | what p5 does that we refuse |
|---|---|---|
| **No hidden allocation** | a handle borrows: `const uint8_t *px`; the caller owns every buffer | `createImage` allocates; `get(x,y,w,h)` returns a new Image; `resize` swaps a canvas |
| **Fixed, known size** | `_Static_assert(sizeof(lk_image) == 12)`; no vtable, no RTTI, no hidden `this` | a JS object's shape is a runtime fact |
| **Compile-time checking, not runtime dispatch** | one prototype per operation: `lk_image_put(img,x,y,c)` AND `lk_image_copy(dst,src,…)` are separate functions | `img.set(x, y, number \| array \| Color \| Image)` switches on the argument's *type at runtime* |
| **`const`-corrected borrowing** | a read-only handle cannot be written through: the compiler refuses | nothing in JS is `const` in this sense |
| **No string keys, no string compares** | a collation is an index (`LK_TOKEN_SELECTION`), a column is an offset | `p5.Table.getColumn("title")` compares strings per row |
| **Errors are values** | every mutator returns `int`; 0 is ok, anything else is a named refusal — the `lk_*` / `lk_pen_*` contract, and a FULL emit flushes its segment and retries EXACTLY once before returning it | JS throws; a try/catch is not available and should not be simulated |
| **Static initialisation only** | the page table is a `const` initialiser; nothing runs at startup | constructors run at load time |
| **Deterministic layout** | integers, fixed stride, no floats in any draw path | p5 passes floats and lets the backend round |
| **No callbacks, no closures** | a hook is a function pointer with a fixed signature; no capture | p5's `preload`, promises, `await loadImage` |
| **Fixed panel, fixed tick** | 240x240 and 60 Hz are compile-time facts | `createCanvas(w,h)`, `frameRate(f)`, `noLoop/redraw` |

### The one place this design DOES cost something, stated

The page table is a **function-pointer table**, so `lk_draw` reaches each page
hook through an indirect call — up to five per frame, which the compiler cannot
inline. That is the price of "a screen is a directory", and it must be paid honestly
rather than pretended away:

- the table is `static const`, so it lives in `.rodata` and costs no RAM
- the hooks are still `static` functions where possible, so within a page the calls
  inline normally; only the five entry points are indirect
- **the frame's cost is measured before and after** — `gfx_ops` and the test
  binary's cycle figure — and if five indirect calls per frame matter on the
  target, the answer is to keep the table for *authoring* and let a build step
  emit a `switch` over the same rows, not to abandon the structure.

That is the only trade in this file. Everything else is strictly cheaper than the
status quo, because the status quo asks 43 scattered questions where this asks one
table row.

## Rules this file is bound by

- integer only, no float, no libm in any draw path (`AGENTS.md` §2)
- no allocation after init; a handle borrows, it never owns
- the frame is a pure function of state — a mutator changes state, a draw reads it
- one authority per fact: a capability lives in `the generated screen view.caps` (`SCREEN.md`),
  never as an inline test on the screen id

## What to build, in order

1. `lk_image` — the handle, `at`/`put`/`region`/`touch`/`draw`, and its gate: an
   image drawn into a work buffer is byte-identical to the direct `c_*` path, and
   `lk_image_draw` of the pack's MEDALLION equals what the medallion sampler draws
   today. This is the class the cover-art work needs. **DONE** (`leafos_image.h`).
2. The rename, riding the page migration. **DONE for the verbs a page uses**
   (`include/leafos/leafos_sketch.h`, the retired C sketch TU, HOME's one `draw()`); the
   rest lands with its first consumer, per the list above. So this item is not
   "finished", it is "no longer blocking": each remaining verb is a two-line
   wrapper the day a screen asks for it.
3. `lk_image_filter` **only if** a screen asks for one.

## The polar layout surface (UI framework)

A sketch's pages do not hand-compute Cartesian boxes for the circular panel:
`docs/UI_FRAMEWORK.md` is the contract for the polar-native framework under
`src/ui/` (native `(r, angleBam16)` coordinates, `PolarRegion` layout units,
`PolarLayout`, polar hit testing and projection back to the frozen ops above).
The framework is a producer of the same ops this document defines — no new
opcode, no new import, no second pen or rasteriser.
