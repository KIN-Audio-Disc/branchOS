/* ops_exec.c — decode a KDP v5 op stream and drive the colour rasteriser.
 *
 * The consumer half of ops-out. It exists so that ONE rasteriser in native
 * integer C produces the pixels, and the same bytes that describe those pixels
 * are the mirror transport. The guest never rasterises; a browser never has its
 * own copy of the drawing rules.
 *
 * Two rules shape this file:
 *
 *  1. VALIDATE BEFORE DRAWING. Pass 1 walks the op list computing payload
 *     sizes and touching no pixel; the CRC is checked; only then does pass 2
 *     draw. A truncated or corrupt frame therefore leaves the canvas
 *     byte-identical — asserted by the `ops-stream` gate, because "the frame
 *     was rejected" and "the frame was half-drawn" look the same to a caller
 *     that only reads the status.
 *
 *  2. NOTHING IS SKIPPED SILENTLY. Every opcode in the table is classified
 *     here as supported or unsupported with a reason, and the gate proves the
 *     classification covers the table exactly in both directions. An op this
 *     build cannot draw is skipped, counted, and named in the result — because
 *     a decoder that quietly drops ops is how a mirror and a panel drift apart
 *     with nobody noticing.
 *
 * The supported set is exactly what the engine has a verb for. Each row's
 * supported case is a direct mapping onto that verb — the triangle and the
 * rounded rect included, now that `c_triangle` and `c_round_rect` exist and
 * state their coverage rules in gyrfalcon_color.h (a triangle used to be
 * refused rather than approximated by a decomposition a mirror would not
 * share, and a rounded rect was refused for exactly that reason: a rect+disc
 * composite disagrees with a true rounded-rect mirror about the corner
 * pixels). Ops still without a verb (gradients, input, and the two reserved
 * blend modes) are reported unsupported with a reason, never approximated.
 *
 * THE TRANSFORM STAGE (opcodes 67 `transform` and 68 `transform_reset`) is the
 * newest addition, and it is deliberately PARTIAL in a way a producer can see.
 * The matrix moves the VERTICES of the primitives that are defined by
 * vertices — line, triangle, polygon (78), and curve (79), whose control
 * points are mapped before tessellation so its tolerance stays a device-space
 * bound — plus the centre of ring/arc when the map is a pure translation.
 * Everything defined by an axis-aligned EXTENT (fill_rect, round_rect, circle,
 * ellipse, text, blit, cd_disc) and every stroked extent that a scale or a
 * rotation would turn into an ellipse (ring/arc beyond a translation) is
 * REFUSED BY NAME while a non-identity matrix is in force. That split is the
 * contract, not an accident: a rotation of a span is a shear that needs
 * inverse mapping, which is a different rasteriser, and drawing the shape
 * UNTRANSFORMED instead would leave a picture that looks right while the
 * matrix is a lie. Every refusal goes through the one channel this file
 * already had — counted in `ops_skipped` and NAMED in `first_skipped_reason` —
 * rather than through a second one.
 *
 * The pen's STATE ops are supported: push, pop, fill, no_fill, stroke,
 * no_stroke, pen_alpha and pen_rgb888 (83) write canvas state
 * (c_state_push/c_state_pop/c_pen_* in src/pstate.c, the canvas half of the
 * mechanism the clip stack already had), and they count in `ops_drawn` while
 * touching no pixel. ring/arc are draws that CONSUME that state instead of
 * carrying a colour: they read the pen's stroke colour, weight and alpha and
 * call the c_ring/c_arc verbs that already existed (a NEW draw op takes no
 * colour — ops/ops.json `ring`). A ring with no stroke set is therefore a
 * counted, named skip and not a black ring: the fill colour is never borrowed
 * to make an op visible (ops.json `no_stroke`).
 *
 * `ellipse` (opcode 77) closes the other half of that pair: it is the FIRST
 * draw that consumes the pen's FILL, so the fill state the pen has carried
 * since it landed finally has a consumer and no draw has to invent a colour.
 * The rule is symmetric with ring/arc and deliberately so — no colour on the
 * wire, and with the fill off the op is a counted, named skip rather than a
 * black shape (ops.json `no_fill`, `ellipse`).
 *
 * `polygon` (opcode 78) is the second: a vertex blob and the pen's fill, no
 * colour, and the engine's ONE coverage rule reused rather than re-derived
 * (c_polygon, src/prims_poly.c quotes prims_tri.c's top-left rule and proves
 * a 3-vertex polygon is byte-identical to c_triangle). It is also the case
 * that exercises the CLOSED wire's variable payload: the executor reads the
 * count field the row declares and copies exactly that many 4-byte records,
 * the same way the `text` case copies its `len` bytes — never a fixed size,
 * never a cast at the buffer.
 *
 * `curve` (opcode 79) is the same shape one level up: a control-point blob
 * plus a kind, a closed flag and a flatness tolerance, and the ENGINE
 * tessellates those into vertices and fills them through `c_polygon`. It
 * deliberately does NOT rasterise: the polygon's fill rule, winding, clipping
 * and dirty bookkeeping are the only ones in the engine, so a curve that drew
 * its own pixels would be a second fill path to disagree with the panel about.
 * The case below is therefore a bounded blob copy plus one verb call, and the
 * tessellator's refusals (cap exceeded, fewer than three vertices, an
 * out-of-enum kind, a zero tolerance) arrive as a counted, NAMED skip rather
 * than as a draw that moved no byte.
 *
 * Blend mode (and the pen) are state whose VALUE can be undrawable: opcode
 * 0x42 is supported, and the payload's mode byte is checked against
 * lk_blend_mode_supported — so a reserved mode is a counted, named skip with
 * no pixel written, exactly like a thick line.
 *
 * THE PEN'S ALPHA (opcode 80) is the one addition to the pen since it landed,
 * and it exists because the pen could previously paint OPAQUE ONLY:
 * gfx_rgb565_to_rgba (src/ops_wire.c) answers a = 255 for every RGB565 word,
 * and `fill`/`stroke` carry a colour and nothing else, so a pen-driven draw
 * could not reach leafOS's actual visual language (a half-covered ring, an
 * ink that composites over a backdrop). The alpha is ONE u8 state op, NOT a
 * field appended to fill/stroke: those payloads are frozen, and appending a
 * byte would shift every following field of every frame that uses them — a
 * wire version break for a purely additive capability. It reaches the engine
 * as a full lk_rgba through pen_paint below, the SINGLE place a pen becomes a
 * paint, so every pen-consuming draw (ring, arc, ellipse, polygon, curve, and
 * the two colour-bearing survivors fill_rect and circle) picks it up and none
 * can read it by a second path. `pen_alpha` enables NOTHING: it does not turn
 * the fill or the stroke on, and no_fill/no_stroke keep the value stored for
 * the next enable exactly as they keep the colours.
 *
 * WIRE v4 established the shape this file still draws: it retired the pen's
 * own RECT and DISC into the ops that already carried their geometry —
 * `pen_rect` into GFX_OP_FILL_RECT and `pen_disc` into GFX_OP_CIRCLE.
 * The reason they existed at
 * all was that c_rect and c_disc read their colour at a fixed payload offset
 * (FILL_RECT_COLOUR_OFF, CIRCLE_COLOUR_OFF) and never consulted the pen, so a
 * pen-driven producer had no way to paint the two shapes a sketch paints most.
 * The fix is the same fix and it now lives on the survivor: those two cases
 * hand their wire colour to pen_paint, so the pen's ALPHA reaches c_rect and
 * c_disc without a second opcode, a second verb or a second answer about the
 * edge pixel. At the default alpha 255 the frames are byte-identical to v3's;
 * at 128 the same box composites at half coverage. What the survivors do NOT
 * inherit is pen_rect/pen_disc's `no_fill` gate: they carry their own ink, so a
 * fill_rect or a circle after `no_fill` still draws, exactly as in v3.
 * `line` is deliberately still not pen-driven — c_line's width semantics differ
 * from the pen weight's, so that is a separate change, reported as a follow-up
 * rather than smuggled in beside these.
 *
 * WIRE v5 does not change a pixel or an active payload. It RESERVES the seven
 * ids v3/v4 dropped, so none can be reissued as a fresh opcode, and it moves
 * `state_core` off sprite's retired number. The retired catalogue is generated
 * into ops/generated/ops_wire.h (GFX_RETIRED_OPS); this file is the one place
 * that turns those rows into a refusal. A retired id is refused in BOTH dialect
 * walks before a length byte is read, with KDP's own reason string, so it can
 * never become an unknown-extension skip in a flagged frame.
 *
 * `pen_rgb888` (83) closes the COLOUR half of the pen, and it is the last one
 * that was missing: fill and stroke carry an RGB565 word, which is lossy
 * relative to the 8-bit palette a host sets at runtime. The op writes three u8
 * channels straight into the half of the pen its `which` field names, and the
 * pen stores channels (gyrfalcon_color.h lk_pen), so every colourless draw
 * above consumes the EXACT token — none of them quantises, and the 565 view
 * survives only as a projection the paint path never uses. The legacy path is
 * untouched byte for byte: `fill`/`stroke` widen their word once, in the
 * setter, through the same gfx_rgb565_to_rgba pen_paint used to call, and
 * 565 -> channels -> 565 is an exact identity over all 65,536 words.
 *
 * THE FOUR NATIVE 8-BIT OPS (0xC5..0xC8: line_rgba, rect_outline_rgba,
 * point_rgba, coverage_blit) carry alpha and RGB888 in their payloads and
 * paint through c_line, c_rect_outline, c_point and c_blit_a8 respectively.
 * They are ADDITIVE: no existing opcode, payload, vector or engine verb moved.
 * Their ink is four u8 fields read into an lk_rgba once, at the op boundary —
 * no gfx_rgb565_from_rgba/to_rgba round trip, because a 565 word changes an
 * 8-bit token such as (80,140,255) into (82,142,255) and those low bits decide
 * dither decisions on the RGB222 panel. The work pixels are therefore exactly
 * what a direct call to the named verb paints. These are native wire ops, not
 * sketch imports and not new rasterisers: rect_outline is still the engine's
 * four-bar fold, the coverage mask still goes through c_plot and the clip and
 * dirty bookkeeping the verb already owns.
 *
 * THE RESOURCE STORE (opcodes 0x80..0x84: res_declare, res_chunk, res_commit,
 * res_evict, font_face) is the newest addition, and it REPLACES a refusal.
 * Those five rows used to read "resource streaming belongs to the host, not the
 * renderer" and "there is no glyph atlas store; text uses the built-in 6x8
 * face", and `blit` read "the renderer has no resource store to blit from".
 * They were honest: the store did not exist. It does now
 * (include/gyrfalcon_res.h, src/res_store.c), and the four streaming ops feed
 * it exactly as docs/KDP.md §4 orders while `blit` and `text` read it.
 *
 * The store is the CALLER'S, not the canvas': `gfx_exec_frame` keeps its
 * signature and passes no store, so every existing caller sees byte-identical
 * behaviour (an image with no store draws nothing, which is §4 rule 3 anyway,
 * and a text run with no store uses the built-in face exactly as before), while
 * `gfx_exec_frame_res` takes one and makes the resources reachable. It is
 * allocated by the caller rather than embedded in lk_ccanvas for a measured
 * reason stated in the header: leafOS embeds lk_ccanvas by value in lk_core and
 * gates lk_core's exact size.
 *
 * WHAT THIS FILE DOES AND DOES NOT DO with a resource. It decodes the wire,
 * calls the store, and then draws through the store's two draw loops — which
 * write through c_plot, the engine's one work writer, so the clip stack, the
 * round aperture, the dirty mask and the cost record see every resource pixel.
 * There is NO second glyph rasteriser (an atlas is a table the producer
 * streams, and `text` reads its bits) and no image decoder (jpeg/png are stored
 * and refused by name at draw time). Every refusal below is a counted, NAMED
 * skip, in the one channel this file already had: a missing resource draws
 * NOTHING rather than blanking the frame (docs/KDP.md §4 rule 3).
 */
#include "gyrfalcon_ops.h"

#include "gyrfalcon_res.h"

/* Byte length the executor will copy out of a text op before rendering it.
 * The wire's `len` is a u8, so 255 is the whole domain — this is not a
 * truncation, it is the buffer being exactly as big as the field can be.
 * c_text needs a NUL-terminated string and the wire blob is not terminated,
 * so the copy is required; it is a bounded stack frame, never an allocation. */
#define GFX_OPS_TEXT_CAP 255

