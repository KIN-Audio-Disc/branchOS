/* state.c — the screen pages' model, kept in the core: browse cursor/grid and
 * coverflow geometry, playlist and history row/tap/label verbs, the timestamp,
 * and the six cursor readbacks the capability table declares. No sketch verb,
 * no frame and no page hook lives here. */
#include "leafos_core.h"
#include "leafos_browse.h"
#include "leafos_coverflow.h"
#include "leafos_user.h"
#include "leafos_math.h"
#include "../radial.h"
#include "leafos_nav.h"

void lk_browse_init(lk_browse_t *b) {
  if (b == 0)
    return;
  b->cursor = 0;
  b->filter = 0;
}

void lk_browse_move(lk_browse_t *b, int32_t dx, int32_t dy) {
  int64_t row, col, index, max_row;
  if (b == 0)
    return;
  if (b->cursor < 0)
    b->cursor = 0;
  row = (int64_t)(b->cursor / (int32_t)LK_BROWSE_COLS);
  col = (int64_t)(b->cursor % (int32_t)LK_BROWSE_COLS);
  /* Wrap at the row end, both directions: the row is a ring of
   * LK_BROWSE_COLS cells, so (2,r)+1 is (0,r) and (0,r)-1 is (2,r). */
  col = (col + (int64_t)dx) % (int64_t)LK_BROWSE_COLS;
  if (col < 0)
    col += (int64_t)LK_BROWSE_COLS;
  /* Rows are virtual, but the cursor is int32: a huge dy saturates at the
   * last row that still holds this column instead of wrapping negative. */
  row += (int64_t)dy;
  if (row < 0)
    row = 0;
  max_row = ((int64_t)INT32_MAX - col) / (int64_t)LK_BROWSE_COLS;
  if (row > max_row)
    row = max_row;
  index = row * (int64_t)LK_BROWSE_COLS + col;
  b->cursor = (int32_t)index;
}

/* One detent is one LINEAR cell; the widened sum wraps modulo count. */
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

/* Readback only: the stored index is returned as-is, not re-encoded. */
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

/* The carousel's anchor is the cursor itself, not a row window. */
int32_t lk_browse_view_row(const lk_browse_t *b) {
  return lk_browse_cursor(b);
}

/* The result is unwrapped; the caller's count check refuses slot overflow. */
int32_t lk_browse_cell_at(int px, int py, int32_t view_row) {
  int32_t off;
  if (lk_coverflow_offset_at(px, py, &off) == 0)
    return -1;
  return view_row + off;
}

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

/* Side-cover geometry: absolute outer edge, size, rise and alpha. */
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
  int64_t mag = dist;
  if (dist == 0)
    return 0;
  if (mag < 0)
    mag = -mag;
  if (mag < 1 || mag > (int64_t)LK_COVERFLOW_SIDE_MAX)
    return 0;
  a = (int32_t)mag;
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

/* One unsigned-decimal emitter: at most `cap` low digits (overflow drops the
 * high ones), at least `width`, zero-padded on the left; zero is one digit. */
static int32_t put_dec(char *out, int32_t n, uint32_t v,
                       int32_t cap, int32_t width) {
  char digits[10];
  int32_t k = 0, i, field;
  if (v == 0u)
    digits[k++] = '0';
  while (v != 0u && k < cap) {
    digits[k++] = (char)('0' + (int)(v % 10u));
    v /= 10u;
  }
  field = k > width ? k : width;
  for (i = 0; i < field; i++)
    out[n + i] = '0';
  for (i = 0; i < k; i++)
    out[n + field - 1 - i] = digits[i];
  return n + field;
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
  n = put_dec(out, n, (uint32_t)y, 4, 4);
  out[n++] = '-';
  n = put_dec(out, n, (uint32_t)m, 2, 2);
  out[n++] = '-';
  n = put_dec(out, n, (uint32_t)d, 2, 2);
  out[n++] = ' ';
  n = put_dec(out, n, secs / 3600u, 2, 2);
  out[n++] = ':';
  n = put_dec(out, n, (secs / 60u) % 60u, 2, 2);
  out[n] = '\0';
  return n;
}

/* Raw stored row index: readback reports it, the render clamps it. */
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

#define HI_RULE_X0 26
#define HI_RULE_X1 214
#define HI_STAMP_X 32
#define HI_BAR_X 20

/* The painted band's centre and half-height come from the page's generated
 * ROWS; this hit test has no second layout table to disagree with them. */
int32_t lk_history_row_at(const lk_core *c, int py) {
  int32_t rows, cursor, first, shown, i;
  if (c == 0)
    return -1;
  rows = lk_history_rows(c);
  cursor = lk_history_cursor(c);
  shown = (int32_t)lk_nav_list_row_counts[LK_NAV_SCREEN_HISTORY];
  first = 0;
  if (cursor >= shown)
    first = cursor - (shown - 1);
  for (i = 0; i < shown; i++) {
    int32_t row = first + i;
    int32_t cy = (int32_t)lk_nav_list_row_centres[LK_NAV_SCREEN_HISTORY][i];
    int32_t r = (int32_t)lk_nav_list_row_radii[LK_NAV_SCREEN_HISTORY][i];
    if (row >= rows)
      break;
    if (py >= cy - r && py < cy + r)
      return row;
  }
  return -1;
}

/* HOME's sector is read only while the ring is armed; else c->selection. */
int32_t lk_home_cursor_readback(const lk_core *c) {
  if (c == 0)
    return 0;
  if (c->menu_polar != 0)
    return (int32_t)c->home_sel;
  return c->selection;
}

int32_t lk_playing_cursor_readback(const lk_core *c) {
  return c == 0 ? 0 : c->selection;
}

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

