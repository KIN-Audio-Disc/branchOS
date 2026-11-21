/* state.c — the retired screen pages' MODEL, kept in the core.
 *
 * The six src/screens/<name>/page.c units are gone with the C page path. What
 * remains here is the state they owned: the browse cursor/grid model and
 * coverflow geometry, the playlist and history row/tap/label verbs, the
 * timestamp, and the six cursor readbacks the capability table still declares.
 * No sketch verb, no frame and no page hook lives here. The host-only frame
 * proof (frame_proof.c) and the AS World sketch both call these same facts.
 */
#include "leafos_core.h"
#include "leafos_browse.h"
#include "leafos_coverflow.h"
#include "leafos_user.h"
#include "leafos_math.h"
#include "../radial.h"
#include "kestrel/kestrel.h"
#include "views.h"


/* ── from the retired browse page ─────────────────────────────── */
void lk_browse_init(lk_browse_t *b) {
  if (b == 0)
    return;
  b->cursor = 0;
  b->filter = 0;
}

void lk_browse_move(lk_browse_t *b, int32_t dx, int32_t dy) {
  int32_t row, col;
  if (b == 0)
    return;
  if (b->cursor < 0)
    b->cursor = 0;
  row = b->cursor / (int32_t)LK_BROWSE_COLS;
  col = b->cursor % (int32_t)LK_BROWSE_COLS;
  /* Wrap at the row end, both directions: the row is a ring of
   * LK_BROWSE_COLS cells, so (2,r)+1 is (0,r) and (0,r)-1 is (2,r). */
  col = (col + dx) % (int32_t)LK_BROWSE_COLS;
  if (col < 0)
    col += (int32_t)LK_BROWSE_COLS;
  /* Rows are virtual: down is unbounded, up floors at row 0. */
  row += dy;
  if (row < 0)
    row = 0;
  b->cursor = row * (int32_t)LK_BROWSE_COLS + col;
}

/* ONE DETENT IS ONE CELL, IN ROW-MAJOR ORDER (v0.12.5, GROUNDWORK §10
 * candidate 1, wrap added for the CoverFlow's infinite strip). The wheel is
 * a ONE-AXIS control, so it walks the LINEAR index rather than an axis:
 * k + 1 is k + 1 across a row boundary, and the sum WRAPS modulo count.
 * Both halves are load-bearing and neither is cosmetic:
 *   - LINEAR, because the row-wrap above is a RING of three. Calling it with
 *     `dy = 0` (the shipped call site before this) makes the cursor orbit
 *     cells 0,1,2 forever, which is the defect this function exists to fix.
 *   - WRAPPED, because the carousel's strip is infinite (every side index
 *     is mod count, leafos_coverflow.h): a wheel that CLAMPED at count-1
 *     would stop dead on the last track while the strip behind it still
 *     showed covers past the end, so the finger's strip and the wheel's
 *     stop would disagree. Wrapping the cursor modulo count makes the
 *     wheel scroll the same infinite strip the draw paints, and stepping
 *     back from cell 0 lands on the last cover instead of refusing.
 *
 * count <= 0 = no items: nothing to step onto, so nothing moves and the
 * caller refuses by name (LK_REASON_EMPTY_CRATE). A cursor that is already
 * past the end (an unmount under a parked cursor) is wrapped back into
 * range by the same modulo instead of being left stranded there. */
int32_t lk_browse_step(lk_browse_t *b, int32_t steps, int32_t count) {
  int64_t v;
  if (b == 0)
    return 0;
  if (count <= 0)
    return lk_browse_cursor(b);
  /* int64 on the sum: steps is a signed grid count and the modulo must
   * see the true sum, exactly as the coverflow draw's wrap does
   * (lk_coverflow_wrap). */
  v = (int64_t)lk_browse_cursor(b) + (int64_t)steps;
  v %= (int64_t)count;
  if (v < 0)
    v += (int64_t)count;
  b->cursor = (int32_t)v;
  return b->cursor;
}

/* ── BROWSE's own cursor readback (docs/SCREEN.md, 'The cursor') ───────────
 *
 * The cursor is an INDEX into the catalogue —
 * `row * LK_BROWSE_COLS + col`, exactly as lk_browse_move writes it — and it
 * lives in `c->browse.cursor`, not in `c->selection`. That is the second of the
 * three encodings of the one int the shared readback carries, and this page
 * owns it: the decode is one call to the model's own reader, lk_browse_cursor,
 * and NO re-encoding happens here (the cell index is returned as it is stored;
 * lk_browse_row/_col are the two-axis view, not a second encoding).
 *
 * This replaces the shared readback's capability test ('a LK_PARAM_CURSOR row
 * without LK_CAP_LIST is the grid'), which answered the same value for
 * BROWSE: the reader now asks the page instead of inferring the page from two
 * declared flags. Readback only: this function writes nothing. */
int32_t lk_browse_cursor_readback(const lk_core *c) {
  if (c == 0)
    return 0;
  return lk_browse_cursor(&c->browse);
}

void lk_browse_set(lk_browse_t *b, int32_t cursor) {
  if (b == 0)
    return;
  b->cursor = cursor < 0 ? 0 : cursor;
}

int32_t lk_browse_cursor(const lk_browse_t *b) {
  if (b == 0)
    return 0;
  return b->cursor < 0 ? 0 : b->cursor;
}