/* The vertex buffers in this file are sized for the WHOLE domain of the wire's
 * u8 count, so a count can never exceed them and a runtime bound check is dead
 * code. It used to be written as one anyway, on purpose, so a cap that moved
 * below the field's domain would still be enforced — and that is exactly what
 * made gyrfalcon uncompilable for ARM: GCC proves the comparison always false
 * under -Wtype-limits (inside -Wextra) and this tree is -Werror. AppleClang did
 * not warn, so the host gate never saw it and only a cross build did.
 *
 * Keeping the guarantee and dropping the dead branch: if either cap ever moves
 * below the field's domain, THIS FILE STOPS COMPILING, on every target, which is
 * a louder and earlier failure than a refusal an op could only reach in theory. */
_Static_assert(C_POLY_MAX_VERTICES >= 255U, "C_POLY_MAX_VERTICES must cover the whole u8 vertex-count domain (the polygon buffer is sized for it)");
_Static_assert(C_CURVE_MAX_POINTS >= 255U, "C_CURVE_MAX_POINTS must cover the whole u8 point-count domain (the curve buffer is sized for it)");

typedef struct {
  uint8_t opcode;
  uint8_t supported;
  const char *reason; /* NULL only when supported */
} op_class;

/* One row per wire opcode in ops/ops.json. Keep this list in the same spirit
 * as the table itself: if an opcode has no row, the gate goes red, and adding
 * an op to ops.json without classifying it here is a build error rather than a
 * silent run-time skip. */
static const op_class g_class[] = {
    {GFX_OP_END_FRAME, 1, NULL},
    {GFX_OP_CLEAR, 1, NULL},
    {GFX_OP_FILL_RECT, 1, NULL},
    {GFX_OP_ROUND_RECT, 1, NULL}, /* c_round_rect: a true rounded rect */
    {GFX_OP_CIRCLE, 1, NULL},
    {GFX_OP_LINE, 1, NULL}, /* width 1; a wider line skips at run time */
    {GFX_OP_TRIANGLE, 1, NULL}, /* c_triangle: top-left rule, see the header */
    {GFX_OP_GRADIENT_LINEAR, 0,
     "the engine's gradient paint is axis-aligned with two endpoints, so an "
     "arbitrary stop list is not expressible"},
    {GFX_OP_GRADIENT_RADIAL, 0,
     "the engine has no radial gradient paint"},
    {GFX_OP_CD_DISC, 1, NULL},
    {GFX_OP_CLIP, 1, NULL},
    {GFX_OP_CLIP_RESET, 1, NULL},
    {GFX_OP_BLEND_MODE, 1, NULL}, /* c_blend_mode: a reserved mode skips */
    {GFX_OP_TRANSFORM, 1, NULL}, /* src/xform.c; extent-defined ops refuse */
    {GFX_OP_TRANSFORM_RESET, 1, NULL}, /* reset with no transform is harmless */
    /* The eight state ops. push/pop scope it (c_state_push/c_state_pop,
     * src/pstate.c), fill/no_fill/stroke/no_stroke write the pen (c_pen_*),
     * and ring/arc read it — no colour and no thickness on the wire, by the
     * table's rule that a new draw op carries none. */
    {GFX_OP_PUSH, 1, NULL}, /* a ninth push at capacity is a named skip */
    {GFX_OP_POP, 1, NULL},  /* a pop below the frame base is a named skip */
    {GFX_OP_FILL, 1, NULL},
    {GFX_OP_NO_FILL, 1, NULL},
    {GFX_OP_STROKE, 1, NULL},
    {GFX_OP_NO_STROKE, 1, NULL},
    {GFX_OP_RING, 1, NULL}, /* c_ring, in the pen's stroke */
    {GFX_OP_ARC, 1, NULL},  /* c_arc, in the pen's stroke */
    {GFX_OP_ELLIPSE, 1, NULL}, /* c_ellipse, in the pen's FILL (fill off = no pixels) */
    {GFX_OP_POLYGON, 1, NULL}, /* c_polygon: triangle's top-left rule, one vertex blob */
    {GFX_OP_CURVE, 1, NULL}, /* c_curve: tessellates, then fills THROUGH c_polygon */
    {GFX_OP_PEN_ALPHA, 1, NULL}, /* c_pen_set_alpha: enables nothing, draws no pixel */
    {GFX_OP_PEN_RGB888, 1, NULL}, /* c_pen_set_rgb888: a `which` outside 0/1 skips */
    {GFX_OP_STROKE_STYLE, 1, NULL}, /* c_pen_set_style: state only; per-stroke blend at the draw */
    {GFX_OP_RES_DECLARE, 1, NULL}, /* src/res_store.c; over budget = named skip */
    {GFX_OP_RES_CHUNK, 1, NULL},   /* contiguous, inside the declared size */
    {GFX_OP_RES_COMMIT, 1, NULL},  /* KDP §4 rule 2: the drawable barrier */
    {GFX_OP_RES_EVICT, 1, NULL},   /* rule 4: frees the slot and its payload */
    {GFX_OP_FONT_FACE, 1, NULL},   /* KDP §5: a face, its atlas flag, fallback */
    {GFX_OP_INPUT_DESC, 0, "input is the host's, and it does not affect pixels"},
    {GFX_OP_INPUT_STATE, 0, "input is the host's, and it does not affect pixels"},
    /* THE ONE TEXT OP (wire v4; reserved ids since v5): text, text_angle and
     * text_styled were retired
     * into it, so a run carries its ink, angle, alignment and palette slot on
     * one opcode. Upright runs draw through the retired text_styled body below;
     * a rotated run is a counted, named skip — never approximated by an upright
     * draw, which would put unrotated glyphs where a rotated run was asked
     * for. */
    {GFX_OP_TEXT_RUN, 1, NULL}, /* c_text / a committed atlas, upright only */
    {GFX_OP_PALETTE_SET, 1, NULL}, /* three 8-bit slots in per-frame state */
    {GFX_OP_LINE_RGBA, 1, NULL}, /* c_line, with an exact 8-bit lk_rgba */
    {GFX_OP_RECT_OUTLINE_RGBA, 1, NULL}, /* c_rect_outline's four-bar fold */
    {GFX_OP_POINT_RGBA, 1, NULL}, /* c_point, with an exact 8-bit lk_rgba */
    {GFX_OP_COVERAGE_BLIT, 1, NULL}, /* c_blit_a8, with a frame-local mask */
    {GFX_OP_IMAGE, 1, NULL},   /* 1:1 any format, the scaler, or the rotator */
    /* THE STATE CHANNEL (wire v4, additive; re-numbered in v5): a TLV record in
     * the frame instead
     * of a hand-mirrored side buffer. Supported and no pixel, like palette_set:
     * the fields are the CORE's (state_core) or the SHELL's (state_host) and
     * the rasteriser owns neither, so the executor's part is the one thing it
     * is entitled to do — the structure is checked in pass 1 (a record that is
     * not a whole (id, width, value[width]) walk is MALFORMED, never a guessed
     * extent) and nothing is applied. Input state is deliberately NOT in either
     * record: input_state (0xC1) already carries it. */
    {GFX_OP_STATE_CORE, 1, NULL}, /* lk_core state, TLV record, no pixel */
    {GFX_OP_STATE_HOST, 1, NULL}, /* shell facts, TLV record, no pixel */
};

#define CLASS_COUNT (sizeof(g_class) / sizeof(g_class[0]))

/* The RESERVED ids, not a second classification table: a retired opcode is
 * refused by name before either dialect walk reads a payload length, so a
 * flagged frame cannot downgrade it to an unknown-extension skip. Every row is
 * generated from ops.json wire.retired; neither the numbers nor the names are
 * retyped here. */
typedef struct {
  uint8_t opcode;
  const char *name;
  const char *replacement;
} retired_op;

static const retired_op g_retired[] = {
#define GFX_RETIRED_ROW(ident, name, replacement) \
  {(uint8_t)(ident), name, replacement},
GFX_RETIRED_OPS
#undef GFX_RETIRED_ROW
};

#define RETIRED_COUNT (sizeof(g_retired) / sizeof(g_retired[0]))

static const retired_op *find_retired(uint8_t opcode) {
  size_t i;
  for (i = 0U; i < RETIRED_COUNT; ++i) {
    if (g_retired[i].opcode == opcode) {
      return &g_retired[i];
    }
  }
  return NULL;
}

const char *gfx_op_retired_name(uint8_t opcode) {
  const retired_op *row = find_retired(opcode);
  return (row != NULL) ? row->name : NULL;
}

const char *gfx_op_retired_replacement(uint8_t opcode) {
  const retired_op *row = find_retired(opcode);
  return (row != NULL) ? row->replacement : NULL;
}

static const op_class *classify(uint8_t opcode) {
  size_t i;
  for (i = 0U; i < CLASS_COUNT; ++i) {
    if (g_class[i].opcode == opcode) {
      return &g_class[i];
    }
  }
  return NULL;
}

int gfx_op_supported(uint8_t opcode) {
  const op_class *entry = classify(opcode);
  return (entry != NULL && entry->supported != 0U) ? 1 : 0;
}

const char *gfx_op_unsupported_reason(uint8_t opcode) {
  const op_class *entry = classify(opcode);
  if (find_retired(opcode) != NULL) {
    /* KDP's reason, byte for byte: a producer sees the same refusal whether
     * the frame was decoded by kdp_frame_decode or by this executor. */
    return GFX_EXEC_RETIRED_REASON;
  }
  if (entry == NULL) {
    return "opcode is not in the KDP v5 table";
  }
  return entry->reason;
}

size_t gfx_op_class_count(void) { return CLASS_COUNT; }

uint8_t gfx_op_class_opcode(size_t index) {
  if (index >= CLASS_COUNT) {
    return 0xFFU; /* not a KDP v5 opcode: the caller asked past the table */
  }
  return g_class[index].opcode;
}

/* Clip and state bookkeeping. The canvas owns a push/pop stack for each; the
 * wire's `clip` sets a rect and `clip_reset` clears it, `push`/`pop` open and
 * close a state scope. Mapping a set onto a push is safe only if the matching
 * reset unwinds exactly what this frame pushed: a reset that popped blindly
 * would eat a clip the HOST had installed before the frame, so the frame
 * records the depth it started at and never pops past it. The same applies to
 * the state stack (`state_depth`), for the same reason. */
typedef struct {
  lk_ccanvas *canvas;
  /* The caller's resource store, or NULL when the caller used gfx_exec_frame
   * rather than gfx_exec_frame_res. NULL is not a degraded mode: it is a host
   * that streams nothing, and every resource op then refuses by name while
   * `text` uses the built-in face and `blit` draws nothing — both of which are
   * exactly what docs/KDP.md §4 rule 3 asks for when a resource is absent. */
  gfx_res_store *res;
  /* Three generic RGB slots, written by GFX_OP_PALETTE_SET and read by
   * GFX_OP_TEXT_RUN through its `slot` field, which is what the retired
   * text_styled row used to be the only reader of. Frame-scoped and alpha 255:
   * a state op in
   * one frame cannot tint the next, and a palette word carries no coverage. */
  lk_rgba palette[3];
  int base_clip_depth;
  int pushed;
  int base_state_depth;
  /* Counted refusals this frame: a ninth push, and a pop with no scope open.
   * Both keep the frame running; the counters are what makes them visible
   * instead of silent. */
  int state_refused;
  int state_underflow;
} exec_state;

/* ---- The transform stage: refusals, and the one place vertices are mapped
 *
 * SCOPE, and the reason it is a SPLIT rather than "all or nothing": a
 * primitive defined by vertices (a segment's two endpoints, a triangle's
 * three, a polygon's n, a curve's control points) is transformed by moving
 * those vertices, and the verb's own fill rule, clip, aperture, dirty
 * bookkeeping and touched count are untouched — the matrix changes WHICH
 * pixels are inside, never how a pixel is written. A primitive defined by an
 * axis-aligned EXTENT (x,y,w,h or cx,cy + radius, or a glyph box) has no
 * vertices to move: under a rotation its rows become sheared spans, which is
 * inverse mapping and a different rasteriser. Until that exists, an extent op
 * is REFUSED — counted, named, no pixels — instead of drawn as if the matrix
 * were not there.
 *
 * Returned ONCE per emission, before the op's own gates, so the reason a
 * producer sees names the transform rather than the payload. NULL means "the
 * op may proceed". A NULL `m` cannot reach here: c_xform reads the identity for
 * a NULL canvas, and the identity refuses nothing. */
