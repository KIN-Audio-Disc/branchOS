/* leafos_sketch.h — the p5-shaped sketch verbs: the pen becomes IMPLICIT.
 *
 * WHAT THIS IS, AND WHY IT IS THE RENAME docs/API.md PROMISED. API.md, "the
 * sketch language", says in as many words that `lk_pen_*` "is honest while a
 * pen object is what you hold", and that it becomes `lk_*` "when the pen
 * becomes implicit — i.e. when a page receives a context instead of a
 * lk_sketch_pen *. That is a one-line-per-call change with a byte-identical
 * gate, so it should ride with the page migration (SCREEN.md step 3), not
 * before." This file is that step for the verbs a page actually uses: a page
 * hook is `void draw(lk_core *)`, it is handed the core, and it writes
 *
 *     lk_stroke(c, ink, 26);
 *     lk_arc(c, 120, 120, 116, a0, a1);
 *
 * with no pen argument anywhere. NOTHING WAS ADDED TO THE WIRE: every verb
 * below is a two-line wrapper over an existing `lk_pen_*` entry point, and
 * include/leafos/leafos_pen.h and src/pen.c are untouched by this change. A
 * verb here that emitted an op the pen kit does not already emit would mean
 * the wrapper is doing something the wire does not, which is the one thing
 * this layer may not do.
 *
 * A VERB LANDS WITH ITS FIRST CONSUMER, and one that has none is dead code this
 * workspace has paid for three times. `lk_circle` landed with the medallion's
 * ground, the placeholder disc and the centre pip (src/layers.c
 * lk_medallion_draw), which is what replaced the 180x180 c_point ring that used
 * to be there. `lk_box` and `lk_line` land with the status band's chrome
 * (the retired C-page chrome): the 13x3 back bar and
 * the 5x5 play-state pip are `lk_fill` + `lk_box`, and the battery's charging
 * stub is one `lk_line`. Before them no leafOS screen painted a filled
 * rectangle or a line through the wire, which is why neither verb existed here
 * until the band needed them.
 *
 * WHY `lk_box` AND NOT `lk_rect`. The pin owns that name: gyrfalcon.h declares
 * `typedef struct { int x, y, w, h; } lk_rect;` (the canvas' rect record, read
 * by gfxi_clip_test), and a typedef and a function share C's ordinary
 * identifier namespace, so an `lk_rect` verb is a redefinition error rather
 * than a second meaning — reproduced by this tree's build, not argued. It is
 * the same collision the pen kit already resolves one layer down and for the
 * same reason: THE PIN'S NAME WINS and the leafOS verb is spelled differently
 * (`lk_sketch_pen` is not `lk_pen`). The op it emits is still `pen_rect` (81),
 * which is what the wire, the ops table and the executor call it.
 *
 * ── WHAT EACH VERB COSTS, IN OPS ──────────────────────────────────────────
 *
 * One line per verb, the opcode(s) it appends and nothing else:
 *
 *   lk_fill(ink)            fill      71  + pen_rgb888 83 + pen_alpha 80
 *   lk_no_fill()            no_fill   72
 *   lk_stroke(ink, weight)  stroke    73  + pen_rgb888 83 + pen_alpha 80
 *   lk_no_stroke()          no_stroke 74
 *   lk_ring(cx,cy,r)        ring      75
 *   lk_arc(cx,cy,r,a0,a1)   arc       76
 *   lk_wedge(...)           stroke 73 + pen_rgb888 83 + pen_alpha 80 + arc 76
 *   lk_circle(cx,cy,r)      pen_disc  82  (the FILL pen on a disc)
 *   lk_box(x,y,w,h)         pen_rect  81  (the FILL pen on an axis-aligned box)
 *   lk_cd_disc(...8 args)   cd_disc   11  (an effect: no pen state, no colour)
 *   lk_line(...)            line       5  (colour AND width live in the op:
 *                                          no pen state, no alpha)
 *   lk_line_rgba(...)       line_rgba  0xC5 (exact RGB888 + alpha, 1 px)
 *   lk_rect_outline_rgba()  rect_outline_rgba 0xC6 (four bars, exact ink)
 *   lk_point_rgba(...)      point_rgba 0xC7 (one exact-ink pixel)
 *   lk_coverage_blit(...)   coverage_blit 0xC8 (frame-local 8-bit mask)
 *   lk_sketch_sprite(...)   sprite    0xC9 (committed RGB444 LOD, one box)
 *   lk_sketch_image(...)    image     0xCA (committed RGB444 LOD, scaled)
 *   lk_ellipse(cx,cy,rx,ry) ellipse   77
 *   lk_polygon(xy,n)        polygon   78  (ONE op, one vertex blob)
 *   lk_sketch_flush(c)      end_frame 0 (the CRC) + gfx_exec_frame into c->cc
 *   lk_sketch_frame(c,&n)   no op: the bytes of the last CLOSED frame
 *
 * lk_circle IS THE FILL HALF, and that is the OP's contract rather than this
 * wrapper's taste: `pen_disc` draws a FILLED disc in the pen's FILL and with
 * the fill OFF it draws NOTHING, counted and named (gyrfalcon src/ops_exec.c,
 * "no fill pen is set: a fill-driven op draws nothing"). So p5's STROKED
 * circle — `no_fill(); stroke(ink,2); circle(...)` — is not expressible with
 * op 82; measured, that frame paints 0 pixels. The wire's stroked circle is
 * `ring` (75) in the pen's stroke, which is why `lk_ring` exists beside this
 * verb and why the medallion draws its rim as a FILLED disc UNDER the art
 * instead (src/layers.c medallion_rim).
 *
 * WHY fill/stroke CARRY THREE OPS AND NOT ONE. `fill` (71) and `stroke` (73)
 * carry a u16 RGB565 word, and RGB565 is lossy against an 8-bit palette:
 * leafOS's SELECTION token is 80,140,255 and the 565 round-trip answers
 * 82,142,255, which moves 84 RGB222 panel bytes under the shipped dither
 * (ops/ops.json `pen_rgb888`). So the verb takes an `lk_rgba` and emits the
 * ENABLE FIRST — the op that carries the frozen 565 field — then `pen_rgb888`
 * with the exact triple, which OVERWRITES the 565 half. The order is the pin's
 * own rule, stated at `pen_rgb888` and measured by gyrfalcon's
 * tests/test_pen_rgb888.c: "the enable op writes the 565 word, so a caller
 * holding 8-bit ink emits fill()/stroke() FIRST and this op SECOND, or the
 * enable's word is what draws."
 *
 * Alpha rides the same enable pair: `pen_alpha` (80) is ONE u8 that multiplies
 * both halves of the pen, so the sketch does not carry a second alpha state.
 * A page that wants a fill and a stroke at DIFFERENT alphas cannot have one
 * without a second op — the wire has one alpha, not two — and that limit is
 * stated here rather than papered over.
 *
 * `lk_wedge` is p5's arc(PIE) shape made of the wire's parts: a sector of the
 * annulus as ONE thick stroked arc. IT IS NOT A NEW OP, and the reason it
 * needs no new one is worth reading before anyone "fixes" it: `arc` (76) does
 * not fill — it consumes the pen's STROKE colour and weight, and the executor
 * hands the weight straight to c_arc, whose thickness walks INWARD
 * (r, r-1, ... r-t+1) at LK_TURN/(8r) angular steps. Two neighbouring samples
 * are at most ~0.8 px apart at any radius (gyrfalcon_color.h c_ring), so a
 * thickness of `out - in + 1` makes a GAP-FREE annulus sector in one op, in
 * the exact 8-bit token, with no RGB565 shift and no vertex budget. A filled
 * sector is a thick STROKED arc; reaching for `polygon` (78) to say it would
 * cost a vertex blob, a fill rule and a second way to draw the same ring.
 *
 * ── THE SEGMENT, AND WHY THE FLUSH IS THE CALLER'S ────────────────────────
 *
 * Ops are appended to a fixed ops buffer in the arena's fourth tail region
 * (leafos_core.h LK_SKETCH_ARENA_BYTES, src/sketch.c); `lk_sketch_flush`
 * closes the segment (END_FRAME + CRC), executes it into `c->cc` through
 * gfx_exec_frame, and the next verb reopens a fresh segment. That is what
 * lets ONE page draw a buffered picture and then paint immediate work in the
 * order it wants:
 *
 *     wash (immediate) → ring ops → flush → medallion/scrim/labels (immediate)
 *
 * An immediate draw made BEFORE a flush therefore lands UNDER the segment's
 * ops and one made AFTER lands OVER them, which is the property
 * tests/test_sketch.c pins with pixels rather than with a sentence.
 *
 * A segment with no content ops is CLOSED but NOT EXECUTED: `lk_draw` ends
 * every page that has a `draw` hook with `lk_sketch_flush(c)`, and a page that
 * already flushed (or drew only immediate work, like HOME with its ring
 * switched off) must not pay for — or paint from — an empty frame.
 *
 * THE FRAME IS THE MIRROR SURFACE. `lk_sketch_frame(c, &len)` answers the
 * bytes of the last CLOSED segment, which is exactly what a KDP transport or a
 * browser mirror would be handed. It stays valid until the next verb, which
 * reopens a segment at byte 0 of the same buffer; a caller that needs to keep
 * it copies it. There is no allocation here and none is available: the buffer
 * is the core's, one per core, so two cores in one process cannot interfere.
 *
 * ── ERRORS ARE VALUES ────────────────────────────────────────────────────
 *
 * Every verb returns GFX_OP_OK (0) or a named refusal from gyrfalcon_ops.h —
 * the emitters' own codes, never a judgement about geometry: a radius the verb
 * draws nothing for is still a successful emit, and the executor counts and
 * names the skip. Two rules and no more:
 *
 *   - a FULL emit FLUSHES the segment and retries the same verb EXACTLY ONCE,
 *     so a picture larger than the ops buffer is a segment boundary rather
 *     than a hole in the drawing;
 *   - a second FULL is RETURNED, not swallowed. The caller still owns the
 *     state ops that were already appended (they are carried by the canvas,
 *     not by the segment), so a caller may flush and retry later.
 *
 * A NULL core answers GFX_OP_BAD_ARG from every verb and NULL/0 from
 * lk_sketch_frame.
 *
 * ── THE GUARANTEES THIS LAYER KEEPS ──────────────────────────────────────
 *
 * integer only, no float, no libm, no clock; no allocation after init; no
 * static mutable state (the state is the core's own arena tail); the same call
 * sequence emits the same bytes on every host and every run, so the frame is a
 * pure function of the calls (AGENTS.md §2, docs/API.md "the C guarantees we
 * do not spend"). A page must not flush MID-picture unless it means to split
 * the z-order — the flush is a seam, not a housekeeping call. */