int32_t lk_browse_col(const lk_browse_t *b) {
  int32_t c;
  if (b == 0)
    return 0;
  c = lk_browse_cursor(b) % (int32_t)LK_BROWSE_COLS;
  return c < 0 ? c + (int32_t)LK_BROWSE_COLS : c;
}

int32_t lk_browse_row(const lk_browse_t *b) {
  if (b == 0)
    return 0;
  return lk_browse_cursor(b) / (int32_t)LK_BROWSE_COLS;
}

void lk_browse_filter_set(lk_browse_t *b, int32_t on) {
  if (b == 0)
    return;
  b->filter = on != 0 ? 1 : 0;
}

int32_t lk_browse_filter(const lk_browse_t *b) {
  if (b == 0)
    return 0;
  return b->filter != 0 ? 1 : 0;
}

int lk_browse_visible(const lk_browse_t *b, int32_t idx, int32_t count,
                      uint32_t liked_mask) {
  if (b == 0)
    return 0;
  if (idx < 0 || idx >= count)
    return 0;
  if (b->filter == 0)
    return 1;
  if (idx >= 32)
    return 0;
  return ((liked_mask >> idx) & 1u) != 0u ? 1 : 0;
}

/* The carousel's anchor: the CENTRED cover is the cursor itself, so the
 * "viewport" the pointer rule needs is the cursor, not a row window.
 * The name is kept because input.c calls this to obtain the value it
 * hands lk_browse_cell_at (src/input.c, the BROWSE tap path): the grid's
 * row-window meaning (row - 1 past row 2) retired with the grid, and the
 * carousel has no window to follow — every cover is drawn, wrapped. */
int32_t lk_browse_view_row(const lk_browse_t *b) {
  return lk_browse_cursor(b);
}

/* A panel pixel's cover, for the tap path (src/input.c). The carousel
 * replaced the grid's cell square, so the rule is the carousel's own:
 * lk_coverflow_offset_at answers the slot (0 at the centre medallion
 * circle, +-1..+-5 on the side cover rects — the same table the draw
 * paints from, so a tap addresses what was painted), and the cell index
 * is the centred index plus that slot. `view_row` is the centred index
 * (lk_browse_view_row's value: the cursor). The result is UNWRAPPED —
 * slot +5 at the last item is count + 5, which the caller's bounds check
 * (input.c: cell >= count refuses) turns away. A tap cannot wrap because
 * it carries no count. The draw wraps (leafos_coverflow.h); the finger
 * slots do not. */
int32_t lk_browse_cell_at(int px, int py, int32_t view_row) {
  int32_t off;
  if (lk_coverflow_offset_at(px, py, &off) == 0)
    return -1;
  return view_row + off;
}

/* ── the carousel face (leafos_coverflow.h) ─────────────────────────────
 *
 * The gist's CoverFlowFlowLayout, quantized to integers: side covers at
 * offsets +-1..+-5 with a table-driven scale/tilt/offset falloff (no log,
 * no float — five rows, because the panel has room for five peeks behind
 * a 128 px centre), drawn far -> near so nearer covers paint over the
 * ones behind them (the gist's zIndex: closer to the centre is on top),
 * the centre drawn LAST so it covers the inner edges of the side covers
 * it overlaps. The centred index is the cursor reduced mod count (the
 * gist's snappedToIndex: rawIndex % count), and every side index wraps
 * the same way, so the catalogue reads as an infinite strip — the gist
 * duplicates the collection 100x to get the same sight; a modulo is the
 * same fact without the array.
 *
 * The centre is the medallion (lk_pack_draw_medallion) when the centred
 * release's snapshot is ready; otherwise the 52 px TILE alone at the
 * centre — placeholder ink, tile art over it when the release has one, the
 * SELECTION frame, the folded-title caption. The side covers are TILE
 * art peeks: lk_pack_art fills the scratch below (one 52x52 RGB444 tile,
 * pack.c's scratch discipline — a buffer, never state, filled immediately
 * before the draw that reads it) and lk_image_draw scales it into the
 * table's rect at the table's opacity. A release with no tile art (or no
 * pack at all) draws its placeholder rect instead: no art is a value,
 * not a blank.
 *
 * One shadow ellipse under the centre (the gist's `.shadow`), drawn
 * before the centre, inside the aperture. It is the ground role, not a
 * fourth colour. Each cover additionally casts a real FLOOR REFLECTION
 * below it (lk_image_draw_reflect, LK_COVERFLOW_REFLECT_H tall): the same
 * raster flipped top-to-bottom with a linear alpha fade to 0, so the
 * carousel sits ON a surface instead of floating over the wash. Side
 * reflections trail their covers (drawn far -> near with them, so a
 * nearer cover occludes a farther reflection); the centre's reflection
 * is the medallion footprint or the centre tile, drawn last.
 *
 * Integer only, no heap, no float, no RNG, no clock. Writes no model
 * state; the only per-frame work is per-cover rect paint.
 */

/* The one tile scratch: one 52x52 RGB444 TILE, 2 B/px. A module buffer, not
 * state (pack.c's g_art is the same animal): lk_pack_art fills it
 * immediately before the lk_image_draw that reads it, it is never read
 * after a refusal, and no entry point returns a pointer into it. */