static const char *xform_refusal(const lk_xform *m, uint8_t opcode) {
  int identity = lk_xform_is_identity(m);

  switch (opcode) {
  case GFX_OP_FILL_RECT:
    if (identity) {
      return NULL;
    }
    return "fill_rect: a non-identity transform is not applied to an extent";
  case GFX_OP_ROUND_RECT:
    if (identity) {
      return NULL;
    }
    return "round_rect: a non-identity transform is not applied to an extent";
  case GFX_OP_CIRCLE:
    if (identity) {
      return NULL;
    }
    return "circle: a non-identity transform is not applied to an extent";
  case GFX_OP_ELLIPSE:
    if (identity) {
      return NULL;
    }
    return "ellipse: a non-identity transform is not applied to an extent";
  case GFX_OP_TEXT_RUN:
    /* THE ONE TEXT OP: text, text_angle and text_styled were retired into it,
     * and they were all glyph boxes — an extent with no vertices to move — so
     * the merged row inherits `text`'s refusal rather than gaining a mapping
     * its rasteriser does not have. */
    if (identity) {
      return NULL;
    }
    return "text_run: a non-identity transform is not applied to a glyph box";
  case GFX_OP_COVERAGE_BLIT:
    if (identity) {
      return NULL;
    }
    return "coverage_blit: a non-identity transform is not applied to an extent";
  case GFX_OP_IMAGE:
    /* A scaled destination box is still an axis-aligned extent, and the
     * source box has no vertices to move. The loop's edge-to-edge map is its
     * own integer mapping, not a canvas matrix: a second transform path is
     * refused by name here as it is for every other extent. A rotated image
     * carries its own
     * inverse rotation inside the committed box, which is also not the
     * canvas matrix, so the refusal covers both branches. */
    if (identity) {
      return NULL;
    }
    return "image: a non-identity transform is not applied to an extent";
  case GFX_OP_CD_DISC:
    if (identity) {
      return NULL;
    }
    return "cd_disc: a non-identity transform is not applied to an extent";
  case GFX_OP_RECT_OUTLINE_RGBA:
    if (identity) {
      return NULL;
    }
    return "rect_outline_rgba: a non-identity transform is not applied to an extent";
  case GFX_OP_RING:
    if (lk_xform_is_translation(m)) {
      return NULL; /* the centre is a vertex; r and the angles are invariant */
    }
    return "ring: the transform matrix is not a pure translation";
  case GFX_OP_ARC:
    if (lk_xform_is_translation(m)) {
      return NULL; /* centre moves; r, weight and the BAM16 angles do not */
    }
    return "arc: the transform matrix is not a pure translation";
  case GFX_OP_LINE:
  case GFX_OP_LINE_RGBA:
  case GFX_OP_POINT_RGBA:
  case GFX_OP_TRIANGLE:
  case GFX_OP_POLYGON:
  case GFX_OP_CURVE:
    if (!lk_xform_is_singular(m)) {
      return NULL;
    }
    /* Legal state, undrawable content: the vertex set collapses onto a line or
     * a point, so no vertex-defined primitive has an interior. Refusing here
     * (counted, named) is the difference between "the frame said so" and "the
     * verb silently drew nothing", which is the same distinction the curve
     * tessellator's refusals are made for. */
    return "the transform matrix is singular (determinant 0): the vertex set "
           "has no interior";
  default:
    /* clear (no geometry: it fills the panel), the state ops, the clip stack,
     * blend mode and transform itself are geometry-free and unaffected. */
    return NULL;
  }
}

/* Map `count` (x, y) pairs in place through `m`. BOTH coordinates are read
 * before either is written, so each mapped vertex is a function of the ORIGINAL
 * vertex — mapping y after x would make the result depend on the write order,
 * which is the second face of the "round twice" bug. The values stay in the
 * int16 domain because lk_xform_map_* saturates there (gyrfalcon.h), which is
 * also the domain the vertex verbs take. */
static void xform_map_pairs(const lk_xform *m, int16_t *xy, int count) {
  int i;
  for (i = 0; i < count; ++i) {
    int x = (int)xy[2 * i];
    int y = (int)xy[2 * i + 1];
    xy[2 * i] = (int16_t)lk_xform_map_x(m, x, y);
    xy[2 * i + 1] = (int16_t)lk_xform_map_y(m, x, y);
  }
}

/* THE ONE PLACE A PEN BECOMES A PAINT.
 *
 * Every pen-consuming draw goes through here — ring and arc (stroke), ellipse,
 * polygon, curve (fill), and the two colour-bearing survivors fill_rect and
 * circle (their wire colour, the pen's alpha) — so the pen's ALPHA is applied
 * once, in one expression, and there is no draw that can quietly skip it. A
 * second `gfx_rgb565_to_rgba(...)` call in a new case is exactly how an alpha
 * gets dropped on one shape while its neighbours composite properly, which is
 * why the helper exists rather than seven copies of two lines.
 *
 * The INK arrives already resolved by the pen's own accessor
 * (c_pen_fill_rgba / c_pen_stroke_rgba), and that is a second reason this is
 * the only place a pen becomes a paint: the pen stores 8-BIT channels
 * (gyrfalcon_color.h lk_pen), so the colour a draw paints is the colour a
 * producer set, with no 565 quantisation anywhere on the path — the lossy
 * projection exists only as c_pen_fill_colour/c_pen_stroke_colour, which no
 * draw uses (see the pen_rgb888 case below).
 *
 * The accessors answer a = 255 — a solid ink has no coverage of its own — so
 * the pen's alpha is the coverage the wire carries, and it is written over
 * that 255 here. At the default alpha 255 this is a no-op on the byte and
 * every frame drawn before the op existed is unchanged, which is what makes
 * the default cost nothing (proved by frame hash, not by a fast path).
 *
 * The ink is passed in rather than read here because the stroke and the fill
 * are two different colours on one pen; the alpha is the one number they
 * share. A paint is resolved ONCE at the op boundary (never per pixel) — the
 * verbs take an lk_cpaint, they do not know a pen exists. */
static lk_cpaint pen_paint(const lk_ccanvas *c, lk_rgba ink) {
  ink.a = (uint8_t)c_pen_alpha(c);
  return lk_cpaint_solid(ink);
}

/* text_styled's origin. The width is the run's byte length times the RESOLVED
 * face's cell width, so the arithmetic stays with the caller's alignment enum
 * instead of being hand-computed at every call site. align 0 (and anything
 * outside the enum) leaves x alone; 1 halves the last cell's pixel; 2 moves
 * the whole run to the left of x. */
static int styled_text_x(int x, int width, uint8_t align) {
  if (align == 1U) {
    return x - width / 2;
  }
  if (align == 2U) {
    return x - width;
  }
  return x;
}

/* The four native 8-bit ops carry their ink in this order: r, g, b, a.
 * One helper, so a channel cannot be swapped in one of the four cases, and
 * no widening through RGB565 exists anywhere on the path. */
static lk_rgba wire_rgba(const uint8_t *p, size_t r_off) {
  lk_rgba ink;
  ink.r = gfxi_get_u8(p + r_off);
  ink.g = gfxi_get_u8(p + r_off + 1U);
  ink.b = gfxi_get_u8(p + r_off + 2U);
  ink.a = gfxi_get_u8(p + r_off + 3U);
  return ink;
}

/* Draw one op. Returns 1 when it reached the canvas, 0 when it must be skipped
 * for a payload reason, in which case `*why` names the reason. */
