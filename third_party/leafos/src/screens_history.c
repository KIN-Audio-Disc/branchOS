/* screens_history.c — the LISTENING HISTORY screen: the recorded sessions as a
 * timeline, NEWEST FIRST, with a rule between them and each session's own
 * timestamp (model + render).
 *
 * THE MODEL IS NOT HERE. The sessions live in the user image
 * (include/leafos/leafos_user.h: 64 x 24 B, a ring, written in AGE order) and
 * src/user.c owns every rule that makes one — the 30-minute gap, the host clock
 * and the anchoring of a session that opened before any reading arrived. This
 * file READS them, newest first (`lk_history_get_recent`), and draws them.
 *
 * THE ONE CLAIM THIS FILE EXISTS FOR, besides the timeline: A SESSION WITH NO
 * HOST TIME DRAWS AS `UNTIMED`, NEVER AS `00:00`. The record's 0/0 epochs mean
 * UNKNOWN (leafos_user.h: "0 is 'no reading', not '1970-01-01T00:00:00Z'"), so
 * the stamp function below is the single place that turns a session into text,
 * and it answers "UNTIMED" for `untimed != 0` before it looks at either epoch.
 * A timed session that really began at midnight UTC reads "1970-01-01 00:00",
 * which is a DIFFERENT string — that is the pair tests/test_screens_lists.c
 * asserts, because "they look the same" is exactly the bug this rule prevents.
 *
 * THE CURSOR is `c->selection`, the legacy screen-selection field `lk_selection`
 * already answers for a ringless screen (leafos_core.h "The two LIST screens").
 * A HISTORY row has NO VERB: a session is a record of something that happened,
 * not a control, so the surface only moves the cursor and nothing here changes
 * state but that one int.
 *
 * INTEGER ONLY, no heap, no float, no RNG, no clock (AGENTS.md §2). The epoch
 * comes from the user image, the civil date from a day count, and the draw
 * reads the registry token row.
 *
 * Path note for a reader: this file is `src/screens_history.c` (the name the
 * CMake source list uses), and leafos_core.h / leafos_user.h both cite it that
 * way. */
#include "leafos_core.h"

#include "leafos_user.h"

/* ── the stamp: a session's own time, as text ───────────────────────────── */

/* Written so a reader can check it: 400 years is 146,097 days, so a day count
 * splits into eras exactly, and month/day fall out of the day-of-year with one
 * integer division by 153 (Howard Hinnant's civil_from_days, in its integer
 * form). No libm, no libc, no `struct tm`, no timezone — the epoch is UTC and
 * this says so rather than guessing an offset the core does not know. */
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
static lk_rgba hi_sel_ink(const lk_core *c) {
  lk_rgba o;
  o.r = c->reg.tokens.ac_r;
  o.g = c->reg.tokens.ac_g;
  o.b = c->reg.tokens.ac_b;
  o.a = (uint8_t)LEAFOS_STYLE_ACCENT_ALPHA;
  return o;
}

static void hi_text(lk_core *c, int x, int baseline, const char *s, int32_t len,
                    int em, int align, uint8_t slot) {
  lk_text_style_t st;
  if (len <= 0)
    return;
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = (uint8_t)align;
  st.flags = 0;
  (void)lk_text_draw_styled(c, x, baseline, s, (int)len, em, 0, slot, &st);
}

/* "R<id>T<n>" — the entry handle the user image stores (a reference, not a
 * title: the wire has no title for an entry, leafos_user.h). */
static int32_t entry_text(const lk_user_entry_t *e, char *out, int32_t cap) {
  char digits[11];
  int32_t n = 0, k;
  uint32_t v;
  if (out == 0 || cap < 6)
    return 0;
  out[n++] = 'R';
  v = e->release_id;
  k = 0;
  if (v == 0u)
    digits[k++] = '0';
  while (v > 0u && k < (int32_t)sizeof(digits)) {
    digits[k++] = (char)('0' + (int)(v % 10u));
    v /= 10u;
  }
  while (k > 0 && n < cap - 4)
    out[n++] = digits[--k];
  out[n++] = 'T';
  v = e->track_no;
  k = 0;
  if (v == 0u)
    digits[k++] = '0';
  while (v > 0u && k < (int32_t)sizeof(digits)) {
    digits[k++] = (char)('0' + (int)(v % 10u));
    v /= 10u;
  }
  while (k > 0 && n < cap - 1)
    out[n++] = digits[--k];
  out[n] = '\0';
  return n;
}

void lk_history_draw(lk_core *c) {
  int32_t rows, cursor, first, i;
  lk_rgba rule_ink;
  if (c == 0)
    return;
  rows = lk_history_rows(c);
  cursor = lk_history_cursor(c);
  hi_text(c, 59, 30, "HISTORY", 7, (int)LEAFOS_STYLE_TYPE_LABEL_EM_PX,
          (int)LK_TEXT_ALIGN_LEFT, (uint8_t)LK_TOKEN_TEXT);
  first = 0;
  if (cursor >= HI_ROWS_SHOWN)
    first = cursor - (HI_ROWS_SHOWN - 1);
  for (i = 0; i < HI_ROWS_SHOWN && first + i < rows; i++) {
    int32_t row = first + i;
    int top = HI_ROW_TOP + i * HI_ROW_STEP;
    int selected = row == cursor;
    int slot = selected ? (int)LK_TOKEN_SELECTION : (int)LK_TOKEN_TEXT;
    lk_user_session_t s;
    char stamp[17];
    int32_t slen;
    if (lk_history_get_recent(c, row, &s) != LK_USER_OK)
      continue;
    /* THE RULE between sessions. TEXT at the hairline alpha: a weight, not a
     * fourth colour. */
    rule_ink.r = c->reg.tokens.fg_r;
    rule_ink.g = c->reg.tokens.fg_g;
    rule_ink.b = c->reg.tokens.fg_b;
    rule_ink.a = (uint8_t)LEAFOS_STYLE_HAIRLINE_ALPHA;
    c_line(&c->cc, HI_RULE_X0, top, HI_RULE_X1, top, lk_cpaint_solid(rule_ink));
    if (selected != 0) {
      int yy;
      for (yy = 0; yy < 11; yy++)
        c_line(&c->cc, HI_BAR_X, top + 5 + yy, HI_BAR_X + 2, top + 5 + yy,
               lk_cpaint_solid(hi_sel_ink(c)));
    }
    slen = lk_history_stamp(&s, stamp, (int32_t)sizeof(stamp));
    hi_text(c, HI_STAMP_X, top + 12, stamp, slen,
            (int)LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, (int)LK_TEXT_ALIGN_LEFT,
            (uint8_t)slot);
    {
      char line[24];
      int32_t n = entry_text(&s.first, line, (int32_t)sizeof(line));
      if (n > 0 && n < (int32_t)sizeof(line) - 1) {
        line[n++] = '>';
        n += entry_text(&s.last, line + n, (int32_t)sizeof(line) - n);
      }
      hi_text(c, HI_RULE_X1, top + 12, line, n,
              (int)LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, (int)LK_TEXT_ALIGN_RIGHT,
              (uint8_t)slot);
    }
  }
}

/* The ROW a panel y lands on: a 30 px band per session, 14 px of it the row's
 * own (rule + stamp), so the gap between sessions is not a target. One layout,
 * two readers (the draw above and this test). */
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