#ifndef LEAFOS_SKETCH_H
#define LEAFOS_SKETCH_H

#include <stddef.h>
#include <stdint.h>

#include "gyrfalcon_res.h" /* gfx_res_store: the caller's KDP payload store */
#include "leafos_core.h"   /* lk_core */
#include "leafos_pen.h"    /* lk_sketch_pen, gfx_op_writer, gfx_emit_*, GFX_OP_* */

#ifdef __cplusplus
extern "C" {
#endif

/* fill(ink): emit `fill` (71) + `pen_rgb888` (83, the fill half) + `pen_alpha`
 * (80). Enables the fill and sets its ink for every following fill-driven
 * draw (ellipse, polygon) until the next fill/no_fill. The alpha emitted with
 * it is the pen's ONE coverage, so it applies to a stroke set earlier too. */
int lk_fill(lk_core *c, lk_rgba ink);

/* noFill(): emit `no_fill` (72). The fill-driven draws then draw NOTHING; the
 * colour and the alpha are kept on the wire for the next enable. */
int lk_no_fill(lk_core *c);

/* stroke(ink, weight): emit `stroke` (73) + `pen_rgb888` (83, the stroke half)
 * + `pen_alpha` (80). Enables the stroke and sets its ink and thickness for
 * every following stroking draw (ring, arc, wedge). `weight` is whole pixels in
 * the wire's u8 domain; 0 draws nothing, which is the verb's own rule. */
int lk_stroke(lk_core *c, lk_rgba ink, uint8_t weight);

/* noStroke(): emit `no_stroke` (74). ring/arc/wedge then draw NOTHING — they
 * never borrow the fill and never invent a default. */
int lk_no_stroke(lk_core *c);

/* ring(cx, cy, r): emit `ring` (75) — the full sweep at radius r in the pen's
 * stroke. With the stroke off, or weight 0, nothing is drawn and the executor
 * counts and names the skip. */
int lk_ring(lk_core *c, int16_t cx, int16_t cy, uint16_t r);

/* arc(cx, cy, r, ang0, ang1): emit `arc` (76) — the sweep (ang1 - ang0) mod one
 * turn in BAM16 (0 = +x/3 o'clock, increasing towards +y on the y-down screen),
 * in the pen's stroke. ang1 == ang0 is EXACTLY ONE RADIAL SPOKE and a full turn
 * is not expressible here (that is ring). */
int lk_arc(lk_core *c, int16_t cx, int16_t cy, uint16_t r, uint16_t ang0_bam,
           uint16_t ang1_bam);

/* wedge(cx, cy, r, weight, ang0, ang1, ink): the p5 arc(PIE) convenience —
 * `stroke` (73) + `pen_rgb888` (83) + `pen_alpha` (80) + `arc` (76), i.e. a
 * sector of the annulus drawn as ONE thick stroked arc. `r` is the OUTER
 * radius and `weight` the ring's radial thickness, so the sector spans
 * r - weight + 1 .. r. With r 116 and weight 26 that is the 91..116 band,
 * gap-free, in the exact ink (see the header comment for why this is not a
 * new op and not a polygon). The four ops are retried as a unit on FULL, so a
 * segment boundary can never leave a wedge half-stated. */
int lk_wedge(lk_core *c, int16_t cx, int16_t cy, uint16_t r, uint8_t weight,
             uint16_t ang0_bam, uint16_t ang1_bam, lk_rgba ink);

/* ellipse(cx, cy, rx, ry): emit `ellipse` (77) — the FIRST fill-pen draw; in
 * the pen's FILL, and with the fill off it draws nothing (counted, named).
 * rx == ry is a circle and nothing else; rx or ry 0 draws nothing. */
int lk_ellipse(lk_core *c, int16_t cx, int16_t cy, uint16_t rx, uint16_t ry);

/* circle(cx, cy, r): emit `pen_disc` (82) — a FILLED disc of radius r in the
 * pen's FILL, through the engine's ONE integer lattice (dx*dx + dy*dy <= r*r,
 * the predicate `circle`, c_ellipse and c_disc all share). The verb carries no
 * geometry of its own: it names a centre and a radius and the wire's op does
 * the rest, which is the whole reason there is no arithmetic in this wrapper.
 * IT IS THE FILL HALF by the op's contract: with the fill off it draws NOTHING
 * and is counted and named as a skip, and it never borrows the stroke's colour
 * (gyrfalcon ops.json `pen_disc`). The stroked circle is `lk_ring` — one
 * spelling each, and no third. The radius is the wire's u16 extent, so 0 keeps
 * the single centre pixel (the lattice's own r 0 rule) instead of being
 * second-guessed here, and a radius past the panel is the executor's clip. */
int lk_circle(lk_core *c, int16_t cx, int16_t cy, uint16_t r);

/* cd_disc(cx, cy, radius, phase_bam, light_bam, gain, flags, seed): emit
 * `cd_disc` (11) — the CD data-side face, the effect whose integer arithmetic
 * (Stam grating, Bruton bands, dome Fresnel, zone fill) IS the picture, so the
 * op carries eight parameters and no colour at all: it reads no pen state and
 * no palette, and the executor's row names c_cd_disc, the same symbol and the
 * same argument order this verb writes. Nothing is computed here — a verb that
 * re-derived any of the eight would be a second CD the panel does not run.
 *
 * IT LANDS WITH ITS FIRST CONSUMER, which is PLAYING's scrub plate
 * (src/cd.c lk_cd_draw, called by the one centre composer): that face used to
 * call c_cd_disc on the canvas directly, which made the only effect-driven
 * face in the product the one picture no mirror could see. phase_bam is BAM16
 * (the driver masks it), light_bam is the key-light azimuth, gain is u8 with
 * 128 = 1.0, and flags packs order[1:0] / wear[3:2] / groove[4] / lod[6:5]. */
int lk_cd_disc(lk_core *c, int16_t cx, int16_t cy, uint16_t radius,
               uint16_t phase_bam, uint16_t light_bam, uint8_t gain,
               uint8_t flags, uint8_t seed);

/* box(x, y, w, h): emit `pen_rect` (81) — a FILLED rectangle at the wire's
 * i16 x, i16 y, u16 w, u16 h, in the pen's FILL times the pen's alpha (80).
 * FILL STATE APPLIES: with the fill off it draws NOTHING and is counted and
 * named, and it never borrows the stroke. The op reaches c_rect — the same one
 * rect rasteriser, so the coverage rule is `fill_rect`'s (x..x+w-1 and
 * y..y+h-1, near edge inclusive) and not a second span loop's. Geometry passes
 * through: no clamp, no predicate, the executor's clip is the one thing that
 * decides a shape leaves the panel. The name is `lk_box` and not `lk_rect`
 * because the pin owns that identifier — see the header comment. */
int lk_box(lk_core *c, int16_t x, int16_t y, uint16_t w, uint16_t h);

/* line(x0, y0, x1, y1, width, ink): emit `line` (5) WITH ITS WIDTH — the one
 * verb here whose draw op carries a colour of its own, and the reason is the
 * wire's rather than this wrapper's: `line` is a LEGACY colour-bearing op
 * whose payload is frozen, so `ink` travels as the op's RGB565 word (the exact
 * 8-bit triple the pen draws with is quantised here, and there is no op 83 to
 * overwrite it), there is NO alpha field so the pen's alpha does not apply,
 * and NO pen state is read at all — fill/stroke settings are irrelevant to
 * this op. A caller that needs 8-bit ink or a coverage is drawing an `arc` or
 * a `rect`; a caller that needs a line pays the quantisation. `width` rides
 * the wire's u8: 1 is the engine's Bresenham run (endpoints inclusive) and
 * anything else is emitted and SKIPPED BY NAME by the executor — "line width
 * other than 1 has no engine verb" — never faked with offset runs. */
int lk_line(lk_core *c, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
            uint8_t width, lk_rgba ink);

/* The four native 8-bit draws: the op CARRIES all four channels of `ink`, so
 * unlike `lk_line` none of them quantises through RGB565 and none reads pen
 * state. The executor hands each payload to the same engine verb its name
 * says (c_line, c_rect_outline, c_point, c_blit_a8), at the point the caller
 * flushes. `line_rgba` is the one-pixel Bresenham line (no width field, the
 * engine's own rule); `rect_outline_rgba` passes `t` and the box through to
 * the engine's four-bar fold; `point_rgba` visits exactly one work pixel.
 * `coverage_blit` takes `n` coverage bytes at `stride` per row for a w x h box
 * and the exact 8-bit ink; it is a frame-local mask, not a resource, and
 * `cov` must stay alive for the emit. It closes its frame after the emit, so
 * one row lands at the point a direct blit did and a long run of rows cannot
 * fill one segment. As with every verb here, a FULL emit flushes and retries
 * once. */
int lk_line_rgba(lk_core *c, int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                 lk_rgba ink);
int lk_rect_outline_rgba(lk_core *c, int16_t x, int16_t y, uint16_t w,
                         uint16_t h, uint8_t t, lk_rgba ink);
int lk_point_rgba(lk_core *c, int16_t x, int16_t y, lk_rgba ink);
int lk_coverage_blit(lk_core *c, int16_t x, int16_t y, uint16_t w, uint16_t h,
                     uint16_t stride, uint16_t n, lk_rgba ink,
                     const uint8_t *cov);

/* The SAME writer for the two other INK slots of the one v6 style record:
 * `slot` 0/1/2 selects the existing coverage_blit ink field, never a new
 * opcode, and `ink` is the exact 8-bit paint the executor will read from that
 * slot. Slot 2 sets the style's TEXT_STROKE bit around this one row so the
 * executor's named refusal cannot eat it, then restores the mirror; the
 * unstroked path above is untouched and byte-identical. */
int lk_coverage_blit_ink(lk_core *c, int16_t x, int16_t y, uint16_t w,
                         uint16_t h, uint16_t stride, uint16_t n,
                         uint8_t slot, lk_rgba ink, const uint8_t *cov);

/* Read the producer-side v6 style mirror that lk_wasm_style writes. It is the
 * ONE style record; a sampler that needs text-stroke ink or weight reads it
 * here instead of keeping a second colour source beside the wire. */
int lk_sketch_style_v6(const lk_core *c, lk_pen_style_v6 *out);

/* polygon(xy, count): emit `polygon` (78) — ONE op carrying `count`
 * interleaved (x, y) i16 vertices, in the pen's FILL. `count` is the wire's u8
 * domain (255); fewer than 3 vertices is emitted and skipped by name. The
 * vertex ACCUMULATION p5 spells beginShape/vertex/endShape lives here, not on
 * the wire: a fixed-memory rasteriser cannot carry a half-emitted ring through
 * a CRC. */
int lk_polygon(lk_core *c, const int16_t *xy, uint8_t count);

/* ── TEXT ON THE WIRE: ONE OP PER RUN, PLUS ONE FACE ──────────────────────
 *
 * `lk_text_draw*` (src/text_raster.c) PIXELS the glyph runs; this is the same
 * draw stating what it MEANT, so a mirror or a KDP transport receives the text
 * instead of only the coverage. A run is what has a position, so one op per
 * run and not one per CALL keeps the Q16 pen arithmetic in one place.
 *
 * WIRE v7 HAS ONE RUN ROW: `text` (0xD0) carries i16 x,y · u16 angle_bam16,
 * em_q8 · u8 font,align,n · i16 tracking_q8,word_q8 · u8 flags · blob utf8.
 * The legacy upright/rotated verbs below both emit it: whole-pixel `size` is
 * scaled once to Q8, the run's angle goes in its own field, and the face ink
 * is style.fill (band ink style.text). `text_shadow` (0xD5) is a separate
 * 12-byte STATE op, off by default and restored by push/pop. The old 0xC2 and
 * 0xC3 numbers are retired, never alternate emitters.
 *
 * ONE `font_face` OP (0x84: u8 font, u8 flags, u16 weight, u8 fallback,
 * u8 n, u8[n] family) PRECEDES THE FIRST TEXT OP OF A SEGMENT: font 1,
 * flags 0 (no italic, no monospaced, no atlas on the wire), weight 400,
 * fallback 0xFF (the system face), family "PP Neue Montreal". ONCE PER
 * SEGMENT, NOT ONCE PER FRAME, and the difference is the shipped picture: a
 * page that flushes mid-frame (HOME, before its medallion) opens a SECOND
 * segment, which inherits nothing, so that frame declares the face again. It
 * is idempotent in the pin's store, which reuses the slot per font id. It
 * lands at the HEAD of the segment whenever the segment's text comes first,
 * which is the shipped case (a page flushes its ring before it draws labels).
 * A store-less executor refuses it by name ("no resource store is attached to
 * this frame") and continues.
 *
 * ONE LOSS, COUNTED AND NAMED, NEVER SILENT (lk_sketch_text_stats.dropped): a
 * run whose op could not be written — the 1,536 B sketch arena was full. The
 * segment cannot be flushed mid-frame to make room: it is ONE CRC'd frame, and
 * splitting it would reorder the picture against the immediate draws around it.
 * So the run is lost and counted, and nothing moves a pixel (the loss draws
 * nothing at all). ROTATION IS NOT A LOSS: a rotated run emits 0xD0 with its
 * own angle. A run the walk could not pair with its code point is counted in
 * the same field (the pairing is exact by construction), so a layout change
 * that breaks it is visible instead of invisible.
 *
 * THE COUNTERS ARE PER FRAME: `lk_sketch_text_reset` is called by lk_draw's
 * frame bracket (src/draw.c), so the numbers a caller reads after a frame
 * describe THAT frame.
 *
 * Costs, in ops, beside the verb table above: one label of N glyphs is
 * 1 + N content ops, upright or rotated. `lk_sketch_frame` is where they are
 * read back — no new export, no second segment, no new arena region. */
int lk_sketch_text(lk_core *c, int16_t x, int16_t y, uint8_t size,
                   uint16_t colour, const uint8_t *utf8, uint8_t n);

/* palette(three): emit `palette_set` (0xC4), three 8-bit RGB slots in one
 * state op. Alpha is ignored: the executor stores every slot as opaque. The
 * slots are GENERIC (0, 1, 2); this verb names no token role, so a page maps
 * its own registry row onto them. NULL core or NULL `three` is BAD_ARG. */
int lk_sketch_palette_set(lk_core *c, const lk_rgba *three);

/* text_styled(...): emit one v7 text (0xD0) op with font 1, the caller's
 * whole-pixel size scaled to Q8, align and inline RGB565 face colour. `align`
 * is one of LK_TEXT_ALIGN_LEFT/CENTRE/RIGHT; the executor applies the shift.
 * `slot` is transport-only: v7 resolves inks from the style record. NULL core,
 * NULL `utf8` or `n == 0` is BAD_ARG. */
int lk_sketch_text_styled(lk_core *c, int16_t x, int16_t y, uint8_t size,
                          uint8_t align, uint8_t slot, uint16_t colour,
                          const uint8_t *utf8, uint8_t n);

/* The same run, ROTATED: one v7 text (0xD0) op with the run's BAM16 angle in
 * the wire's own field. `size` is whole pixels at the emitter, `font` is 1,
 * and the face declaration is the same one-per-segment FONT_FACE. */
int lk_sketch_text_angle(lk_core *c, int16_t x, int16_t y, uint8_t size,
                         uint16_t colour, int16_t angle_bam16,
                         const uint8_t *utf8, uint8_t n);

/* The text seam's own bookkeeping, once per text draw: the runs it did NOT put
 * on the wire and why (see the block above). The reasons are no room in the
 * arena and an unpaired run. Cumulative within the frame and reset with it. */
int lk_sketch_text_lost(lk_core *c, uint16_t dropped);

/* What the text seam did this frame. `face` is 1 while the OPEN segment has
 * declared its FONT_FACE, 0 otherwise (the next text op must declare it). */
typedef struct {
  uint32_t ops;     /* v7 text ops emitted this frame */
  uint32_t dropped; /* runs not emitted: no room (see above) */
  uint8_t face;
} lk_sketch_text_stats;

int lk_sketch_text_stats_get(lk_core *c, lk_sketch_text_stats *out);

/* Start the frame's accounting over. lk_draw calls this as part of its frame
 * bracket (src/draw.c) and nothing else should: a caller resetting mid-frame
 * would lose the frame's own numbers. */
int lk_sketch_text_reset(lk_core *c);

/* flush(): close the segment (`gfx_op_end`: END_FRAME + CRC), execute it into
 * `c->cc` with `gfx_exec_frame`, and let the next verb reopen. A segment with
 * no content ops is closed and NOT executed (nothing to draw, nothing to
 * cost), so a trailing flush is free. A closed segment with no segment open is
 * a no-op: GFX_OP_OK. */
int lk_sketch_flush(lk_core *c);

/* Replay a CLOSED segment stream WITHOUT producing it from a C page. The
 * host-written AS ops stream uses the same [u16 length][wire frame] framing
 * as lk_sketch_flush's capture door, and executes through the SAME resource
 * store and the SAME gfx_exec_frame_res. This is a second INPUT door, not a
 * second rasteriser: no pixel verb is added and no frame buffer is copied.
 *
 * The wire is CLOSED: a flagged segment is a counted, named skip BEFORE any
 * segment in the stream executes, so a flagged tail cannot leave earlier
 * segments' pixels behind. The sanctioned writer emits flags 0. */
#define LK_SKETCH_REPLAY_REFUSED_FLAGGED (-4)
#define LK_SKETCH_REPLAY_FLAGGED_REASON "KDP_FLAG_BLIND_REFUSED_FLAGGED_FRAME"
typedef struct {
  uint32_t flagged;   /* flagged segments refused before any pixel moved */
  const char *reason; /* last named replay refusal, or NULL */
} lk_sketch_replay_stats;

int lk_sketch_replay_stats_get(const lk_core *c, lk_sketch_replay_stats *out);
int lk_sketch_replay(lk_core *c, const uint8_t *stream, size_t len);

/* frame(&len): the bytes of the last CLOSED segment — the KDP / mirror surface
 * — and its length through `len` (set to 0 when nothing has been closed).
 * Returns NULL for a NULL core or when no segment has been closed yet. The
 * bytes are the core's ops buffer, NOT a copy: they stay valid until the next
 * verb reopens a segment. */
const uint8_t *lk_sketch_frame(lk_core *c, size_t *len);

/* ── THE CAPTURE DOOR (the byte-identity test's recorder) ─────────────────
 *
 * A caller-owned buffer that records EVERY segment closed by lk_sketch_flush
 * as [u16 LE length][wire frame bytes]. It copies no pixel and changes no op:
 * the executor still receives the same frame, and the mirror surface above is
 * still `lk_sketch_frame`. The buffer must outlive the draws being captured;
 * an overflow sets a sticky flag and writes nothing past the capacity.
 *
 * Installing a door also starts a NEW numbered stream: frame_seq is reset to
 * 0 and the capture length to 0, so a test that drives a real page from a fresh
 * core sees its first segment at seq 0, exactly as the AssemblyScript writer
 * does. Call it at a segment boundary (lk_init and lk_draw both leave one).
 * Passing NULL detaches the door; it does not change the sketch's seq.
 */
int lk_sketch_capture_set(lk_core *c, uint8_t *buf, size_t cap);
size_t lk_sketch_capture_len(const lk_core *c);
int lk_sketch_capture_overflow(const lk_core *c);

/* ── THE RESOURCE DOOR ─────────────────────────────────────────────────
 *
 * A caller-owned `gfx_res_store` (263,168 B) installed on the sketch, never
 * embedded in lk_core: the flush passes it to gfx_exec_frame_res, and without
 * one the flush keeps calling gfx_exec_frame. Installing starts no new frame,
 * so an open segment is allowed (unlike the capture door); NULL detaches it.
 * gfx_res_init runs
 * on install, so the store starts with every slot free. lk_sketch_res_get is
 * the read side; lk_sketch_res_for binds the host build's per-core default
 * when no caller installed one (NULL outside a host build).
 *
 * sprite (0xC9) and image (0xCA) name a committed resource id, not payload
 * bytes: the 1,536 B wire arena never carries art. Both verbs close their
 * frame after the emit so the pixels land at the point of the call.
 */
int lk_sketch_res_store(lk_core *c, gfx_res_store *store);
gfx_res_store *lk_sketch_res_get(lk_core *c);
gfx_res_store *lk_sketch_res_for(lk_core *c);

/* The pin's field order; flags/dither are the bounded enums in gyrfalcon_res.h.
 * sprite requires the destination box to BE the LOD's box; image scales it.
 */
int lk_sketch_sprite(lk_core *c, uint16_t res, int16_t x, int16_t y,
                     uint16_t w, uint16_t h, uint16_t angle, uint8_t flags,
                     uint8_t dither, uint8_t alpha);
int lk_sketch_image(lk_core *c, uint16_t res, int16_t x, int16_t y,
                    uint16_t w, uint16_t h, uint8_t flags, uint8_t dither,
                    uint8_t alpha);

/* ── THE p5 SURFACE (additive; the verbs above keep their bytes) ──────────
 *
 * These verbs give C the shape Graphics already has in AssemblyScript. They
 * emit ONLY the generated emitters named here; no opcode, no signature and no
 * page call site changes. Geometry arguments are i32 and are resolved with
 * lk_mode_adjust (leafos_math.h) BEFORE narrowing to the wire's i16/u16, so
 * mode is a producer decision and never a renderer one. The pen-colour mirror
 * is updated by the existing fill/stroke verbs, so a triangle, a round rect or
 * a line reads the same state the pen ops on the wire describe.
 */
#define LK_SKETCH_CORNER 0u
#define LK_SKETCH_CORNERS 1u
#define LK_SKETCH_RADIUS 2u
#define LK_SKETCH_CENTER 3u
#define LK_SKETCH_LEFT 0u
#define LK_SKETCH_CENTRE 1u
#define LK_SKETCH_RIGHT 2u
#define LK_SKETCH_RGB 0u
#define LK_SKETCH_HSB 1u
#define LK_SKETCH_HSL 2u

/* Style setters store state only: ZERO ops. Modes and align are validated
 * against the numbers above (an invalid value is GFX_OP_BAD_ARG); font, size,
 * slot and tint take their whole byte/byte4 domain. NULL core is BAD_ARG.
 * tint is held for a future wire op and emits nothing today. */
int lk_sketch_rect_mode(lk_core *c, uint8_t mode);
int lk_sketch_ellipse_mode(lk_core *c, uint8_t mode);
int lk_sketch_image_mode(lk_core *c, uint8_t mode);
int lk_sketch_colour_mode(lk_core *c, uint8_t mode);
int lk_sketch_text_font(lk_core *c, uint8_t font);
int lk_sketch_text_size(lk_core *c, uint8_t size);
int lk_sketch_text_align(lk_core *c, uint8_t align);
int lk_sketch_text_slot(lk_core *c, uint8_t slot);
int lk_sketch_tint(lk_core *c, lk_rgba tint);

/* push/pop emit the wire's 0x45/0x46 through lk_pen_push/lk_pen_pop and save
 * or restore the non-wire style bytes in an 8-slot stack in the core's region.
 * A style push past depth 8 or a pop below 0 is BAD_ARG and emits no op, so
 * the wire stack and the style stack cannot drift apart.
 */
int lk_sketch_push(lk_core *c);
int lk_sketch_pop(lk_core *c);

/* transform(matrix36): emit the v8 `transform` (0x43) state op from exactly
 * 36 bytes of the pin's 16.16 matrix, words [a, c, e, b, d, f, 0, 0, ONE].
 * The bytes are copied by the emitter into the segment; the caller keeps the
 * scratch. Length is the caller's contract (the door refuses anything else),
 * because gfx_emit_transform always writes 36 bytes and a shorter blob would
 * read past the guest's buffer. The executor names a projective third row, a
 * shear, a mirror and a singular matrix; this verb only transports the words.
 * Like the pen, the matrix is state: push snapshots it and pop restores it.
 */
int lk_sketch_transform(lk_core *c, const uint8_t *matrix36);

/* transform_reset(): emit `transform_reset` (0x44) — every following draw maps
 * through the identity until the next transform. Writing identity over
 * identity is an exact no-op and is never counted as an error. */
int lk_sketch_transform_reset(lk_core *c);

/* The five p5-shaped canvas doors. Each post-multiplies the caller's ONE
 * Q16 `lk_xform` (p5 call order) and emits exactly one transform (0x43) op;
 * resetMatrix emits transform_reset (0x44). The matrix is the caller's, as in
 * the AS façade: the core transports state and owns no second mirror. A
 * REFUSAL emits nothing and leaves the matrix untouched. Coefficients outside
 * +/-2^30 are refused before composition, and a composed word that would not
 * fit an int32 is refused too — never a wrap into a different picture.
 *   translate(x_q16, y_q16)   move the origin by Q16 pixels
 *   rotate(angle_bam16)       BAM16 domain 0..65535, pin's sincos table
 *   scale(scale_q8)           1..32767 (256 = 1:1), uniform and positive
 *   shear(x_q16, y_q16)       x' = x + x_q16*y, y' = y + y_q16*x (Q16)
 *   resetMatrix()             identity in the mirror AND the executor
 */
int lk_sketch_translate(lk_core *c, lk_xform *m, int32_t x_q16, int32_t y_q16);
int lk_sketch_rotate(lk_core *c, lk_xform *m, int32_t angle_bam16);
int lk_sketch_scale(lk_core *c, lk_xform *m, int32_t scale_q8);
int lk_sketch_shear(lk_core *c, lk_xform *m, int32_t x_q16, int32_t y_q16);
int lk_sketch_reset_matrix(lk_core *c, lk_xform *m);

/* textWidth(): the pen after the last glyph of one UTF-8 run, in Q16 pixels,
 * measured from the BOUND face's real advances and kern pairs — no guessed
 * per-glyph constant and no fallback when no face is bound. `em_q8` is a true
 * Q8 pixel size (1..65535). Malformed UTF-8, an unmapped scalar and a line
 * over the core's run capacity are REFUSALS, never a silently shorter line.
 * Writes *out_q16 only on GFX_OP_OK; no op is emitted and no state changes.
 */
int lk_sketch_text_width(lk_core *c, const uint8_t *utf8, int len,
                         int em_q8, int32_t *out_q16);

/* color(r,g,b,a): BYTE domain (0..255 channels and hue), converted in RGB,
 * HSB or HSL by the current colour mode. The conversion lives in hsb.c; a
 * NULL core returns opaque black, the one value with no error channel here.
 */
lk_rgba lk_sketch_color(const lk_core *c, uint8_t r, uint8_t g, uint8_t b,
                        uint8_t a);

/* Every verb below emits ONE op, retried once on FULL like the older verbs.
 * rect: modeAdjust then round_rect (0x03, fill's RGB565 + u8 radius) when
 * radius > 0, pen_rect (0x51) while the fill is set, rect_outline_rgba (0xC6)
 * while only the stroke is set, and nothing when neither is. circle_d takes
 * a DIAMETER: pen_disc (0x52) at d/2 in CENTER mode, otherwise the mode's box
 * (a disc when square, an ellipse when not). ellipse/arc take w+h extents and
 * emit 0x4D/0x4C; arc's angles are wire BAM16. line emits line_rgba (0xC5)
 * from the stroke colour when the stroke is set, else the fill colour.
 * triangle emits colour-bearing triangle (0x08) in the fill; background
 * emits clear (0x00). No verb writes a new field into an existing op. */
int lk_sketch_rect(lk_core *c, int32_t x, int32_t y, int32_t w, int32_t h,
                   int32_t radius);
int lk_sketch_circle_d(lk_core *c, int32_t cx, int32_t cy, int32_t d);
int lk_sketch_ellipse(lk_core *c, int32_t cx, int32_t cy, int32_t w,
                      int32_t h);
int lk_sketch_arc(lk_core *c, int32_t cx, int32_t cy, int32_t w, int32_t h,
                  uint16_t a0_bam, uint16_t a1_bam);
int lk_sketch_line(lk_core *c, int32_t x0, int32_t y0, int32_t x1,
                   int32_t y1);
int lk_sketch_triangle(lk_core *c, int32_t x0, int32_t y0, int32_t x1,
                       int32_t y1, int32_t x2, int32_t y2);
int lk_sketch_background(lk_core *c, lk_rgba ink);

/* text_p5 is the canonical p5 text(): ONE v7 text (0xD0) op, 16 fixed bytes
 * followed by the utf8 blob. em_q8 is a TRUE Q8 u16 size (not pixels), and
 * angle_bam16, align, tracking_q8 and word_q8 travel in the run itself; the
 * font comes from the style. flags 1 trims the left bearing and 2 disables
 * optical corrections; any other bit is BAD_ARG. Face ink is the caller's
 * RGB565 colour for RGB with alpha as its own 0..255 scalar, written through
 * style.fill AFTER the guest's style so the composed alpha survives; a single
 * baseline is the waived contract. n must be 1..GFX_DOMAIN_TEXT_N_MAX (239),
 * the blob length that fits the extension walk's u8 length together with the
 * 16 fixed bytes. A NULL core or utf8, n or em out of range is BAD_ARG.
 * font_face emits one 0x84 op with the caller's fields. */
int lk_sketch_text_p5(lk_core *c, const uint8_t *utf8, int32_t x, int32_t y,
                      uint32_t em_q8, int32_t n, uint32_t angle_bam16,
                      uint32_t align, int32_t tracking_q8, int32_t word_q8,
                      uint32_t flags, uint16_t colour, uint8_t alpha);
int lk_sketch_font_face(lk_core *c, uint8_t font, uint8_t flags,
                        uint16_t weight, uint8_t fallback,
                        const uint8_t *name, uint8_t n);

/* The four resource ops (0x80..0x83) in the pin's field order, one op each.
 * res_declare/res_commit/res_evict take no blob; a NULL chunk with n > 0 is
 * BAD_ARG. These are wire transports, not a second resource store. */
int lk_sketch_res_declare(lk_core *c, uint16_t res, uint8_t kind, uint8_t lod,
                          uint16_t w, uint16_t h, uint8_t fmt,
                          uint32_t bytes);
int lk_sketch_res_chunk(lk_core *c, uint16_t res, uint32_t offset, uint16_t n,
                        const uint8_t *data);
int lk_sketch_res_commit(lk_core *c, uint16_t res, uint32_t crc32);
int lk_sketch_res_evict(lk_core *c, uint16_t res);

/* The vertex accumulator is CALLER-OWNED, like gfx_res_store: 255 i16 pairs
 * and a count, no static state and no arena growth. begin clears the count.
 * vertex past 255 is ignored, as in AS Graphics.vertex. end with count 0 emits
 * nothing; kind 0 emits polygon (0x4E), any other kind emits curve (0x4F)
 * with closed 0 and tolerance 2, exactly AS endShape. The count resets after
 * the emit, successful or not. */
#define LK_SKETCH_VERTEX_MAX 255u
typedef struct {
  int16_t xy[LK_SKETCH_VERTEX_MAX * 2u];
  uint8_t count;
} lk_sketch_shape;

int lk_sketch_shape_begin(lk_core *c, lk_sketch_shape *shape);
int lk_sketch_shape_vertex(lk_core *c, lk_sketch_shape *shape, int16_t x,
                           int16_t y);
int lk_sketch_shape_end(lk_core *c, lk_sketch_shape *shape, uint8_t kind);

#ifdef __cplusplus
}
#endif

#endif /* LEAFOS_SKETCH_H */