static int draw_op(exec_state *state, uint8_t opcode, const uint8_t *p,
                   const char **why) {
  lk_ccanvas *c = state->canvas;
  const lk_xform *m = c_xform(c);
  const char *xform_why = xform_refusal(m, opcode);
  lk_rgba colour;

  if (xform_why != NULL) {
    *why = xform_why;
    return 0;
  }

  switch (opcode) {
  case GFX_OP_CLEAR:
    colour = gfx_rgb565_to_rgba(gfxi_get_u16(p + GFX_OP_CLEAR_COLOUR_OFF));
    c_clear(c, colour);
    return 1;

  case GFX_OP_FILL_RECT:
    /* THE p5 RECT (wire v4): the retired pen_rect was folded into this row, so
     * the rect a pen-driven producer emits carries the p5 fill colour here and
     * takes its COVERAGE from the pen. The ink is therefore built by
     * pen_paint, the one place a pen becomes a paint: at the default alpha 255
     * that is byte-identical to the lk_cpaint_solid call this case used to
     * make, and at 128 the same box composites at half coverage, which is what
     * p5's fill() means. The wire colour stays authoritative: this op carries
     * its own ink, so the pen's fill ENABLE bit is not a gate here (that bit
     * gates the colourless draws — ellipse, polygon, curve, ring, arc), and a
     * fill_rect after `no_fill` still draws, exactly as it did in v3. */
    colour = gfx_rgb565_to_rgba(gfxi_get_u16(p + GFX_OP_FILL_RECT_COLOUR_OFF));
    c_rect(c, (int)gfxi_get_i16(p + GFX_OP_FILL_RECT_X_OFF),
           (int)gfxi_get_i16(p + GFX_OP_FILL_RECT_Y_OFF),
           (int)gfxi_get_u16(p + GFX_OP_FILL_RECT_W_OFF),
           (int)gfxi_get_u16(p + GFX_OP_FILL_RECT_H_OFF),
           pen_paint(c, colour));
    return 1;

  case GFX_OP_ROUND_RECT:
    /* c_round_rect clamps the wire's u8 radius to min(w,h)/2 itself, and
     * radius 0 is the plain rect, so the op needs no reinterpreting here. */
    colour =
        gfx_rgb565_to_rgba(gfxi_get_u16(p + GFX_OP_ROUND_RECT_COLOUR_OFF));
    c_round_rect(c, (int)gfxi_get_i16(p + GFX_OP_ROUND_RECT_X_OFF),
                 (int)gfxi_get_i16(p + GFX_OP_ROUND_RECT_Y_OFF),
                 (int)gfxi_get_u16(p + GFX_OP_ROUND_RECT_W_OFF),
                 (int)gfxi_get_u16(p + GFX_OP_ROUND_RECT_H_OFF),
                 (int)gfxi_get_u8(p + GFX_OP_ROUND_RECT_RADIUS_OFF),
                 lk_cpaint_solid(colour));
    return 1;

  case GFX_OP_TRIANGLE: {
    /* THE MAPPING, and where it bites: the three VERTICES go through the
     * matrix (src/xform.c) before c_triangle sees them. Nothing else about the
     * draw changes — the top-left rule, the winding normalisation, the bbox
     * ceiling, the clip, the aperture and the dirty bookkeeping are the verb's,
     * so a transformed triangle is the same triangle in different places. At
     * the identity the inverse-mapped value is the input value EXACTLY
     * (gyrfalcon.h), which is why every committed golden still hashes.
     */
    int x0 = (int)gfxi_get_i16(p + GFX_OP_TRIANGLE_X0_OFF);
    int y0 = (int)gfxi_get_i16(p + GFX_OP_TRIANGLE_Y0_OFF);
    int x1 = (int)gfxi_get_i16(p + GFX_OP_TRIANGLE_X1_OFF);
    int y1 = (int)gfxi_get_i16(p + GFX_OP_TRIANGLE_Y1_OFF);
    int x2 = (int)gfxi_get_i16(p + GFX_OP_TRIANGLE_X2_OFF);
    int y2 = (int)gfxi_get_i16(p + GFX_OP_TRIANGLE_Y2_OFF);
    colour =
        gfx_rgb565_to_rgba(gfxi_get_u16(p + GFX_OP_TRIANGLE_COLOUR_OFF));
    c_triangle(c, lk_xform_map_x(m, x0, y0), lk_xform_map_y(m, x0, y0),
               lk_xform_map_x(m, x1, y1), lk_xform_map_y(m, x1, y1),
               lk_xform_map_x(m, x2, y2), lk_xform_map_y(m, x2, y2),
               lk_cpaint_solid(colour));
    return 1;
  }

  case GFX_OP_CIRCLE:
    /* THE p5 CIRCLE (wire v4): the retired pen_disc was folded into this row,
     * and
     * the disc rule did not move — c_disc is still the engine's one integer
     * lattice (dx*dx + dy*dy <= r*r, docs/DISPLAY.md 8.1). What the merged row
     * gains is the pen's alpha, applied by pen_paint exactly as fill_rect does:
     * 255 reproduces v3's frame byte for byte, 128 half-covers it, and r 0 is
     * still not a skip — the verb keeps its own unit pixel. Like fill_rect this
     * op carries its own ink, so the pen's fill enable bit does not gate it. */
    colour = gfx_rgb565_to_rgba(gfxi_get_u16(p + GFX_OP_CIRCLE_COLOUR_OFF));
    c_disc(c, (int)gfxi_get_i16(p + GFX_OP_CIRCLE_CX_OFF),
           (int)gfxi_get_i16(p + GFX_OP_CIRCLE_CY_OFF),
           (int)gfxi_get_u16(p + GFX_OP_CIRCLE_R_OFF), pen_paint(c, colour));
    return 1;

  case GFX_OP_LINE:
    /* c_line is a one-pixel Bresenham run. A wider line has no engine verb, and
     * faking it with parallel runs would not match a mirror that draws a thick
     * line properly, so it is skipped with a reason instead. */
    if (gfxi_get_u8(p + GFX_OP_LINE_WIDTH_OFF) != 1U) {
      *why = "line width other than 1 has no engine verb";
      return 0;
    }
    {
      /* Both ENDPOINTS are vertices, so both go through the matrix; the
       * Bresenham walk, the clip and the aperture are the verb's. The mapped
       * pair is saturated to the 16-bit vertex domain (gyrfalcon.h), which also
       * bounds this walk to the wire's own coordinate domain. */
      int x0 = (int)gfxi_get_i16(p + GFX_OP_LINE_X0_OFF);
      int y0 = (int)gfxi_get_i16(p + GFX_OP_LINE_Y0_OFF);
      int x1 = (int)gfxi_get_i16(p + GFX_OP_LINE_X1_OFF);
      int y1 = (int)gfxi_get_i16(p + GFX_OP_LINE_Y1_OFF);
      colour = gfx_rgb565_to_rgba(gfxi_get_u16(p + GFX_OP_LINE_COLOUR_OFF));
      c_line(c, lk_xform_map_x(m, x0, y0), lk_xform_map_y(m, x0, y0),
             lk_xform_map_x(m, x1, y1), lk_xform_map_y(m, x1, y1),
             lk_cpaint_solid(colour));
    }
    return 1;

  case GFX_OP_TEXT_RUN: {
    /* THE ONE TEXT OP (wire v4). The retired text, text_angle and text_styled
     * rows were folded into this one, and this body is the
     * retired text_styled case re-addressed to TEXT_RUN's generated offsets —
     * x 0, y 2, font 4, size 5, colour 6, angle 8, align 10, slot 11, n 12,
     * payload 13 — so the upright run keeps the pixels it always had.
     *
     * THE ANGLE IS A NAMED SKIP, not an approximation. The engine has no
     * rotated-text verb: c_text and the committed-atlas loop both draw upright
     * glyph runs, and this build does not rotate its glyph path. Drawing
     * upright glyphs where a rotated run was asked for would be a picture that
     * lies, so a nonzero angle is counted, named, and changes no pixel,
     * palette slot or canvas state — the frame continues, which is the same
     * channel every other undoable emission in this file uses.
     *
     * THE FACE is resolved in docs/KDP.md §5's order. (1) A committed glyph
     * atlas for this font id, when its FONT_FACE set HAS_ATLAS — and then (3)
     * the same for the face its `fallback_font_id` names, walked as a chain.
     * gfx_res_view_atlas answers 0 when that chain ends, which is the cue for
     * (4) the system face, and the system face here is the built-in 6x8 table.
     * Step (2), "a local font matching family + weight + flags", has no
     * registry in this engine: its only local face IS that system face, so a
     * match there could only shadow a streamed atlas.
     *
     * What this is NOT: a second glyph rasteriser. The atlas is a table of
     * one-bit cells the producer streamed (include/gyrfalcon_res.h states the
     * format), and the run is plotted by the same `c_plot` per inked pixel that
     * c_text uses for font_6x8 — ONE coverage rule, two tables. An unmapped
     * code point advances and draws nothing: no '?' is invented, because the
     * substitute glyph belongs to the other face.
     *
     * `size` keeps text's one drawable value 1 and every other size is a
     * counted, named skip; `align` outside {0,1,2} leaves x alone, as
     * text_styled always did. */
    char text[GFX_OPS_TEXT_CAP + 1];
    gfx_res_view atlas;
    lk_rgba transparent;
    lk_rgba ink;
    uint8_t font = gfxi_get_u8(p + GFX_OP_TEXT_RUN_FONT_OFF);
    uint8_t size = gfxi_get_u8(p + GFX_OP_TEXT_RUN_SIZE_OFF);
    uint8_t align = gfxi_get_u8(p + GFX_OP_TEXT_RUN_ALIGN_OFF);
    uint8_t slot = gfxi_get_u8(p + GFX_OP_TEXT_RUN_SLOT_OFF);
    uint8_t len = gfxi_get_u8(p + GFX_OP_TEXT_RUN_N_OFF);
    int16_t angle = gfxi_get_i16(p + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF);
    int x = (int)gfxi_get_i16(p + GFX_OP_TEXT_RUN_X_OFF);
    int y = (int)gfxi_get_i16(p + GFX_OP_TEXT_RUN_Y_OFF);
    int width;
    uint8_t i;

    if (angle != 0) {
      *why = "text_run: the engine has no rotated-text verb";
      return 0;
    }
    if (size != 1U) {
      *why = "text_run: `size` other than 1 has no engine verb";
      return 0;
    }
    for (i = 0U; i < len; ++i) {
      text[i] = (char)p[GFX_OP_TEXT_RUN_PAYLOAD + i];
    }
    text[len] = '\0';
    /* A slot below three names the palette; everything else falls back to
     * the inline 565 word, so a run needs no state at all. The palette
     * keeps full 8-bit tokens - the same reason pen_rgb888 exists. */
    ink = (slot < 3U) ? state->palette[slot]
                      : gfx_rgb565_to_rgba(
                            gfxi_get_u16(p + GFX_OP_TEXT_RUN_COLOUR_OFF));

    /* The face chain is the retired `text` op's, verbatim: committed atlas
     * first, built-in 6x8 otherwise, with no substitute glyph in an atlas it
     * does not map. */
    if (gfx_res_view_atlas(state->res, font, &atlas)) {
      width = (int)len * (int)atlas.data[0];
      gfx_res_draw_text(c, styled_text_x(x, width, align), y, &atlas, text,
                        ink);
      return 1;
    }
    /* Steps (2) and (4) of the §5 order COLLAPSE onto the same face in this
     * engine: its one local face is the built-in 6x8 table, and that table is
     * also its system face, so a font id with no committed atlas — and no
     * fallback that has one — is DRAWN with the system face. Metrics differ
     * between substitute and final face, and §5 already tells clients to
     * re-layout on atlas commit. */
    width = (int)len * 6;
    transparent.r = 0U;
    transparent.g = 0U;
    transparent.b = 0U;
    transparent.a = 0U;
    /* Unset glyph cells composite nothing (opaque == 0): the wire carries one
     * colour, so text is drawn as ink, not as an opaque box. */
    c_text(c, styled_text_x(x, width, align), y, LK_FONT_6X8, text, ink,
           transparent, 0);
    return 1;
  }

  case GFX_OP_PALETTE_SET: {
    /* State, not a draw: three exact RGB888 triples become three opaque
     * lk_rgba slots. The indices are generic; the executor knows no consumer
     * token names and adds no conversion here. */
    static const uint8_t off[3] = {
        GFX_OP_PALETTE_SET_R0_OFF, GFX_OP_PALETTE_SET_R1_OFF,
        GFX_OP_PALETTE_SET_R2_OFF};
    uint8_t i;
    for (i = 0U; i < 3U; ++i) {
      state->palette[i].r = gfxi_get_u8(p + off[i]);
      state->palette[i].g = gfxi_get_u8(p + off[i] + 1U);
      state->palette[i].b = gfxi_get_u8(p + off[i] + 2U);
      state->palette[i].a = 255U;
    }
    return 1;
  }

  case GFX_OP_STATE_CORE:
  case GFX_OP_STATE_HOST:
    /* THE STATE CHANNEL: a frame-locked TLV record whose field roster belongs
     * to the CORE (GFX_OP_STATE_CORE) or to the SHELL (GFX_OP_STATE_HOST), not to
     * this rasteriser — so there is nothing to apply and no pixel to write,
     * exactly as palette_set above. What the executor does own it has already
     * done in pass 1: the record is walked as (id, width, value[width]) there,
     * and a partial triple or a width that overruns the record is MALFORMED
     * before a pixel moves. An id this build does not know is NOT an error — a
     * consumer skipping it by its declared width is the point of the channel —
     * so no field is read here and no record byte is interpreted. Input state
     * is in neither record: input_state (0xC1) already carries it. */
    return 1;

  case GFX_OP_LINE_RGBA: {
    /* Both endpoints are vertices: the matrix maps them once each, and at the
     * identity lk_xform_map_* answers the input exactly, so this is the same
     * c_line call a direct producer makes. The 565-widening `line` (0x05) is
     * untouched; this row carries the four channels the word would have lost. */
    int x0 = (int)gfxi_get_i16(p + GFX_OP_LINE_RGBA_X0_OFF);
    int y0 = (int)gfxi_get_i16(p + GFX_OP_LINE_RGBA_Y0_OFF);
    int x1 = (int)gfxi_get_i16(p + GFX_OP_LINE_RGBA_X1_OFF);
    int y1 = (int)gfxi_get_i16(p + GFX_OP_LINE_RGBA_Y1_OFF);
    lk_rgba ink = wire_rgba(p, GFX_OP_LINE_RGBA_R_OFF);
    c_line(c, lk_xform_map_x(m, x0, y0), lk_xform_map_y(m, x0, y0),
           lk_xform_map_x(m, x1, y1), lk_xform_map_y(m, x1, y1),
           lk_cpaint_solid(ink));
    return 1;
  }

  case GFX_OP_RECT_OUTLINE_RGBA:
    /* The verb owns the four bars, the t*2 overlap fold and the clip; t and
     * the ink are passed through, never clamped or quantised here. */
    c_rect_outline(c, (int)gfxi_get_i16(p + GFX_OP_RECT_OUTLINE_RGBA_X_OFF),
                   (int)gfxi_get_i16(p + GFX_OP_RECT_OUTLINE_RGBA_Y_OFF),
                   (int)gfxi_get_u16(p + GFX_OP_RECT_OUTLINE_RGBA_W_OFF),
                   (int)gfxi_get_u16(p + GFX_OP_RECT_OUTLINE_RGBA_H_OFF),
                   (int)gfxi_get_u8(p + GFX_OP_RECT_OUTLINE_RGBA_T_OFF),
                   lk_cpaint_solid(wire_rgba(p, GFX_OP_RECT_OUTLINE_RGBA_R_OFF)));
    return 1;

  case GFX_OP_POINT_RGBA: {
    /* One vertex, one shared-plot pixel, with the exact lk_rgba the verb
     * takes — not an lk_cpaint and not a 565 word. */
    int x = (int)gfxi_get_i16(p + GFX_OP_POINT_RGBA_X_OFF);
    int y = (int)gfxi_get_i16(p + GFX_OP_POINT_RGBA_Y_OFF);
    c_point(c, lk_xform_map_x(m, x, y), lk_xform_map_y(m, x, y),
            wire_rgba(p, GFX_OP_POINT_RGBA_R_OFF));
    return 1;
  }

  case GFX_OP_COVERAGE_BLIT: {
    /* A frame-local coverage blob, not a resource: the mask bytes begin at
     * the fixed payload's end and the row's `n` was already proved present by
     * pass 1. stride is the verb's own row pitch; cov == 0 skips a pixel in
     * c_blit_a8 exactly as it does for a direct caller. The only gate here is
     * the blob bound the verb cannot know about: without it a malformed frame
     * could make c_blit_a8 read past the bytes this op owns. */
    const uint16_t w = gfxi_get_u16(p + GFX_OP_COVERAGE_BLIT_W_OFF);
    const uint16_t h = gfxi_get_u16(p + GFX_OP_COVERAGE_BLIT_H_OFF);
    const uint16_t stride = gfxi_get_u16(p + GFX_OP_COVERAGE_BLIT_STRIDE_OFF);
    const uint16_t n = gfxi_get_u16(p + GFX_OP_COVERAGE_BLIT_N_OFF);
    if (w > 0U && h > 0U && (size_t)stride >= (size_t)w) {
      const size_t need = (size_t)(h - 1U) * (size_t)stride + (size_t)w;
      if ((size_t)n < need) {
        *why = "coverage_blit: the coverage blob is shorter than the box's rows";
        return 0;
      }
    }
    c_blit_a8(c, (int)gfxi_get_i16(p + GFX_OP_COVERAGE_BLIT_X_OFF),
              (int)gfxi_get_i16(p + GFX_OP_COVERAGE_BLIT_Y_OFF), (int)w, (int)h,
              p + GFX_OP_COVERAGE_BLIT_PAYLOAD, (int)stride,
              lk_cpaint_solid(wire_rgba(p, GFX_OP_COVERAGE_BLIT_R_OFF)));
    return 1;
  }

  case GFX_OP_IMAGE: {
    /* THE ONE IMAGE OP (wire v4): the retired blit was folded into this row, so
     * this case now carries the WHOLE art surface — three samplers selected by
     * (angle, box, format), none of them new:
     *
     *   angle != 0                    -> gfx_res_draw_sprite, the native-box
     *                                    rotator (src/sprite.c), RGB444 only
     *   angle == 0 && box == LOD box   -> gfx_res_draw_image, the retired blit
     *                                    path (src/res_store.c), ANY committed
     *                                    format this build has a decoder for
     *                                    (RGB565, RGB565A, RGB444)
     *   angle == 0 && box != LOD box   -> gfx_res_draw_image_scaled, the
     *                                    axis-aligned scaler (src/image_draw.c),
     *                                    which exists over RGB444 only
     *
     * WHY the 1:1 branch is not just "the scaler with w == sw": the scaler is
     * an edge-to-edge inverse map into an RGB444 texel. It refuses every other
     * format, and even at 1:1 its arithmetic is not the source-pixel copy a
     * blit is. Routing the LOD's own box to the blit verb is what makes a
     * non-RGB444 image DRAW again, which is the whole point of the retirement:
     * a v3 producer's blit and a v4 producer's image at the same box produce
     * the same pixels because they reach the same function.
     *
     * WHY the scaler stays RGB444-only: it is the one scaler that exists. A
     * foreign box on another format would need a second one, and the honest
     * answer to a request for a picture the engine cannot produce is a counted,
     * NAMED refusal rather than a stretched approximation or an unrotated draw
     * that looks right while the op is a lie. Three such refusals, each naming
     * the rule it breaks:
     *
     *   - a non-RGB444 LOD at a box that is not its own: no scaler for that
     *     format;
     *   - a non-RGB444 LOD asked for rotation: no rotated sampler for it;
     *   - any rotated image at a foreign box: a rotation is only defined inside
     *     the LOD's own box.
     *
     * The rotated branch keeps sprite's `flags`/`dither` meaning; the 1:1 and
     * scaled branches keep image's. One bounded-enum check up front covers both
     * because image's known-mask is the superset (it adds the two explicit
     * footprint bits); sprite re-checks its own pair and its refusal surfaces
     * below by name. */
    gfx_res_view image;
    uint16_t res = gfxi_get_u16(p + GFX_OP_IMAGE_RES_OFF);
    uint8_t flags = gfxi_get_u8(p + GFX_OP_IMAGE_FLAGS_OFF);
    uint8_t dither = gfxi_get_u8(p + GFX_OP_IMAGE_DITHER_OFF);
    uint8_t alpha = gfxi_get_u8(p + GFX_OP_IMAGE_ALPHA_OFF);
    int w = (int)gfxi_get_u16(p + GFX_OP_IMAGE_W_OFF);
    int h = (int)gfxi_get_u16(p + GFX_OP_IMAGE_H_OFF);
    int x = (int)gfxi_get_i16(p + GFX_OP_IMAGE_X_OFF);
    int y = (int)gfxi_get_i16(p + GFX_OP_IMAGE_Y_OFF);
    uint16_t angle = gfxi_get_u16(p + GFX_OP_IMAGE_ANGLE_OFF);

    if (!gfx_res_view_highest(state->res, res, &image)) {
      *why = "image: the resource has no committed LOD";
      return 0;
    }
    if ((flags & ~(uint8_t)GFX_IMAGE_FLAG_KNOWN) != 0U) {
      *why = "image: `flags` sets a bit the wire does not define";
      return 0;
    }
    if (dither > (uint8_t)GFX_IMAGE_DITHER_ORDERED) {
      *why = "image: `dither` is not 0 exact or 1 ordered";
      return 0;
    }
    if (w == 0 || h == 0 || image.w == 0U || image.h == 0U) {
      *why = "image: the box or the committed LOD has a zero extent";
      return 0;
    }
    /* The box rule is checked before the format rule because it is a property
     * of the REQUEST rather than of the resource: a rotation outside the LOD's
     * own box is undefined for every format, so it is the more specific
     * answer when both faults are present. */
    if (angle != 0U && (w != (int)image.w || h != (int)image.h)) {
      *why = "image: a rotated image must use the LOD's own box";
      return 0;
    }
    if (angle != 0U && image.fmt != GFX_RES_FMT_RGB444) {
      *why = "image: no rotated sampler for a committed LOD that is not RGB444";
      return 0;
    }
    if (angle == 0U && (w != (int)image.w || h != (int)image.h) &&
        image.fmt != GFX_RES_FMT_RGB444) {
      *why = "image: no scaler for a committed LOD that is not RGB444: a box "
             "that is not the LOD's own box needs an RGB444 scaler";
      return 0;
    }
    if (c == NULL) {
      return 1; /* validation-only walk: the fields are checked, no pixel due */
    }
    if (angle != 0U) {
      /* The native-box rotator. Its own late refusals (a sprite flag this row
       * does not define, a row-fade at alpha 0) are named rather than folded
       * into "nothing happened". */
      if (!gfx_res_draw_sprite(c, x, y, w, h, &image, angle, flags, dither,
                               alpha)) {
        *why = "image: the rotated path refused this run (flags, dither, or a "
               "row-fade at alpha 0)";
        return 0;
      }
      return 1;
    }
    if (w == (int)image.w && h == (int)image.h && flags == 0U) {
      /* THE RETIRED BLIT: the LOD's own box, 1:1, any format with a decoder, and
       * the row is only entered when `flags` is zero because zero is the whole
       * of blit's vocabulary. A clip selector (the medallion disc, the mirrored
       * foot) belongs to the SCALER, which honours it; handing a clipped draw to
       * a verb that has never heard of clipping would paint the square corners
       * the clip exists to suppress.
       * gfx_res_draw_image (src/res_store.c) is the verb blit called, unchanged
       * and unreplaced — it decodes RGB565, RGB565A and RGB444 through c_plot
       * and answers 0 for jpeg/png, which is the named refusal below. */
      if (!gfx_res_draw_image(c, x, y, w, h, &image, (int)alpha)) {
        *why = "image: the committed LOD cannot be drawn (no decoder in this "
               "build for jpeg/png)";
        return 0;
      }
      return 1;
    }
    /* A foreign box at angle 0: the RGB444 scaler, unchanged. */
    if (!gfx_res_draw_image_scaled(c, x, y, w, h, &image, flags, dither,
                                   alpha)) {
      *why = "image: the scaled path refused this run (flags, dither, or a "
             "row-fade at alpha 0)";
      return 0;
    }
    return 1;
  }

  case GFX_OP_CD_DISC:
    /* The table's engine row names c_cd_disc explicitly, so this is a direct
     * mapping: no field is reinterpreted, and gain/flags/seed keep the packed
     * meanings documented in gyrfalcon_color.h. */
    c_cd_disc(c, (int)gfxi_get_i16(p + GFX_OP_CD_DISC_CX_OFF),
              (int)gfxi_get_i16(p + GFX_OP_CD_DISC_CY_OFF),
              (int)gfxi_get_u16(p + GFX_OP_CD_DISC_RADIUS_OFF),
              (int)gfxi_get_u16(p + GFX_OP_CD_DISC_PHASE_OFF),
              (int)gfxi_get_u16(p + GFX_OP_CD_DISC_LIGHT_OFF),
              (int)gfxi_get_u8(p + GFX_OP_CD_DISC_GAIN_OFF),
              (int)gfxi_get_u8(p + GFX_OP_CD_DISC_FLAGS_OFF),
              (int)gfxi_get_u8(p + GFX_OP_CD_DISC_SEED_OFF));
    return 1;

  case GFX_OP_CLIP: {
    lk_rect rect;
    rect.x = (int)gfxi_get_i16(p + GFX_OP_CLIP_X_OFF);
    rect.y = (int)gfxi_get_i16(p + GFX_OP_CLIP_Y_OFF);
    rect.w = (int)gfxi_get_u16(p + GFX_OP_CLIP_W_OFF);
    rect.h = (int)gfxi_get_u16(p + GFX_OP_CLIP_H_OFF);
    c_clip_push(c, rect);
    state->pushed++;
    return 1;
  }

  case GFX_OP_CLIP_RESET: {
    /* The reset unwinds to the frame base — and no further than the innermost
     * open state scope, because the clip a scope saved is part of what its pop
     * must restore. Without that floor a `clip_reset` inside a scope could drop
     * the depth below what the scope saved, and the pop would then have to
     * RE-CREATE a rect it no longer holds (a scope stores one rect, not the
     * whole stack: saving all GFX_CLIP_MAX rects per scope would cost ~1 KB of
     * canvas for a corner no producer needs). Stopping here keeps every pop's
     * restore exact with bounded memory, and it is the same rule the frame base
     * already applies — a reset never unwinds state it did not push. */
    int floor = state->base_clip_depth;
    if (c != NULL && c->state_depth > 0) {
      const int scope_floor = c->state[c->state_depth - 1].clip_depth;
      if (scope_floor > floor) {
        floor = scope_floor;
      }
    }
    while (state->pushed > 0 && c != NULL && c->clip_depth > floor) {
      c_clip_pop(c);
      state->pushed--;
    }
    state->pushed = 0;
    return 1;
  }

  case GFX_OP_BLEND_MODE: {
    /* The wire's u8 IS the engine constant (gyrfalcon_color.h kept the
     * 0/1/2 positions and appended), so the decode is one field and no
     * mapping table — a second table here would be a second place to drift
     * from. A mode this build does not composite is skipped with a reason:
     * c_blend_mode would refuse it silently, and "silently" is the one thing
     * this executor promises never to be. */
    uint8_t mode = gfxi_get_u8(p + GFX_OP_BLEND_MODE_MODE_OFF);
    if (!lk_blend_mode_supported((int)mode)) {
      *why = "blend_mode: SRC/SRC_IN needs a destination alpha this build "
             "does not store";
      return 0;
    }
    c_blend_mode(c, (int)mode);
    return 1;
  }

  case GFX_OP_TRANSFORM: {
    /* THE MATRIX IN. The wire's payload is the row-major 36-byte matrix36
     * (ops.json `transform`): nine little-endian int32, decoded field by field
     * — never a cast at the buffer, like every other op. The six entries that
     * can differ become lk_xform (gyrfalcon.h); the third row of an AFFINE map
     * is the constant {0, 0, 65536}, so a payload that says otherwise is a
     * projective map this rasteriser does not have, and it is REFUSED with the
     * matrix in force left UNTOUCHED (c_blend_mode's rule for a mode the build
     * cannot composite): taking the first six fields and silently pretending
     * would draw a frame the producer did not ask for.
     *
     * Note what is NOT checked here: whether the matrix is singular. That is
     * legal state — an animation that scales to zero passes through it — and
     * the draws it makes undrawable are refused by name per emission
     * (xform_refusal above), which is where the count belongs. */
    int32_t m6, m7, m8;
    lk_xform next;

    if (c == NULL) {
      return 1; /* validation-only walk: no canvas state to write */
    }
    m6 = gfxi_get_i32(p + GFX_OP_TRANSFORM_PAYLOAD + 4 * 6);
    m7 = gfxi_get_i32(p + GFX_OP_TRANSFORM_PAYLOAD + 4 * 7);
    m8 = gfxi_get_i32(p + GFX_OP_TRANSFORM_PAYLOAD + 4 * 8);
    if (m6 != 0 || m7 != 0 || m8 != (int32_t)LK_XFORM_ONE) {
      *why = "transform: the third row is not {0, 0, 65536}, a projective map";
      return 0;
    }
    /* Row-major: a c e / b d f, i.e. the second row of the wire is (b, d, f)
     * and the second COLUMN is (c, d). Getting this wrong transposes every
     * rotation, so the field mapping is spelled out rather than looped. */
    next.a = gfxi_get_i32(p + GFX_OP_TRANSFORM_PAYLOAD + 4 * 0);
    next.c = gfxi_get_i32(p + GFX_OP_TRANSFORM_PAYLOAD + 4 * 1);
    next.e = gfxi_get_i32(p + GFX_OP_TRANSFORM_PAYLOAD + 4 * 2);
    next.b = gfxi_get_i32(p + GFX_OP_TRANSFORM_PAYLOAD + 4 * 3);
    next.d = gfxi_get_i32(p + GFX_OP_TRANSFORM_PAYLOAD + 4 * 4);
    next.f = gfxi_get_i32(p + GFX_OP_TRANSFORM_PAYLOAD + 4 * 5);
    c_xform_set(c, &next);
    return 1;
  }

  case GFX_OP_TRANSFORM_RESET:
    if (c == NULL) {
      return 1; /* validation-only walk: no canvas state to write */
    }
    /* Harmless when no transform is active, and NOT an error: writing the
     * identity over the identity is an exact no-op (ops.json
     * `transform_reset`), so it counts as drawn and appears in no counter. */
    c_xform_reset(c);
    return 1;

  case GFX_OP_PUSH:
    /* A validation-only walk (NULL canvas, gyrfalcon_ops.h) has no state to
     * scope: the op counts as drawn so the classification a producer reads
     * stays about the OP, not about whether a canvas was supplied. */
    if (c == NULL) {
      return 1;
    }
    if (!c_state_push(c)) {
      /* GFX_STATE_MAX reached: refused, nothing written, no pixel moved, and
       * the frame keeps running (ops.json `push`: "a ninth push and a push
       * left unbalanced at end_frame both unwind to the frame base and are
       * COUNTED"). Its matching pop closes the innermost real scope; whatever
       * is left open is unwound by the end_frame epilogue and counted there. */
      state->state_refused++;
      *why = "push refused: GFX_STATE_MAX (8) state scopes are already open";
      return 0;
    }
    return 1;

  case GFX_OP_POP:
    if (c == NULL) {
      return 1;
    }
    if (c->state_depth <= state->base_state_depth) {
      /* Refused, never popped below the frame base: a frame cannot unbalance
       * state it did not open (ops.json `pop`). */
      state->state_underflow++;
      *why = "pop refused: no state scope is open in this frame";
      return 0;
    }
    c_state_pop(c);
    return 1;

  case GFX_OP_FILL:
    c_pen_fill(c, gfxi_get_u16(p + GFX_OP_FILL_COLOUR_OFF));
    return 1;

  case GFX_OP_NO_FILL:
    /* The colour is kept; only the enable bit moves, so the next `fill` may set
     * just what changed (ops.json `no_fill`). */
    c_pen_no_fill(c);
    return 1;

  case GFX_OP_STROKE:
    /* The weight is a u8 on the wire, which is the pen's whole domain:
     * c_pen_stroke clamps to 0..255 and nothing representable is lost. A
     * weight of 0 is stored as 0 and draws nothing (see GFX_OP_RING). */
    c_pen_stroke(c, gfxi_get_u16(p + GFX_OP_STROKE_COLOUR_OFF),
                 (int)gfxi_get_u8(p + GFX_OP_STROKE_WEIGHT_OFF));
    return 1;

  case GFX_OP_NO_STROKE:
    c_pen_no_stroke(c);
    return 1;

  case GFX_OP_PEN_ALPHA:
    /* A state op, and the mirror image of `blend_mode`: one field, no mangling.
     * The wire's u8 IS the pen's whole alpha domain (0..255), so there is no
     * mapping table here and nothing representable is clamped away.
     * c_pen_set_alpha writes the value and ENABLES NOTHING — an alpha op does
     * not turn the stroke or the fill on, and after `no_stroke` a pen_alpha
     * followed by a ring still draws no pixel (ops.json `pen_alpha`).
     *
     * No canvas check and no `*why`: like fill/no_fill/stroke/no_stroke this is
     * drawable state, so it counts as DRAWN (never skipped) and a
     * validation-only walk with a NULL canvas counts it the same way
     * (c_pen_set_alpha no-ops on NULL). */
    c_pen_set_alpha(c, (int)gfxi_get_u8(p + GFX_OP_PEN_ALPHA_ALPHA_OFF));
    return 1;

  case GFX_OP_STROKE_STYLE: {
    /* Three decoded u8 fields, no mapping table: cap/join are the pen's
     * LK_CAP and LK_JOIN domains and blend is 0 (inherit) or one of four
     * LK_BLEND_* values. A bad selector names the refusal and leaves the
     * pen untouched; a validation-only walk (NULL canvas) counts the state
     * op as drawn, like the other pen setters. */
    int cap = (int)gfxi_get_u8(p + GFX_OP_STROKE_STYLE_CAP_OFF);
    int join = (int)gfxi_get_u8(p + GFX_OP_STROKE_STYLE_JOIN_OFF);
    int blend = (int)gfxi_get_u8(p + GFX_OP_STROKE_STYLE_BLEND_OFF);
    if (c != NULL && !c_pen_set_style(c, cap, join, blend)) {
      *why = "stroke_style: cap/join/blend outside the named domains";
      return 0;
    }
    return 1;
  }

  case GFX_OP_PEN_RGB888: {
    /* THE 8-BIT COLOUR WRITE. The pen had exactly one colour type until this
     * op — the wire's u16 RGB565 — and that packing is LOSSY relative to the
     * palette a host sets at runtime: leafOS's inks are 8-bit tokens
     * (src/registry.c sets the SELECTION token to 80,140,255) and
     * gfx_rgb565_from_rgba then gfx_rgb565_to_rgba answers 82,142,255, which on
     * an RGB222 panel with error diffusion flips dither decisions and moved
     * 5,322 work-buffer bytes and 84 panel bytes across five paint sites. So
     * the ink the panel showed was not the ink the owner chose.
     *
     * The decode is three u8 fields and a selector, and NOTHING is computed
     * here: unlike every colour-bearing op above, this one has no 565 word to
     * widen, so there is no conversion to get wrong and no rounding to argue
     * about. `which` is the wire's u8 IS the engine constant
     * (LK_PEN_INK_FILL 0 / LK_PEN_INK_STROKE 1, gyrfalcon_color.h), the same
     * one-field decode `pen_alpha` and `blend_mode` use.
     *
     * A `which` outside that pair is REFUSED — counted in ops_skipped and
     * NAMED here — instead of being applied to a half of the pen that does not
     * exist. c_pen_set_rgb888 returns 0 for it having written nothing, so this
     * is the same "nothing is skipped silently" channel the reserved blend
     * modes use, and the check runs on a NULL canvas too (a validation-only
     * walk classifies the op, it does not depend on having state to write).
     *
     * It ENABLES NOTHING: after no_stroke, pen_rgb888(stroke, ...) followed by
     * a ring still draws no pixel, exactly like pen_alpha (ops.json
     * `pen_rgb888`, `no_stroke`). */
    int which = (int)gfxi_get_u8(p + GFX_OP_PEN_RGB888_WHICH_OFF);
    if (!c_pen_set_rgb888(
            c, which, (int)gfxi_get_u8(p + GFX_OP_PEN_RGB888_R_OFF),
            (int)gfxi_get_u8(p + GFX_OP_PEN_RGB888_G_OFF),
            (int)gfxi_get_u8(p + GFX_OP_PEN_RGB888_B_OFF))) {
      *why = "pen_rgb888: `which` is not LK_PEN_INK_FILL (0) or "
             "LK_PEN_INK_STROKE (1)";
      return 0;
    }
    return 1;
  }

  /* The retired pen_rect and pen_disc are GONE as opcodes since wire v4:
   * they were folded into GFX_OP_FILL_RECT and GFX_OP_CIRCLE, which are the
   * cases above. Nothing was dropped with them. Their two contributions moved
   * verbatim into the survivors: the SAME verb (c_rect / c_disc — one rect
   * coverage rule, one disc lattice), the pen's alpha through pen_paint (the
   * half of their behaviour that made the frames differ), and their payload
   * conventions, which were fill_rect's and circle's already field for field.
   * What deliberately did NOT move is their `no_fill` gate: pen_rect drew
   * nothing with the fill pen off, while fill_rect carries its own ink on the
   * wire and draws after `no_fill` exactly as it did in v3 (ops.json
   * `fill_rect`). The pen's fill ENABLE bit therefore gates the COLOURLESS
   * draws only — ellipse, polygon, curve — and never overrides a colour the
   * wire stated. */

  case GFX_OP_RING:
  case GFX_OP_ARC: {
    /* No colour and no thickness on the wire: the pen's stroke supplies both,
     * and the engine verb is called with exactly the arguments a direct
     * caller would pass. Two gates, both counted and named:
     *
     *  - stroke DISABLED (the default): nothing is drawn, and the fill colour
     *    is NOT borrowed (`no_stroke`). THIS is the documented contract.
     *  - weight 0: also nothing, because c_ring/c_arc's `t <= 0` gate draws
     *    nothing for a zero thickness. Refusing here keeps that visible as a
     *    counted op instead of an op that "drew" and moved no byte, and it is
     *    the same rule reached from the other side — one rule, one place it
     *    is enforced (prims_ring.c's c_ring_ready).
     *
     * The radius is passed THROUGH, never clamped: c_ring/c_arc own their
     * ceiling (`r <= 0` or r above C_RING_MAX_R/C_RING_MAX_T draws nothing),
     * and a second clamp here would be a second definition of a radius the
     * verb already refuses. */
    int weight;
    lk_cpaint paint;
    if (c == NULL) {
      return 1; /* validation-only walk: no pen to read, no pixel either way */
    }
    if (!c_pen_stroke_enabled(c)) {
      *why = "no stroke pen is set (no_stroke)";
      return 0;
    }
    weight = c_pen_stroke_weight(c);
    if (weight <= 0) {
      *why = "the pen's stroke weight is 0";
      return 0;
    }
    /* The stroke's ink is a REAL lk_rgba and the pen's alpha is its coverage
     * too (one pen, one alpha): pen_paint is the only place either half of the
     * pen becomes a paint. */
    paint = pen_paint(c, c_pen_stroke_rgba(c));
    {
      /* A per-stroke blend is a SCOPED override of the canvas mode: only the
       * stroke verb below sees it, and the fill verbs after this op still use
       * the canvas blend_mode. 0 means INHERIT, so a frame with no
       * stroke_style is byte-identical to one from before this op existed. */
      const int saved_blend = c->blend;
      const int stroke_blend = c_pen_stroke_blend(c);
      if (stroke_blend != 0) {
        c->blend = stroke_blend;
      }
      /* The matrix is a PURE TRANSLATION here — xform_refusal refused every
       * other non-identity shape — so the centre is a vertex that moves and the
       * radius, the weight and the BAM16 angles are invariant: this is an exact
       * mapping, not an approximation, and at the identity the centre is
       * unchanged to the bit. */
      int cx;
      int cy;
      if (opcode == (uint8_t)GFX_OP_RING) {
        cx = (int)gfxi_get_i16(p + GFX_OP_RING_CX_OFF);
        cy = (int)gfxi_get_i16(p + GFX_OP_RING_CY_OFF);
        c_ring(c, lk_xform_map_x(m, cx, cy), lk_xform_map_y(m, cx, cy),
               (int)gfxi_get_u16(p + GFX_OP_RING_R_OFF), weight, paint);
      } else {
        cx = (int)gfxi_get_i16(p + GFX_OP_ARC_CX_OFF);
        cy = (int)gfxi_get_i16(p + GFX_OP_ARC_CY_OFF);
        c_arc(c, lk_xform_map_x(m, cx, cy), lk_xform_map_y(m, cx, cy),
              (int)gfxi_get_u16(p + GFX_OP_ARC_R_OFF), weight,
              (int)gfxi_get_u16(p + GFX_OP_ARC_ANG0_OFF),
              (int)gfxi_get_u16(p + GFX_OP_ARC_ANG1_OFF), paint);
      }
      c->blend = saved_blend;
    }
    return 1;
  }

  case GFX_OP_ELLIPSE: {
    /* THE FILL-PEN DRAW. `ellipse` is the first op that consumes the pen's
     * FILL state, and that is the whole point of it existing rather than
     * being a colour-bearing legacy row with a new number: the wire carries
     * cx, cy, rx, ry and NOTHING else, so there is no colour here to disagree
     * with the pen. The stroke pair ring/arc already read their half of the
     * same state; this reads the other half.
     *
     * Two gates, and the first one is counted and named:
     *
     *  - fill DISABLED (see no_fill): the op draws nothing. It does NOT fall
     *    back to the stroke colour and it does NOT invent a default - a
     *    placeholder black ellipse is exactly the "invisible until it isn't"
     *    failure the pen was introduced to end. The refusal is a counted skip
     *    with a reason, so a producer that forgot the fill op learns it from
     *    the frame result instead of from a picture of nothing.
     *  - rx 0 or ry 0 is NOT a skip: the op reached the verb and the verb drew
     *    nothing, exactly as an out-of-range radius does for ring (the rule is
     *    the verb's, one place).
     *
     * The radii are passed THROUGH, never clamped here: c_ellipse owns its
     * ceiling (512, prims_ellipse.c) and a second clamp in the executor would
     * be a second definition of a radius. The u16 fields reach the verb as the
     * non-negative ints they are. */
    lk_cpaint paint;
    if (c == NULL) {
      return 1; /* validation-only walk: no pen to read, no pixel either way */
    }
    if (!c_pen_fill_enabled(c)) {
      *why = "no fill pen is set: a fill-driven op draws nothing (no_fill)";
      return 0;
    }
    paint = pen_paint(c, c_pen_fill_rgba(c));
    c_ellipse(c, (int)gfxi_get_i16(p + GFX_OP_ELLIPSE_CX_OFF),
              (int)gfxi_get_i16(p + GFX_OP_ELLIPSE_CY_OFF),
              (int)gfxi_get_u16(p + GFX_OP_ELLIPSE_RX_OFF),
              (int)gfxi_get_u16(p + GFX_OP_ELLIPSE_RY_OFF), paint);
    return 1;
  }

  case GFX_OP_POLYGON: {
    /* THE VARIABLE PAYLOAD, and the reason this case is longer than its
     * neighbours. The wire is a CLOSED decoder: an op's payload length is not
     * self-describing, so the executor must not assume a size. The row
     * declares `blob: {len_field: count, unit: 4}` (ops.json `polygon`), so
     * the size is gfx_op_payload_size's (pass 1 already proved the bytes are
     * there) and the vertices are `count` wire records of i16 x + i16 y. This
     * is the same shape as the `text` case: copy exactly the length the row
     * declares, field by field, never a cast at the buffer (the blob starts at
     * GFX_OP_POLYGON_PAYLOAD, which is 1: the count, and nothing else).
     *
     * The copy is bounded by C_POLY_MAX_VERTICES, which is the u8 count's
     * whole domain, so this stack frame is exactly as big as the wire can
     * describe and no bigger. A runtime `count > cap` guard used to stand here,
     * kept on purpose so the bound would be enforced if the cap ever moved below
     * the field's domain. It could not fire and no compiler will keep it: GCC
     * proves it dead under -Wtype-limits (inside -Wextra) and this tree is
     * -Werror, which made the whole renderer uncompilable for ARM. The intent is
     * preserved, and strengthened, by the static assertion at the top of this
     * file: a cap below the field's domain is now a BUILD failure rather than a
     * branch nobody can reach.
     *
     * The gates, counted and named in this order (no pixel moves for any of
     * them, and the frame keeps running):
     *
     *  - fill DISABLED: nothing is drawn, and the stroke colour is NOT
     *    borrowed (no_fill). The same promise ring/arc/ellipse make.
     *  - count < 3: a point or a segment has no interior. This is a PAYLOAD
     *    gate, not a verb refusal, because the count is the op's own structure
     *    (the same reason a width-0 stroke is a skip, not a zero-thickness
     *    draw).
     *  - count > cap: impossible, by construction (static_assert, file top).
     *
     * Everything else is the verb's: a collinear vertex list draws nothing
     * because c_polygon says a polygon with no interior has none, and the
     * count is passed through, never clamped, so there is exactly one
     * definition of "a polygon" in this build. */
    int16_t xy[2 * C_POLY_MAX_VERTICES];
    uint8_t count = gfxi_get_u8(p + GFX_OP_POLYGON_COUNT_OFF);
    lk_cpaint paint;
    int i;

    if (c == NULL) {
      return 1; /* validation-only walk: no pen to read, no pixel either way */
    }
    if (!c_pen_fill_enabled(c)) {
      *why = "no fill pen is set: a fill-driven op draws nothing (no_fill)";
      return 0;
    }
    if (count < 3U) {
      *why = "polygon: fewer than 3 vertices has no interior";
      return 0;
    }
    for (i = 0; i < (int)count; ++i) {
      xy[2 * i] = gfxi_get_i16(p + GFX_OP_POLYGON_PAYLOAD + 4 * i);
      xy[2 * i + 1] = gfxi_get_i16(p + GFX_OP_POLYGON_PAYLOAD + 4 * i + 2);
    }
    paint = pen_paint(c, c_pen_fill_rgba(c));
    /* The matrix moves the VERTICES: mapped once, in place, both coordinates
     * read before either is written (xform_map_pairs). The scanline walk, the
     * winding rule and the row scratch stay exactly as they were, so a
     * transformed polygon is the same polygon in different places. */
    xform_map_pairs(m, xy, (int)count);
    c_polygon(c, xy, (int)count, paint);
    return 1;
  }

  case GFX_OP_CURVE: {
    /* THE TESSELLATED BLOB. Same decode discipline as `polygon` above and
     * `text` before it: the row declares `blob: {len_field: count, unit: 4}`,
     * pass 1 already proved the bytes are there, and the points are `count`
     * wire records of i16 x + i16 y copied field by field from
     * GFX_OP_CURVE_PAYLOAD - never a fixed size, never a cast at the buffer.
     * C_CURVE_MAX_POINTS is the u8 count's whole domain, so this stack frame is
     * exactly as big as the wire can describe — and the static assertion at the
     * top of this file is what keeps that true, because a runtime comparison
     * against it is dead code that -Werror refuses (see the polygon note).
     *
     * The verb does the geometry and the fill (c_curve tessellates, then hands
     * the vertex list to c_polygon), which is the whole point of the op: the
     * engine has ONE fill rule and the curve is not a second one. It also means
     * the geometry's refusals come back with a reason string, so they can be
     * COUNTED and NAMED here instead of looking like a draw that moved no
     * pixel:
     *
     *  - fill DISABLED: nothing is drawn and the stroke colour is NOT
     *    borrowed (no_fill), the promise ring/arc/ellipse/polygon make;
     *  - fill DISABLED: nothing is drawn and the stroke colour is NOT
     *    borrowed (no_fill), the promise ring/arc/ellipse/polygon make;
     *  - fewer than 3 vertices came back: 0 for a refused emission (the
     *    flattening needs more vertices than the polygon takes, or a field is
     *    outside its bounded enum, or the tolerance is 0 or unattainable) and
     *    1-2 for a curve that collapsed to a point or a chord (all points
     *    coincident, or a control polygon that is a straight line). Each
     *    carries its own reason from the tessellator, so the frame result says
     *    WHICH bound or degenerate case it hit instead of reporting a draw
     *    that moved no byte.
     *
     * Nothing is clamped or reinterpreted on the way through: the kind, the
     * closed flag, the tolerance and the count reach the verb as the u8 fields
     * they are, and the tessellator owns the only bound there is
     * (C_CURVE_MAX_COORD, plus the polygon's own bbox ceiling downstream). */
    int16_t pts[2 * C_CURVE_MAX_POINTS];
    uint8_t count = gfxi_get_u8(p + GFX_OP_CURVE_COUNT_OFF);
    c_curve_result curve;
    lk_cpaint paint;
    int i;

    if (c == NULL) {
      return 1; /* validation-only walk: no pen to read, no pixel either way */
    }
    if (!c_pen_fill_enabled(c)) {
      *why = "no fill pen is set: a fill-driven op draws nothing (no_fill)";
      return 0;
    }
    for (i = 0; i < (int)count; ++i) {
      pts[2 * i] = gfxi_get_i16(p + GFX_OP_CURVE_PAYLOAD + 4 * i);
      pts[2 * i + 1] = gfxi_get_i16(p + GFX_OP_CURVE_PAYLOAD + 4 * i + 2);
    }
    paint = pen_paint(c, c_pen_fill_rgba(c));
    /* CONTROL POINTS, not output vertices: an affine map and the cubic
     * Bernstein form commute, so mapping the control points and tessellating
     * afterwards gives the same curve as tessellating and mapping, while the
     * row's flatness tolerance stays what it says it is — a DEVICE-space bound
     * on the drawn polyline. Tessellating first and mapping after would scale
     * the tolerance with the shape and would also have to re-check the
     * tessellator's C_CURVE_MAX_VERTICES cap against a mapped blob.
     *
     * A mapped control point outside +/-C_CURVE_MAX_COORD is refused WHOLE by
     * the tessellator, and that refusal reaches the frame result with the
     * tessellator's own reason (below) — the existing path, not a second one. */
    xform_map_pairs(m, pts, (int)count);
    curve = c_curve(c, (int)gfxi_get_u8(p + GFX_OP_CURVE_KIND_OFF), pts,
                    (int)count, (int)gfxi_get_u8(p + GFX_OP_CURVE_TOL_OFF),
                    (int)gfxi_get_u8(p + GFX_OP_CURVE_CLOSED_OFF), paint);
    if (curve.vertices < 3) {
      *why = (curve.reason != NULL) ? curve.reason
                                   : "the curve produced nothing to fill";
      return 0;
    }
    return 1;
  }

  /* ---- The resource store (opcodes 0x80..0x84) ---------------------------
   *
   * These five cases are the wire's half of src/res_store.c: decode the
   * payload field by field — never a cast at the buffer — hand it to the store,
   * and turn the store's refusal into the reason this file already reports
   * through `ops_skipped` / `first_skipped_reason`. Nothing here touches a
   * pixel and nothing here allocates; the store is the CALLER's
   * (include/gyrfalcon_res.h states the budget), so a host that used
   * gfx_exec_frame and attached none sees every one of them refused by name.
   *
   * They are classified SUPPORTED and count in `ops_drawn` when accepted, for
   * the same reason push/pop/fill/stroke do: they are state a frame carries,
   * not a draw that moved no byte.
   *
   * Nothing is clamped on the way through. `bytes` over the LOD window, a
   * `kind` or `fmt` outside the wire enum, a chunk past the declared size, a
   * commit of an incomplete LOD — each is the store's own named refusal, so
   * there is exactly one definition of every bound and it lives beside the
   * state it protects. */
  case GFX_OP_RES_DECLARE: {
    const char *refused = gfx_res_declare(
        state->res, gfxi_get_u16(p + GFX_OP_RES_DECLARE_RES_OFF),
        (int)gfxi_get_u8(p + GFX_OP_RES_DECLARE_KIND_OFF),
        (int)gfxi_get_u8(p + GFX_OP_RES_DECLARE_LOD_OFF),
        (int)gfxi_get_u16(p + GFX_OP_RES_DECLARE_W_OFF),
        (int)gfxi_get_u16(p + GFX_OP_RES_DECLARE_H_OFF),
        (int)gfxi_get_u8(p + GFX_OP_RES_DECLARE_FMT_OFF),
        gfxi_get_u32(p + GFX_OP_RES_DECLARE_BYTES_OFF));
    if (refused != NULL) {
      *why = refused;
      return 0;
    }
    return 1;
  }

  case GFX_OP_RES_CHUNK: {
    const char *refused = gfx_res_chunk(
        state->res, gfxi_get_u16(p + GFX_OP_RES_CHUNK_RES_OFF),
        gfxi_get_u32(p + GFX_OP_RES_CHUNK_OFFSET_OFF),
        p + GFX_OP_RES_CHUNK_PAYLOAD,
        gfxi_get_u16(p + GFX_OP_RES_CHUNK_N_OFF));
    if (refused != NULL) {
      *why = refused;
      return 0;
    }
    return 1;
  }

  case GFX_OP_RES_COMMIT: {
    const char *refused =
        gfx_res_commit(state->res, gfxi_get_u16(p + GFX_OP_RES_COMMIT_RES_OFF),
                       gfxi_get_u32(p + GFX_OP_RES_COMMIT_CRC32_OFF));
    if (refused != NULL) {
      *why = refused;
      return 0;
    }
    return 1;
  }

  case GFX_OP_RES_EVICT:
    /* Rule 4, and idempotent: evicting what was never declared is legal, so
     * this case has no refusal and always counts as drawn. */
    gfx_res_evict(state->res, gfxi_get_u16(p + GFX_OP_RES_EVICT_RES_OFF));
    return 1;

  case GFX_OP_FONT_FACE: {
    const char *refused = gfx_res_font_face(
        state->res, (int)gfxi_get_u8(p + GFX_OP_FONT_FACE_FONT_OFF),
        (int)gfxi_get_u8(p + GFX_OP_FONT_FACE_FLAGS_OFF),
        (int)gfxi_get_u16(p + GFX_OP_FONT_FACE_WEIGHT_OFF),
        (int)gfxi_get_u8(p + GFX_OP_FONT_FACE_FALLBACK_OFF),
        (const char *)(p + GFX_OP_FONT_FACE_PAYLOAD),
        (int)gfxi_get_u8(p + GFX_OP_FONT_FACE_N_OFF));
    if (refused != NULL) {
      *why = refused;
      return 0;
    }
    return 1;
  }

  default:
    /* Unreachable: pass 1 rejected unknown opcodes and the caller only routes
     * classified-supported ones here. Kept as a skip rather than an assert so
     * a future classification edit degrades into a counted skip, never a crash
     * in the render path. */
    *why = "opcode is not dispatchable in this build";
    return 0;
  }
}