/* ── from the retired browse page ─────────────────────────────── */
int32_t lk_coverflow_wrap(int32_t index, int32_t count) {
  int64_t v;
  if (count <= 0)
    return -1;
  v = (int64_t)index % (int64_t)count;
  if (v < 0)
    v += (int64_t)count;
  return (int32_t)v;
}

int32_t lk_coverflow_index_at(int32_t cursor, int32_t offset, int32_t count) {
  return lk_coverflow_wrap(cursor + offset, count);
}

/* The five side-cover slots: the outer edge is absolute panel px, and the
 * sliver each neighbour exposes is 11 px. Kept with the cursor models after
 * the retired BROWSE page; only geometry, never pixels. */
static const struct {
  int32_t right_edge;
  int32_t w;
  int32_t h;
  int32_t rise;
  int32_t alpha;
} k_cf_geom[LK_COVERFLOW_SIDE_MAX] = {
    {195, 44, 52, 0, 210},
    {206, 35, 46, 4, 180},
    {217, 28, 40, 8, 150},
    {228, 22, 34, 12, 120},
    {240, 17, 28, 16, 90},
};

int lk_coverflow_cover_geom(int32_t dist, int32_t *w, int32_t *h,
                            int32_t *xoff, int32_t *yoff, int32_t *alpha) {
  int32_t a;
  const int32_t dir = dist < 0 ? -1 : 1;
  if (dist == 0)
    return 0;
  a = dist < 0 ? -dist : dist;
  if (a < 1 || a > (int32_t)LK_COVERFLOW_SIDE_MAX)
    return 0;
  if (w != 0)
    *w = k_cf_geom[a - 1].w;
  if (h != 0)
    *h = k_cf_geom[a - 1].h;
  if (xoff != 0) {
    /* Centre offset from the panel centre: the outer edge (absolute panel
     * px, from the table) minus half the width, mirrored for the left. */
    const int32_t edge_off = dir * (k_cf_geom[a - 1].right_edge - LK_COVERFLOW_CX);
    *xoff = edge_off - dir * (k_cf_geom[a - 1].w / 2);
  }
  if (yoff != 0)
    *yoff = -k_cf_geom[a - 1].rise;
  if (alpha != 0)
    *alpha = k_cf_geom[a - 1].alpha;
  return 1;
}

int lk_coverflow_offset_at(int px, int py, int32_t *offset_out) {
  int32_t dist;
  const int dx = px - LK_COVERFLOW_CX;
  const int dy = py - LK_COVERFLOW_CY;
  /* The centre circle first: inside the medallion is the centred cover.
   * The corners of the 128 square are not a cover (the medallion is a
   * circle) — and the shadow below it is not one either. */
  if (dx * dx + dy * dy <= LK_COVERFLOW_CENTER_R * LK_COVERFLOW_CENTER_R) {
    if (offset_out != 0)
      *offset_out = 0;
    return 1;
  }
  for (dist = 1; dist <= (int32_t)LK_COVERFLOW_SIDE_MAX; dist++) {
    int32_t w, h, xo, yo, al;
    int32_t x, y;
    (void)al;
    /* The same table the draw reads, so the tap rect and the paint rect
     * cannot disagree (one fact, two callers). */
    if (lk_coverflow_cover_geom(dist, &w, &h, &xo, &yo, 0) == 0)
      continue;
    x = LK_COVERFLOW_CX + xo - w / 2;
    y = LK_COVERFLOW_CY + yo - h / 2;
    if (px >= x && px < x + w && py >= y && py < y + h) {
      if (offset_out != 0)
        *offset_out = dist;
      return 1;
    }
    if (lk_coverflow_cover_geom(-dist, &w, &h, &xo, &yo, 0) == 0)
      continue;
    x = LK_COVERFLOW_CX + xo - w / 2;
    y = LK_COVERFLOW_CY + yo - h / 2;
    if (px >= x && px < x + w && py >= y && py < y + h) {
      if (offset_out != 0)
        *offset_out = -dist;
      return 1;
    }
  }
  return 0;
}

/* One tile's ink — the same two-ink discipline the grid kept (SELECTION
 * token for the cursor cover, dimmed for the rest). k_cf_geom's alpha
 * feathers the side covers down on top of this: a far cover is dimmed ink
 * AND dimmer paint. */

/* ── from the retired history page ─────────────────────────────── */
static void civil_from_days(int32_t z, int32_t *y, int32_t *m, int32_t *d) {
  int32_t era, doe, yoe, doy, mp, yy;
  z += 719468;
  era = (z >= 0 ? z : z - 146096) / 146097;
  doe = z - era * 146097;                                /* [0, 146096] */
  yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; /* [0, 399] */
  yy = yoe + era * 400;
  doy = doe - (365 * yoe + yoe / 4 - yoe / 100); /* [0, 365] */
  mp = (5 * doy + 2) / 153;                      /* [0, 11]  */
  *d = doy - (153 * mp + 2) / 5 + 1;             /* [1, 31]  */
  *m = mp < 10 ? mp + 3 : mp - 9;                /* [1, 12]  */
  *y = yy + (*m <= 2 ? 1 : 0);
}

/* A fixed-width unsigned field: `nd` digits, zero-padded, no libc. */
static int32_t put_udig(char *out, int32_t n, uint32_t v, int32_t nd) {
  int32_t i;
  for (i = nd - 1; i >= 0; i--) {
    out[n + i] = (char)('0' + (int)(v % 10u));
    v /= 10u;
  }
  return n + nd;
}

