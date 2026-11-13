/* screens_playlist.c — the PLAYLIST screen: the user image's playlists as a
 * LIST of actions (model + render).
 *
 * THE MODEL IS NOT HERE. LIKED, the eight playlists and their entries live in
 * the user image (include/leafos/leafos_user.h, src/user.c): this file calls
 * those verbs and stores nothing. There is no leafos playlist store, no second
 * cursor over a playlist's entries and no second notion of "next": LOADING a
 * playlist is `lk_playlist_load`, which copies entry by entry through weaver's
 * own `weaver_append` (leafos_user.h "WHY THE PLAYLIST ENTRIES ARE WEAVER
 * ENTRIES"). One ordering authority.
 *
 * THE TWO PANES, AND THE ONE INT THEY LIVE IN (leafos_core.h "The two LIST
 * screens"). The cursor is `c->selection` — the legacy screen-selection field
 * `lk_selection` already answers for a ringless screen. It is not a new lk_core
 * byte because sizeof(lk_core) is pinned to the byte by the text-raster-headroom
 * gate (tests/test_text_raster.c), which this stage's contract does not own:
 *
 *   selection in [0, LK_PLAYLIST_EDIT_BASE)  LIST pane, row = selection
 *   selection >= LK_PLAYLIST_EDIT_BASE       EDIT pane,
 *                                            slot   = selection / 256 - 1
 *                                            cursor = selection % 256
 *
 * The rows ARE the options (the BROWSE rule). Kestrel's table gives this screen
 * next/select/prev taps and NO hold on any wedge, so a hold verb would be a
 * local gesture table — which is why every verb here is a row and nothing is
 * hidden behind a press-and-hold:
 *
 *   LIST  [0] LIKED   [1..n] each live playlist   [n+1] NEW
 *   EDIT  [0..len-1] the open playlist's entries  [len] ADD   [len+1] CLOSE
 *
 * A tap activates the row under the finger. In the EDIT pane the cursor is the
 * INSERTION POINT, so one tap covers two verbs without a mode: tapping the row
 * the cursor is on REMOVES it, tapping any other entry MOVES it to the cursor.
 *
 * THE ONE GAP, NAMED. `lk_playlist_load_row` takes the queue the CALLER owns —
 * `lk_playlist_load`'s own discipline — and the transport's queue
 * (`lk_pack_state.queue`, src/pack.c) is private to that TU, which this stage's
 * contract excludes. So the INPUT path passes no queue and the tap REFUSES BY
 * NAME (`LK_REASON_NO_QUEUE`, "NO QUEUE") instead of pretending to play
 * something. The verb itself is complete and gated; docs/RADIAL_OS.md §13 names
 * the one accessor that closes the gap.
 *
 * INTEGER ONLY, no heap, float, RNG or clock (AGENTS.md §2). The render reads
 * the user image and the registry token row; it writes no state. */
#include "leafos_core.h"

#include "leafos_user.h"

/* ── the row arithmetic ─────────────────────────────────────────────────── */

/* The playlist slot a LIST row names, or -1 for a verb row. Row 0 is LIKED,
 * rows 1..n are the LIVE playlists in slot order (0..LK_USER_PLAYLISTS-1, free
 * slots skipped), row n+1 is NEW. A slot order rather than "compacted" is what
 * makes the row <-> slot mapping stable while the image changes: a DELETE frees
 * a slot, it does not renumber the survivors. */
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
 * second store precisely because the packing is a fact of this file — so the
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
 * EDIT pane (src/screens_playlist.c tap_edit), where its refusal costs no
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

/* ── the render ─────────────────────────────────────────────────────────── */

/* The row block. Six rows fit under the title and clear of the status band's
 * hub line (baseline CY + 22): the last row's ink ends at 132 and the clock's
 * caps start at 133, so the list and the clock never share a pixel.
 *
 *   ROW_TOP 52, ROW_STEP 16, six rows visible -> baselines 52..132.
 *   NAME_X 34 (the accent bar sits at 22..24, clear of the round aperture's
 *   chord at those baselines), COUNT_RIGHT 206 (right-aligned, em 9). */
#define PL_ROW_TOP 52
#define PL_ROW_STEP 16
#define PL_ROWS_SHOWN 6
#define PL_NAME_X 34
#define PL_COUNT_RIGHT 206
#define PL_BAR_X 22

static lk_rgba pl_ink(const lk_core *c, int selected, uint8_t alpha) {
  lk_rgba o;
  o.a = alpha;
  if (selected != 0) {
    o.r = c->reg.tokens.ac_r;
    o.g = c->reg.tokens.ac_g;
    o.b = c->reg.tokens.ac_b;
  } else {
    o.r = c->reg.tokens.fg_r;
    o.g = c->reg.tokens.fg_g;
    o.b = c->reg.tokens.fg_b;
  }
  return o;
}