/* One walk for both passes. With flags bit 0 set, a 0xC0+ op's u8 length byte
 * sits between the opcode and its payload; core ops never carry it. The table
 * still decides a known extension's size — the byte is a check, not a second
 * authority. Unknown extensions get their length from the byte alone and are
 * skipped by name in pass 2, exactly as the KDP decoder does. */
static size_t exec_op_payload(const uint8_t *frame, size_t len, size_t offset,
                              uint8_t opcode, const gfx_op_layout *layout,
                              int flagged, size_t *prefix,
                              const uint8_t **payload, int *unknown_ext) {
  size_t available = len - offset;
  size_t expected;

  if (flagged && opcode >= (uint8_t)GFX_KDP_EXT_MIN_OPCODE) {
    uint8_t n;
    if (available < 2U) {
      return SIZE_MAX;
    }
    n = frame[offset + 1U];
    if (available - 2U < (size_t)n) {
      return SIZE_MAX;
    }
    if (layout != NULL) {
      /* A TLV RECORD (state_core GFX_OP_STATE_CORE, state_host GFX_OP_STATE_HOST)
       * has no length field
       * inside its payload: the u8 length byte IS its extent, so that byte is
       * the bound the walk is given (already proved to fit in the frame above).
       * The walk answers that same extent when the bytes are a whole
       * (id, width, value[width]) sequence and SIZE_MAX when they are not, so
       * a malformed record is MALFORMED here, in pass 1, before a pixel moves. */
      size_t bound = (layout->blob == GFX_BLOB_TLV)
                         ? (size_t)n
                         : available - 2U;
      expected = gfx_op_payload_size(layout, frame + offset + 2U, bound);
      if (expected == SIZE_MAX || expected != (size_t)n) {
        return SIZE_MAX;
      }
      if (payload != NULL) {
        *payload = frame + offset + 2U;
      }
    } else {
      if (unknown_ext != NULL) {
        *unknown_ext = 1;
      }
      if (payload != NULL) {
        *payload = NULL;
      }
    }
    *prefix = 2U;
    return (size_t)n;
  }

  if (layout == NULL) {
    return SIZE_MAX;
  }
  if (layout->blob == GFX_BLOB_TLV) {
    /* A record's extent is the flag-set walk's u8 length byte, and THIS walk
     * has none. Reading an extent out of the bytes that follow it would be a
     * guess that swallows the rest of the frame, so the op is MALFORMED here. */
    return SIZE_MAX;
  }
  expected = gfx_op_payload_size(layout, frame + offset + 1U, available - 1U);
  if (expected == SIZE_MAX) {
    return SIZE_MAX;
  }
  *prefix = 1U;
  if (payload != NULL) {
    *payload = frame + offset + 1U;
  }
  return expected;
}