/* The packed selection is returned as stored; readback never unpacks it. */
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
    return lk_clamp(sel < 0 ? 0 : sel, 0, rows - 1);
  }
  slot = lk_playlist_open_slot(c);
  if (slot < 0)
    return 0;
  rows = lk_playlist_edit_rows(c);
  return lk_clamp(sel % (int32_t)LK_PLAYLIST_EDIT_BASE, 0, rows - 1);
}

int32_t lk_playlist_step(lk_core *c, int32_t rows) {
  int32_t slot, cur, max;
  if (c == 0 || rows == 0)
    return lk_playlist_cursor(c);
  slot = lk_playlist_open_slot(c);
  if (slot < 0) {
    cur = lk_clamp(c->selection, 0, lk_playlist_rows(c) - 1);
    cur = lk_clamp(cur + rows, 0, lk_playlist_rows(c) - 1);
    c->selection = cur;
    return cur;
  }
  max = lk_playlist_edit_rows(c) - 1;
  cur = lk_clamp(c->selection % (int32_t)LK_PLAYLIST_EDIT_BASE, 0, max);
  cur = lk_clamp(cur + rows, 0, max);
  c->selection = (slot + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE + cur;
  return cur;
}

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
      if (lk_playlist_entry(c, slot, (uint16_t)row, &e) != LK_USER_OK)
        return LK_USER_ERR_RANGE;
      buf[n++] = 'R';
      n = put_dec(buf, n, e.release_id, 10, 1);
      buf[n++] = 'T';
      n = put_dec(buf, n, e.track_no, 5, 1);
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

/* Generated names need no text entry and never collide with a DUP refusal. */
static int32_t make_playlist(lk_core *c) {
  int32_t n;
  for (n = 1; n <= 999; n++) {
    char name[8];
    int32_t len = 0;
    int32_t rc;
    name[len++] = 'M';
    name[len++] = 'I';
    name[len++] = 'X';
    name[len++] = ' ';
    len = put_dec(name, len, (uint32_t)n, 3, 1);
    rc = lk_playlist_create(c, name, (uint32_t)len);
    if (rc == LK_USER_ERR_DUP)
      continue;
    return rc; /* the slot, or FULL / ARG */
  }
  return LK_USER_ERR_FULL;
}

/* An empty queue is a named refusal; the entry's fields come from the queue. */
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
  /* In EDIT the row is a position inside the one open playlist. */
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

/* Every check finishes before c->selection moves: a refusal writes nothing. */
static int32_t tap_list(lk_core *c, int32_t row) {
  int32_t rows = lk_playlist_rows(c);
  int32_t slot;
  if (row < 0 || row >= rows)
    return LK_USER_ERR_RANGE;
  if (row == (int32_t)LK_PLAYLIST_ROW_LIKED) {
    /* LIKED is a record-index bitset with no map here; refuse by name. */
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

/* All status checks precede writes: a refusal writes nothing. */
static int32_t tap_edit(lk_core *c, int32_t row) {
  int32_t slot = lk_playlist_open_slot(c);
  int32_t rows, len, cur, rc, n = 0;
  if (slot < 0)
    return LK_USER_ERR_EMPTY;
  rows = lk_playlist_edit_rows(c);
  len = rows - 3;
  if (row < 0 || row >= rows)
    return LK_USER_ERR_RANGE;
  cur = lk_clamp(c->selection % (int32_t)LK_PLAYLIST_EDIT_BASE, 0, rows - 1);
  if (row == rows - 1) { /* CLOSE */
    c->selection = list_slot_row(c, slot);
    return LK_USER_OK;
  }
  if (row == rows - 2) { /* ADD: append the transport's current entry */
    rc = append_from_transport(c, slot);
    if (rc != LK_USER_OK)
      return rc; /* nothing written */
    c->selection = (slot + 1) * (int32_t)LK_PLAYLIST_EDIT_BASE +
                   lk_clamp(len, 0, lk_playlist_edit_rows(c) - 1);
    return LK_USER_OK;
  }
  if (row == rows - 3) { /* PLAY: the LOAD verb */
    /* The load uses the transport's queue; NULL maps to NO_QUEUE. */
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
        lk_clamp(cur, 0, lk_playlist_edit_rows(c) - 1);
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

#define PL_NAME_X 34
#define PL_COUNT_RIGHT 206
#define PL_BAR_X 22

/* Same generated band as the AS painter: cy is the row centre, r its
 * half-height, so the surface and the tap answer the same question. */
int32_t lk_playlist_row_at(const lk_core *c, int py) {
  int32_t rows, cursor, first, shown, i;
  if (c == 0)
    return -1;
  rows = lk_playlist_open_slot(c) >= 0 ? lk_playlist_edit_rows(c)
                                       : lk_playlist_rows(c);
  cursor = lk_playlist_cursor(c);
  shown = (int32_t)lk_nav_list_row_counts[LK_NAV_SCREEN_PLAYLIST];
  first = 0;
  if (cursor >= shown)
    first = cursor - (shown - 1);
  for (i = 0; i < shown; i++) {
    int32_t row = first + i;
    int32_t cy = (int32_t)lk_nav_list_row_centres[LK_NAV_SCREEN_PLAYLIST][i];
    int32_t r = (int32_t)lk_nav_list_row_radii[LK_NAV_SCREEN_PLAYLIST][i];
    if (row >= rows)
      break;
    if (py >= cy - r && py < cy + r)
      return row;
  }
  return -1;
}

int32_t lk_settings_cursor_readback(const lk_core *c) {
  return c == 0 ? 0 : c->selection;
}