int32_t lk_history_stamp(const lk_user_session_t *s, char *out, int32_t cap) {
  int32_t y, m, d, n = 0;
  uint32_t secs, day;
  static const char k_untimed[] = "UNTIMED";
  if (s == 0 || out == 0 || cap <= 0)
    return 0;
  /* THE RULE, first, before either epoch is touched. */
  if (s->untimed != 0u) {
    for (n = 0; k_untimed[n] != '\0'; n++) {
      if (n >= cap - 1) {
        out[0] = '\0';
        return 0; /* a half word is not this screen's refusal to make */
      }
      out[n] = k_untimed[n];
    }
    out[n] = '\0';
    return n;
  }
  /* "YYYY-MM-DD HH:MM" is exactly 16 bytes + NUL. A cap that cannot hold the
   * whole stamp writes NOTHING (0), never a truncated date: "1970-01-0" is a
   * different, wrong claim. */
  if (cap < 17)
    return 0;
  secs = s->start_s % 86400u;
  day = s->start_s / 86400u;
  civil_from_days((int32_t)day, &y, &m, &d);
  n = put_udig(out, n, (uint32_t)y, 4);
  out[n++] = '-';
  n = put_udig(out, n, (uint32_t)m, 2);
  out[n++] = '-';
  n = put_udig(out, n, (uint32_t)d, 2);
  out[n++] = ' ';
  n = put_udig(out, n, secs / 3600u, 2);
  out[n++] = ':';
  n = put_udig(out, n, (secs / 60u) % 60u, 2);
  out[n] = '\0';
  return n;
}

/* ── the row model ──────────────────────────────────────────────────────── */

/* ── THE PAGE'S OWN CURSOR READBACK (docs/SCREEN.md, 'The cursor') ─────────
 *
 * HISTORY's cursor is the legacy field itself — the third of the three
 * encodings of `c->selection`, a plain ROW index, `[0, rows)` or whatever the
 * last writer left there. This is the raw value the shared readback
 * (src/tick.c lk_selection) returned for this row: unlike lk_history_cursor
 * below it CLAMPS nothing, because a readback reports what is stored while the
 * render clamps what it draws. The distinction is the reason this is a
 * separate function and not a call to lk_history_cursor.
 *
 * No encoding moves: the field is returned as-is, it is the int src/save.c
 * persists as i16, and nothing here allocates, draws or writes. */
int32_t lk_history_cursor_readback(const lk_core *c) {
  return c == 0 ? 0 : c->selection;
}

int32_t lk_history_rows(const lk_core *c) {
  int32_t n = lk_history_count(c);
  return n < 0 ? 0 : n;
}

int32_t lk_history_cursor(const lk_core *c) {
  int32_t rows;
  if (c == 0)
    return 0;
  rows = lk_history_rows(c);
  if (rows <= 0)
    return 0;
  if (c->selection < 0)
    return 0;
  if (c->selection >= rows)
    return rows - 1;
  return c->selection;
}

int32_t lk_history_step(lk_core *c, int32_t rows) {
  int32_t cur, max, next;
  if (c == 0)
    return 0;
  max = lk_history_rows(c) - 1;
  if (max < 0) {
    c->selection = 0;
    return 0;
  }
  cur = lk_history_cursor(c);
  next = cur + rows;
  if (next < 0)
    next = 0;
  if (next > max)
    next = max;
  c->selection = next;
  return next;
}

int32_t lk_history_tap(lk_core *c, int32_t row) {
  if (c == 0)
    return LK_USER_ERR_ARG;
  if (row < 0 || row >= lk_history_rows(c))
    return LK_USER_ERR_RANGE;
  /* Absolute: the tap names the row under the finger. There is no verb after
   * it — see the header comment. */
  c->selection = row;
  return LK_USER_OK;
}

/* ── the render ─────────────────────────────────────────────────────────── */

/* THE ROW, as a timeline. Four sessions fit, each 30 px tall:
 *
 *     RULE      a 1 px hairline across the inscribed square at the row's top
 *               (x 26..214). Between sessions, which is what makes the block a
 *               timeline rather than a paragraph.
 *     STAMP     the session's own time, em 9, baseline row_top + 12: the
 *               "YYYY-MM-DD HH:MM" stamp above, or exactly "UNTIMED".
 *     ENTRIES   the track it opened on and the track it ended on, em 9, at the
 *               right end of the stamp's line ("R12T3>R12T7"), so a row says
 *               what was listened to and not only when.
 *
 * The cursor row's rule and stamp take the SELECTION token and a 3 px accent
 * bar at x 20..22 marks it; every other row is TEXT ink. Two inks, no blend —
 * the ring's own rule (layers.c).
 *
 * The rule is HAIRLINE alpha, not a token of its own: a rule is a weight, the
 * same argument the bezel's unselected ticks make. */

/* ── from the retired history page ─────────────────────────────── */
#define HI_ROW_TOP 48
#define HI_ROW_STEP 30
#define HI_ROWS_SHOWN 4
#define HI_RULE_X0 26
#define HI_RULE_X1 214
#define HI_STAMP_X 32
#define HI_BAR_X 20

/* The cursor mark's ink: the SELECTION token at full alpha, read from the ONE
 * registry row (browse.c's tile_ink is the same four lines — there is still one
 * palette, and no renderer copies it into a constant). */