gfx_exec_result gfx_exec_frame_res(lk_ccanvas *canvas, gfx_res_store *res,
                                  const uint8_t *frame, size_t len) {
  gfx_exec_result result;
  exec_state state;
  size_t offset;
  size_t frame_end = 0U;
  int saw_end = 0;
  uint8_t opcode;
  uint8_t flags;
  int flagged;
  const gfx_op_layout *layout;
  const retired_op *retired;
  size_t prefix;
  size_t payload_size;

  result.status = GFX_EXEC_OK;
  result.opcode = 0U;
  result.offset = 0U;
  result.ops_seen = 0;
  result.ops_drawn = 0;
  result.ops_skipped = 0;
  result.clip_unwound = 0;
  result.state_unwound = 0;
  result.state_refused = 0;
  result.state_underflow = 0;
  result.first_skipped_opcode = 0U;
  result.first_skipped_reason = NULL;
  result.stats.dirty_lines = 0;
  result.stats.panel_bytes = 0;
  result.stats.gfx_ops = 0;
  result.stats.touched_pixels = 0;

  if (frame == NULL || len < (size_t)GFX_WIRE_HEADER_BYTES + 3U) {
    result.status = GFX_EXEC_TOO_SHORT;
    result.offset = len;
    return result;
  }
  if (frame[GFX_WIRE_HDR_VERSION] != (uint8_t)GFX_WIRE_VERSION) {
    result.status = GFX_EXEC_BAD_VERSION;
    result.opcode = frame[GFX_WIRE_HDR_VERSION];
    return result;
  }
  flags = frame[GFX_WIRE_HDR_FLAGS];
  if ((flags & (uint8_t)~GFX_KDP_EXT_FLAG) != 0U ||
      frame[GFX_WIRE_HDR_RESERVED] != 0U) {
    result.status = GFX_EXEC_BAD_FLAGS;
    result.offset = (size_t)GFX_WIRE_HDR_FLAGS;
    return result;
  }
  flagged = (flags & (uint8_t)GFX_KDP_EXT_FLAG) != 0U;
  /* Chunk fields are declared in the header and reassembled by nothing. A frame
   * that claims to be one part of several is refused by name before a byte is
   * walked, because drawing a fragment is the failure this prevents. */
  if (frame[GFX_WIRE_HDR_CHUNK_COUNT] != 1U ||
      frame[GFX_WIRE_HDR_CHUNK_INDEX] != 0U) {
    result.status = GFX_EXEC_CHUNKED_UNSUPPORTED;
    result.offset = (size_t)GFX_WIRE_HDR_CHUNK_INDEX;
    return result;
  }

  /* ---- Pass 1: layout only. No pixel is touched here. ---- */
  offset = (size_t)GFX_WIRE_HEADER_BYTES;
  while (offset < len) {
    opcode = frame[offset];
    if (opcode == (uint8_t)GFX_OP_END_FRAME) {
      /* END_FRAME is the last op, and it is always opcode + u16 CRC: a frame
       * with bytes after it is either two frames concatenated or corruption,
       * and both are malformed rather than "carry on". */
      if (len - offset != 3U) {
        result.status = GFX_EXEC_MALFORMED;
        result.opcode = opcode;
        result.offset = offset;
        return result;
      }
      frame_end = offset;
      saw_end = 1;
      break;
    }
    /* A reserved id is a WHOLE-FRAME refusal, before any walk reads a length
     * byte: no pixel is drawn, no op is handed on and no extension skip is
     * attempted, whichever dialect the header declares. */
    retired = find_retired(opcode);
    if (retired != NULL) {
      result.status = GFX_EXEC_RETIRED_OPCODE;
      result.opcode = opcode;
      result.offset = offset;
      return result;
    }
    layout = gfx_op_layout_find(opcode);
    payload_size = exec_op_payload(frame, len, offset, opcode, layout,
                                   flagged, &prefix, NULL, NULL);
    if (payload_size == SIZE_MAX) {
      result.status = GFX_EXEC_MALFORMED;
      result.opcode = opcode;
      result.offset = offset;
      return result;
    }
    offset += prefix + payload_size;
  }
  if (!saw_end) {
    result.status = GFX_EXEC_MALFORMED;
    result.offset = len;
    return result;
  }

  /* ---- CRC, before anything is drawn ---- */
  if (gfxi_get_u16(frame + frame_end + 1U) !=
      gfx_crc16(frame + GFX_CRC_OFFSET(flags),
                frame_end - GFX_CRC_OFFSET(flags))) {
    result.status = GFX_EXEC_BAD_CRC;
    result.opcode = (uint8_t)GFX_OP_END_FRAME;
    result.offset = frame_end;
    return result;
  }

  /* ---- Pass 2: draw. Sizes were proved above, so nothing here can fail
   * except an op this build does not draw — which is counted, not fatal. ---- */
  state.canvas = canvas;
  /* The store is the caller's and outlives the frame: resources stream behind
   * live frames (docs/KDP.md §4), so the LOD committed in frame N is what frame
   * N+5's `blit` draws. NULL is a host that streams nothing. */
  state.res = res;
  {
    size_t i;
    for (i = 0U; i < 3U; ++i) {
      state.palette[i].r = 0U;
      state.palette[i].g = 0U;
      state.palette[i].b = 0U;
      state.palette[i].a = 255U;
    }
  }
  state.base_clip_depth = (canvas != NULL) ? canvas->clip_depth : 0;
  state.pushed = 0;
  state.base_state_depth = (canvas != NULL) ? canvas->state_depth : 0;
  state.state_refused = 0;
  state.state_underflow = 0;

  offset = (size_t)GFX_WIRE_HEADER_BYTES;
  while (offset < frame_end) {
    const char *why = NULL;
    const uint8_t *payload = NULL;
    int unknown_ext = 0;
    int drawn = 0;

    opcode = frame[offset];
    layout = gfx_op_layout_find(opcode);
    payload_size = exec_op_payload(frame, frame_end, offset, opcode, layout,
                                   flagged, &prefix, &payload, &unknown_ext);
    if (payload_size == SIZE_MAX) {
      /* Pass 1 proved this cannot happen for the same bytes. It is kept so a
       * future edit to either pass degrades into a refusal instead of an
       * `offset += prefix + SIZE_MAX` wrap and an unbounded walk of untrusted
       * memory. */
      result.status = GFX_EXEC_MALFORMED;
      result.opcode = opcode;
      result.offset = offset;
      return result;
    }
    result.ops_seen++;

    if (unknown_ext != 0) {
      drawn = 0;
      why = "GFX_UNKNOWN_EXTENSION_SKIPPED";
    } else if (gfx_op_supported(opcode)) {
      drawn = draw_op(&state, opcode, payload, &why);
    } else {
      why = gfx_op_unsupported_reason(opcode);
    }

    if (drawn != 0) {
      result.ops_drawn++;
    } else {
      if (result.ops_skipped == 0) {
        result.first_skipped_opcode = opcode;
        result.first_skipped_reason = why;
      }
      result.ops_skipped++;
    }
    offset += prefix + payload_size;
  }

  /* Clip is frame-scoped, and this is the epilogue that makes it true. A frame
   * that pushes a clip and never resets it would otherwise leave the canvas
   * clipped forever: `state` is per-call, so the next frame would start at
   * depth 1, its own `clip_reset` would unwind only to 1, and after enough
   * frames `clip_depth` passes GFX_CLIP_MAX and draws keep the deepest stored
   * rect — a CRC-valid frame could blank the display until c_init. Restoring
   * to the depth the frame started at also makes the documented promise exact:
   * a frame is a pure function of its ops, and it leaves the clip stack as it
   * found it. */
  if (canvas != NULL) {
    while (canvas->clip_depth > state.base_clip_depth) {
      c_clip_pop(canvas);
      result.clip_unwound++;
    }
    /* State scopes are frame-scoped for the same reason, and reported the same
     * way. A frame that pushes and never pops would otherwise leave the canvas
     * one scope deeper than it found it: the next frame would start at depth
     * 1, and after GFX_STATE_MAX such frames every push would be refused — a
     * CRC-valid frame could stop being able to change the pen. Unwinding here
     * restores the pen/blend/clip the frame started with and makes
     * `state_unwound` the honest count of what it left open. Note what this
     * does NOT do: a pen or blend set with no scope open at all is not rewound
     * (it persists like c_blend_mode always has — gyrfalcon_color.h
     * "Compositing mode"); the counter describes scopes, not state writes. */
    while (canvas->state_depth > state.base_state_depth) {
      c_state_pop(canvas);
      result.state_unwound++;
    }
    result.stats = c_stats_get(canvas);
  }
  result.state_refused = state.state_refused;
  result.state_underflow = state.state_underflow;
  return result;
}

gfx_exec_result gfx_exec_frame(lk_ccanvas *canvas, const uint8_t *frame,
                               size_t len) {
  /* No store: every resource op refuses by name, `blit` draws nothing and
   * `text` uses the built-in face. That is the behaviour every existing caller
   * had before the store existed, so this entry point is unchanged in
   * everything a caller can observe — the reason strings are the only
   * difference, and they now say what is actually missing. */
  return gfx_exec_frame_res(canvas, NULL, frame, len);
}