/* Decimal into `out` (no libc): returns the byte count. */
static int32_t dec(char *out, int32_t cap, int32_t v) {
  char digits[11];
  int32_t k = 0, n = 0;
  uint32_t u;
  if (out == 0 || cap <= 0)
    return 0;
  if (v < 0) {
    out[n++] = '-';
    u = (uint32_t)(-(v + 1)) + 1u;
  } else {
    u = (uint32_t)v;
  }
  if (u == 0u)
    digits[k++] = '0';
  while (u > 0u && k < (int32_t)sizeof(digits)) {
    digits[k++] = (char)('0' + (int)(u % 10u));
    u /= 10u;
  }
  while (k > 0 && n < cap - 1)
    out[n++] = digits[--k];
  out[n] = '\0';
  return n;
}

/* One text row through the ONE text pipeline (MSDF sampler, style type scale):
 * the name at the label step, the count right-aligned at the label-small step. */
static void pl_row_text(lk_core *c, int x, int baseline, const char *s,
                        int32_t len, int em, int align, uint8_t slot) {
  lk_text_style_t st;
  (void)c;
  if (len <= 0)
    return;
  /* The text pipeline paints a PALETTE SLOT, not an rgba: a row's accent is the
   * SELECTION slot, so the cursor row is named in the slot and nothing is
   * blended (the ring's label rule). */
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = (uint8_t)align;
  st.flags = 0;
  (void)lk_text_draw_styled(c, x, baseline, s, (int)len, em, 0, slot, &st);
}

/* Title at the label step, the PLAYING rows' own anchor: pen (59, 30), LEFT, so
 * the three transport/list screens name themselves in the same corner. */
static void pl_title(lk_core *c, const char *s, int32_t len) {
  pl_row_text(c, 59, 30, s, len, (int)LEAFOS_STYLE_TYPE_LABEL_EM_PX,
              (int)LK_TEXT_ALIGN_LEFT, (uint8_t)LK_TOKEN_TEXT);
}

void lk_playlist_draw(lk_core *c) {
  int32_t rows, slot, cursor, first, i;
  int edit;
  if (c == 0)
    return;
  slot = lk_playlist_open_slot(c);
  edit = slot >= 0;
  rows = edit ? lk_playlist_edit_rows(c) : lk_playlist_rows(c);
  cursor = lk_playlist_cursor(c);
  pl_title(c, "PLAYLIST", 8);
  /* The viewport follows the cursor with no context row of its own: six rows on
   * a 240 px panel is a window, and a window that jumps a whole page under the
   * finger is a list nobody can aim in. */
  first = 0;
  if (cursor >= PL_ROWS_SHOWN)
    first = cursor - (PL_ROWS_SHOWN - 1);
  for (i = 0; i < PL_ROWS_SHOWN && first + i < rows; i++) {
    int32_t row = first + i;
    int baseline = PL_ROW_TOP + i * PL_ROW_STEP;
    int selected = row == cursor;
    char label[24];
    int32_t len;
    int32_t n = lk_playlist_row_len(c, row);
    int sloti = selected ? (int)LK_TOKEN_SELECTION : (int)LK_TOKEN_TEXT;
    /* The accent MARK for the cursor row: a 3 px bar at the row's left edge.
     * Geometry in one system colour, exactly the back bar's rule — an accent
     * with no geometry behind it is decoration. */
    if (selected != 0) {
      int yy;
      for (yy = 0; yy < 11; yy++)
        c_line(&c->cc, PL_BAR_X, baseline - 10 + yy, PL_BAR_X + 2,
               baseline - 10 + yy,
               lk_cpaint_solid(pl_ink(c, 1, (uint8_t)LEAFOS_STYLE_ACCENT_ALPHA)));
    }
    len = lk_playlist_row_label(c, row, label, (int32_t)sizeof(label));
    if (len > 0)
      pl_row_text(c, PL_NAME_X, baseline, label, len,
                  (int)LEAFOS_STYLE_TYPE_LABEL_EM_PX, (int)LK_TEXT_ALIGN_LEFT,
                  (uint8_t)sloti);
    if (n >= 0) {
      char num[8];
      int32_t nl = dec(num, (int32_t)sizeof(num), n);
      /* Right-aligned at PL_COUNT_RIGHT: the count is a column, so it ends on
       * one x whatever its width (a right-aligned run is what the style's
       * align field exists for). */
      pl_row_text(c, PL_COUNT_RIGHT, baseline, num, nl,
                  (int)LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX,
                  (int)LK_TEXT_ALIGN_RIGHT, (uint8_t)sloti);
    }
  }
}

/* The ROW a panel y lands on. The band is the row's ink box, not its baseline:
 * the label step's caps sit above the baseline and the count's do too, so a
 * band of 12 px starting 10 px above the baseline catches the glyphs and leaves
 * a 4 px gap between rows (a tap in the gap is not a tap on a row: 4 px is the
 * Fitts margin a 16 px pitch can afford). One layout, two readers — the draw
 * above and this test — so they cannot drift. */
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