/* ── from the retired history page ─────────────────────────────── */
int32_t lk_history_row_at(const lk_core *c, int py) {
  int32_t rows, cursor, first, i;
  if (c == 0)
    return -1;
  rows = lk_history_rows(c);
  cursor = lk_history_cursor(c);
  first = 0;
  if (cursor >= HI_ROWS_SHOWN)
    first = cursor - (HI_ROWS_SHOWN - 1);
  for (i = 0; i < HI_ROWS_SHOWN; i++) {
    int32_t row = first + i;
    int top = HI_ROW_TOP + i * HI_ROW_STEP;
    if (row >= rows)
      break;
    if (py >= top && py < top + 16)
      return row;
  }
  return -1;
}

/* ── from the retired home page ─────────────────────────────── */
/* HOME owns one of `c->selection`'s three encodings: the ring sector while the
 * ring is armed, else the legacy field (the readback's fall-through). */
int32_t lk_home_cursor_readback(const lk_core *c) {
  if (c == 0)
    return 0;
  if (c->menu_polar != 0)
    return (int32_t)c->home_sel;
  return c->selection;
}

/* ── from the retired playing page ─────────────────────────────── */
int32_t lk_playing_cursor_readback(const lk_core *c) {
  return c == 0 ? 0 : c->selection;
}


/* ── from the retired playlist page ─────────────────────────────── */
static int32_t list_row_slot(const lk_core *c, int32_t row) {
  int32_t i, seen = 0;
  if (c == 0 || row <= 0)
    return -1;
  for (i = 0; i < (int32_t)LK_USER_PLAYLISTS; i++) {
    lk_user_playlist_info_t info;
    if (lk_playlist_info(c, i, &info) != LK_USER_OK)
      continue;
    if (info.live == 0u)
      continue;
    seen += 1;
    if (seen == row)
      return i;
  }
  return -1;
}

/* The LIST row a live slot occupies (the inverse of list_row_slot), or 0 when
 * the slot is not live. */
static int32_t list_slot_row(const lk_core *c, int32_t slot) {
  int32_t i, seen = 0;
  if (c == 0 || slot < 0 || slot >= (int32_t)LK_USER_PLAYLISTS)
    return 0;
  for (i = 0; i < (int32_t)LK_USER_PLAYLISTS; i++) {
    lk_user_playlist_info_t info;
    if (lk_playlist_info(c, i, &info) != LK_USER_OK)
      continue;
    if (info.live == 0u)
      continue;
    seen += 1;
    if (i == slot)
      return seen;
  }
  return 0;
}

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
  if (v < lo)
    return lo;
  if (v > hi)
    return hi;
  return v;
}

/* ── THE PAGE'S OWN CURSOR READBACK (docs/SCREEN.md, 'The cursor') ─────────
 *
 * PLAYLIST is the one screen whose cursor is TWO panes in one int, and this
 * function is why the packing survives: it returns the packed value AS IT IS
 * STORED. The encode/decode pair below is the pane arithmetic
 * (lk_playlist_open_slot, lk_playlist_cursor, list_row_slot), which needs no
 * second store precisely because the packing is a fact of this page — so the
 * readback must not unpack it into fields, and does not:
 *
 *   selection in [0, LK_PLAYLIST_EDIT_BASE)  LIST pane, row = selection
 *   selection >= LK_PLAYLIST_EDIT_BASE       EDIT pane, slot   = selection / 256 - 1
 *                                            cursor = selection % 256
 *
 * That is also what the shared readback (src/tick.c lk_selection) answered for
 * this row before the readback moved here: the row declares LK_CAP_LIST, so
 * the grid branch could not reach it and the fall-through was `c->selection`.
 * The value is the int src/save.c persists as i16, so the save blob and
 * sizeof(lk_core) are unmoved by this change. Readback only: writes nothing. */
int32_t lk_playlist_cursor_readback(const lk_core *c) {
  return c == 0 ? 0 : c->selection;
}

int32_t lk_playlist_rows(const lk_core *c) {
  int32_t live = lk_playlist_count(c);
  if (live < 0)
    live = 0;
  return live + 2; /* LIKED + the live playlists + NEW */
}

int32_t lk_playlist_open_slot(const lk_core *c) {
  int32_t sel, slot;
  if (c == 0)
    return -1;
  sel = c->selection;
  if (sel < (int32_t)LK_PLAYLIST_EDIT_BASE)
    return -1;
  slot = sel / (int32_t)LK_PLAYLIST_EDIT_BASE - 1;
  if (slot < 0 || slot >= (int32_t)LK_USER_PLAYLISTS)
    return -1;
  if (lk_playlist_len(c, slot) < 0)
    return -1; /* the slot went away under the pane: it is closed */
  return slot;
}

int32_t lk_playlist_edit_rows(const lk_core *c) {
  int32_t slot = lk_playlist_open_slot(c);
  int32_t len;
  if (slot < 0)
    return 0;
  len = lk_playlist_len(c, slot);
  if (len < 0)
    return 0;
  return len + 3; /* the entries, then PLAY, ADD, CLOSE */
}

int32_t lk_playlist_cursor(const lk_core *c) {
  int32_t slot, rows, sel;
  if (c == 0)
    return 0;
  sel = c->selection;
  if (sel < (int32_t)LK_PLAYLIST_EDIT_BASE) {
    rows = lk_playlist_rows(c);
    return clamp_i32(sel < 0 ? 0 : sel, 0, rows - 1);
  }
  slot = lk_playlist_open_slot(c);
  if (slot < 0)
    return 0;
  rows = lk_playlist_edit_rows(c);
  return clamp_i32(sel % (int32_t)LK_PLAYLIST_EDIT_BASE, 0, rows - 1);
}

int32_t lk_playlist_step(lk_core *c, int32_t rows) {
  int32_t slot, cur, max;
  if (c == 0 || rows == 0)
    return lk_playlist_cursor(c);
  slot = lk_playlist_open_slot(c);
  if (slot < 0) {
    cur = clamp_i32(c->selection, 0, lk_playlist_rows(c) - 1);
    cur = clamp_i32(cur + rows, 0, lk_playlist_rows(c) - 1);
    c->selection = cur;
    return cur;
  }
  max = lk_playlist_edit_rows(c) - 1;
  cur = clamp_i32(c->selection % (int32_t)LK_PLAYLIST_EDIT_BASE, 0, max);
  cur = clamp_i32(cur + rows, 0, max);
  c->selection = (slot + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE + cur;
  return cur;
}

/* ── the row's label and count ──────────────────────────────────────────── */

/* Copy a NUL-padded 16-byte name into a C string. The field need not be
 * NUL-terminated (leafos_user.h), so the copy stops at the FIRST NUL when there
 * is one and otherwise runs to the field's end — a 16-byte name is a real name
 * and a label is a string, so both cases are the same loop with two bounds. */
static int32_t copy_label(const char *src, int32_t srclen, char *out,
                          int32_t cap) {
  int32_t i, n = 0;
  if (out == 0 || cap <= 1)
    return 0;
  for (i = 0; i < srclen && src[i] != '\0' && i < cap - 1; i++) {
    out[i] = src[i];
    n += 1;
  }
  out[n] = '\0';
  return n;
}

static int32_t copy_verb(const char *s, char *out, int32_t cap) {
  int32_t i = 0;
  if (out == 0 || cap <= 1)
    return 0;
  while (s[i] != '\0' && i < cap - 1) {
    out[i] = s[i];
    i += 1;
  }
  out[i] = '\0';
  return i;
}

int32_t lk_playlist_row_label(const lk_core *c, int32_t row, char *out,
                              int32_t cap) {
  int32_t slot, rows;
  if (c == 0 || out == 0 || cap <= 0)
    return LK_USER_ERR_ARG;
  slot = lk_playlist_open_slot(c);
  if (slot < 0) {
    rows = lk_playlist_rows(c);
    if (row < 0 || row >= rows)
      return LK_USER_ERR_RANGE;
    if (row == (int32_t)LK_PLAYLIST_ROW_LIKED)
      return copy_verb("LIKED", out, cap);
    if (row == rows - 1)
      return copy_verb("NEW", out, cap);
    slot = list_row_slot(c, row);
    if (slot < 0)
      return LK_USER_ERR_RANGE;
  } else {
    int32_t len = lk_playlist_len(c, slot);
    rows = lk_playlist_edit_rows(c);
    if (row < 0 || row >= rows)
      return LK_USER_ERR_RANGE;
    if (row == rows - 3)
      return copy_verb("PLAY", out, cap);
    if (row == rows - 2)
      return copy_verb("ADD", out, cap);
    if (row == rows - 1)
      return copy_verb("CLOSE", out, cap);
    if (row >= len)
      return LK_USER_ERR_RANGE;
    {
      /* An entry's label is its identity handle, not a title: the image stores
       * a REFERENCE (release_id, track_no), so that is what names it. */
      lk_user_entry_t e;
      char buf[24];
      int32_t n = 0;
      uint32_t rid;
      if (lk_playlist_entry(c, slot, (uint16_t)row, &e) != LK_USER_OK)
        return LK_USER_ERR_RANGE;
      /* Hand-rolled decimal: this is firmware and the core has no libc. */
      buf[n++] = 'R';
      {
        char digits[10];
        int32_t k = 0;
        rid = e.release_id;
        if (rid == 0u)
          digits[k++] = '0';
        while (rid > 0u && k < (int32_t)sizeof(digits)) {
          digits[k++] = (char)('0' + (int)(rid % 10u));
          rid /= 10u;
        }
        while (k > 0)
          buf[n++] = digits[--k];
      }
      buf[n++] = 'T';
      {
        char digits[5];
        int32_t k = 0;
        uint32_t trk = e.track_no;
        if (trk == 0u)
          digits[k++] = '0';
        while (trk > 0u && k < (int32_t)sizeof(digits)) {
          digits[k++] = (char)('0' + (int)(trk % 10u));
          trk /= 10u;
        }
        while (k > 0)
          buf[n++] = digits[--k];
      }
      return copy_label(buf, n, out, cap);
    }
  }
  {
    lk_user_playlist_info_t info;
    if (lk_playlist_info(c, slot, &info) != LK_USER_OK)
      return LK_USER_ERR_RANGE;
    return copy_label(info.name, (int32_t)LK_USER_NAME_BYTES, out, cap);
  }
}

int32_t lk_playlist_row_len(const lk_core *c, int32_t row) {
  int32_t slot, rows;
  if (c == 0 || row < 0)
    return -1;
  slot = lk_playlist_open_slot(c);
  if (slot < 0) {
    rows = lk_playlist_rows(c);
    if (row >= rows)
      return -1;
    if (row == (int32_t)LK_PLAYLIST_ROW_LIKED)
      return lk_liked_count(c);
    if (row == rows - 1)
      return -1; /* NEW: a verb, not a list */
    slot = list_row_slot(c, row);
    if (slot < 0)
      return -1;
    return lk_playlist_len(c, slot);
  }
  rows = lk_playlist_edit_rows(c);
  if (row >= rows - 3)
    return -1; /* PLAY, ADD and CLOSE are verbs */
  return rows - 3; /* the open playlist's entry count */
}

/* ── the verbs ──────────────────────────────────────────────────────────── */

/* MAKE. The name is generated, not typed: this device has no text entry (a
 * 240 px pie with a wheel), and a playlist name is a LABEL — the model truncates
 * one to its 16-byte field and treats the padded bytes as the identity, so a
 * generated name is a real name. "MIX n" for the lowest n whose name is not
 * already live, which is deterministic and never collides with a DUP refusal. */
static int32_t make_playlist(lk_core *c) {
  int32_t n;
  for (n = 1; n <= 999; n++) {
    char name[8];
    int32_t len = 0;
    int32_t rc;
    uint32_t v = (uint32_t)n;
    char digits[4];
    int32_t k = 0;
    name[len++] = 'M';
    name[len++] = 'I';
    name[len++] = 'X';
    name[len++] = ' ';
    while (v > 0u && k < (int32_t)sizeof(digits)) {
      digits[k++] = (char)('0' + (int)(v % 10u));
      v /= 10u;
    }
    while (k > 0)
      name[len++] = digits[--k];
    rc = lk_playlist_create(c, name, (uint32_t)len);
    if (rc == LK_USER_ERR_DUP)
      continue;
    return rc; /* the slot, or FULL / ARG */
  }
  return LK_USER_ERR_FULL;
}

/* APPEND the transport's current entry — the record the BROWSE selection
 * resolved to (the mount, then the grid cursor, then weaver's own loader put it
 * under the cursor). The entry's two fields come from the queue, so nothing is
 * invented: release_id and track_no are what the catalog says. An empty queue
 * (no pack mounted) is a named refusal, never a guessed entry. This is the
 * honest "append from BROWSE" this stage can build: a record set is enumerated
 * by weaver's loader, and this TU may not include pica (src/pack.c is the one
 * TU that does). */
static int32_t append_from_transport(lk_core *c, int32_t slot) {
  int32_t rid = lk_queue_release(c);
  int32_t trk = lk_queue_track(c);
  if (rid < 0 || trk < 0)
    return LK_USER_ERR_EMPTY;
  return lk_playlist_append(c, slot, (uint32_t)rid, (uint16_t)trk);
}

int32_t lk_playlist_load_row(lk_core *c, int32_t row,
                             struct weaver_queue *q, int32_t *entries) {
  int32_t slot, len, rc;
  if (c == 0 || q == 0)
    return LK_USER_ERR_ARG;
  slot = lk_playlist_open_slot(c);
  if (slot < 0) {
    int32_t rows = lk_playlist_rows(c);
    if (row <= 0 || row >= rows - 1)
      return LK_USER_ERR_RANGE; /* LIKED, NEW: not a playlist row */
    slot = list_row_slot(c, row);
    if (slot < 0)
      return LK_USER_ERR_RANGE;
  } else if (row < 0 || row >= lk_playlist_edit_rows(c)) {
    return LK_USER_ERR_RANGE;
  }
  /* In the EDIT pane the row is a position INSIDE the open playlist, so "load
   * this row" still means the list you are looking at: the pane has one
   * playlist and every row in it names that one. */
  len = lk_playlist_len(c, slot);
  if (len < 0)
    return LK_USER_ERR_EMPTY;
  rc = lk_playlist_load(c, slot, q); /* weaver's append, in playlist order */
  if (rc != LK_USER_OK)
    return rc; /* a refusal left *q exactly as it was */
  if (entries != 0)
    *entries = len;
  return LK_USER_OK;
}

/* One LIST-pane tap: activate the row. OPEN and MAKE are the two LIST verbs.
 *
 * A REFUSAL WRITES NOTHING (leafos_core.h:1072-1075), so every check finishes
 * before `c->selection` is touched: a refused row leaves the cursor exactly
 * where it was and the caller paints the refusal line instead of a flash. That
 * is why LOAD is NOT this pane's verb any more — a tap that both refuses the
 * load and opens the pane would write on a refusal, and it welded "play this
 * list" to "look at this list" in a way that only a reachable queue could
 * justify. OPEN is a READ (no transport, cannot fail); PLAY is a row in the
 * EDIT pane (tap_edit, below), where its refusal costs no
 * state. */
static int32_t tap_list(lk_core *c, int32_t row) {
  int32_t rows = lk_playlist_rows(c);
  int32_t slot;
  if (row < 0 || row >= rows)
    return LK_USER_ERR_RANGE;
  if (row == (int32_t)LK_PLAYLIST_ROW_LIKED) {
    /* LIKED is a bitset over RECORD INDEX (leafos_user.h). Building weaver
     * entries from it needs the record -> (release, track) map, i.e. the pica
     * reader, which lives behind src/pack.c — out of this stage's contract. A
     * named refusal, then, never an invented entry list, and no cursor move:
     * the row still shows its count, which is real, without being selected. */
    return LK_USER_ERR_NOMAP;
  }
  if (row == rows - 1) {
    slot = make_playlist(c);
    if (slot < 0)
      return slot; /* NO ROOM / the status make_playlist refused with: no write */
    c->selection = (slot + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE;
    return LK_USER_OK;
  }
  slot = list_row_slot(c, row);
  if (slot < 0)
    return LK_USER_ERR_RANGE;
  /* OPEN: the cursor IS the pane selector, and this cannot fail. */
  c->selection = (slot + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE;
  return LK_USER_OK;
}

/* One EDIT-pane tap. Rows are `[0..len-1]` the entries, then PLAY, ADD, CLOSE.
 *
 * The cursor is the INSERTION POINT, so an entry row costs no gesture of its
 * own: the row under the cursor is REMOVEd, any other entry row is MOVEd to it,
 * and only the wheel moves the cursor. PLAY is the LOAD verb (the one place it
 * can refuse without corrupting anything), ADD appends the transport's current
 * entry, CLOSE shuts the pane.
 *
 * EVERY STATUS IS CHECKED BEFORE `c->selection` IS TOUCHED, so a refusal writes
 * nothing at all — the property leafos_core.h:1072-1075 promises and
 * tests/test_screens_lists.c `refusal-writes-nothing` proves. */
static int32_t tap_edit(lk_core *c, int32_t row) {
  int32_t slot = lk_playlist_open_slot(c);
  int32_t rows, len, cur, rc, n = 0;
  if (slot < 0)
    return LK_USER_ERR_EMPTY;
  rows = lk_playlist_edit_rows(c);
  len = rows - 3;
  if (row < 0 || row >= rows)
    return LK_USER_ERR_RANGE;
  cur = clamp_i32(c->selection % (int32_t)LK_PLAYLIST_EDIT_BASE, 0, rows - 1);
  if (row == rows - 1) { /* CLOSE */
    c->selection = list_slot_row(c, slot);
    return LK_USER_OK;
  }
  if (row == rows - 2) { /* ADD: append the transport's current entry */
    rc = append_from_transport(c, slot);
    if (rc != LK_USER_OK)
      return rc; /* nothing written */
    c->selection = (slot + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE +
                   clamp_i32(len, 0, lk_playlist_edit_rows(c) - 1);
    return LK_USER_OK;
  }
  if (row == rows - 3) { /* PLAY: the LOAD verb */
    /* LOAD into the transport's OWN queue. It used to pass NULL and refuse by
     * name, because the queue was private to src/pack.c; lk_transport_queue()
     * closes that. A NULL queue (no pack mounted) still maps to NO_QUEUE. */
    rc = lk_playlist_load_row(c, row, lk_transport_queue(c), &n);
    if (rc == LK_USER_ERR_ARG)
      return LK_USER_ERR_NO_QUEUE;
    return rc;
  }
  if (row == cur) { /* the point: remove it */
    rc = lk_playlist_remove(c, slot, (uint16_t)row);
    if (rc != LK_USER_OK)
      return rc;
    c->selection =
        (slot + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE +
        clamp_i32(cur, 0, lk_playlist_edit_rows(c) - 1);
    return LK_USER_OK;
  }
  /* Some other entry: move it TO the cursor. The set is preserved exactly
   * (lk_playlist_move), and a refusal writes nothing. */
  return lk_playlist_move(c, slot, (uint16_t)row, (uint16_t)cur);
}

int32_t lk_playlist_tap(lk_core *c, int32_t row) {
  if (c == 0)
    return LK_USER_ERR_ARG;
  if (lk_playlist_open_slot(c) >= 0)
    return tap_edit(c, row);
  return tap_list(c, row);
}


/* ── from the retired playlist page ─────────────────────────────── */
#define PL_ROW_TOP 52
#define PL_ROW_STEP 16
#define PL_ROWS_SHOWN 6
#define PL_NAME_X 34
#define PL_COUNT_RIGHT 206
#define PL_BAR_X 22

/* ── from the retired playlist page ─────────────────────────────── */
int32_t lk_playlist_row_at(const lk_core *c, int py) {
  int32_t rows, cursor, first, i;
  if (c == 0)
    return -1;
  rows = lk_playlist_open_slot(c) >= 0 ? lk_playlist_edit_rows(c)
                                       : lk_playlist_rows(c);
  cursor = lk_playlist_cursor(c);
  first = 0;
  if (cursor >= PL_ROWS_SHOWN)
    first = cursor - (PL_ROWS_SHOWN - 1);
  for (i = 0; i < PL_ROWS_SHOWN; i++) {
    int32_t row = first + i;
    int baseline = PL_ROW_TOP + i * PL_ROW_STEP;
    if (row >= rows)
      break;
    if (py >= baseline - 10 && py < baseline + 2)
      return row;
  }
  return -1;
}

/* ── from the retired settings page ─────────────────────────────── */
/* The cursor was always the fall-through `c->selection`, returned as stored — no encoding
 * moves, so the save blob and every frame hash are unmoved. */
int32_t lk_settings_cursor_readback(const lk_core *c) {
  return c == 0 ? 0 : c->selection;
}
