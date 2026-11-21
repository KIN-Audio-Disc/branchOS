/* table.h — THE SCREEN CAPABILITY TABLE (docs/SCREEN.md, 'Why the table is C
 * and not generated').
 *
 * The six C page units and their draw hooks were retired after the AS World
 * cutover. What remains is the wire-visible declaration each screen still owns:
 * its name, capability flags, the status arc, the wheel parameter and its
 * cursor readback. src/layers.c reads those facts through `lk_page`; no frame
 * is drawn from this table, and the shipped core's lk_draw refuses a C page.
 * The rows are one per LK_SCREEN_* id, asserted below.
 */
#ifndef LK_SCREEN_TABLE_H
#define LK_SCREEN_TABLE_H

#include "leafos_core.h"

/* CAPABILITY FLAGS (docs/SCREEN.md, 'the interface, one struct').
 * A flag is an answer to a question a layer asks about the panel, so it
 * is never a screen test: PLAYLIST and HISTORY carry the same flags
 * and are two different screens. Their bit order is the doc's order,
 * so a new capability takes the next bit instead of renumbering the
 * word.
 * DISJOINT RING AND WEDGES: a tap resolves by zone, never both, and the
 * vocabulary follows the drawn control. HOME (no WEDGES) resolves ring
 * taps to menu sectors and swallows its medallion; PLAYING (WEDGES) is
 * the only row whose spoke band may resolve to a wedge verb. */
typedef enum {
  LK_CAP_MEDALLION = 1 << 0, /* the centred medallion is drawn */
  LK_CAP_WEDGES = 1 << 1,    /* the wedge band is a DRAWN control */
  LK_CAP_COVER = 1 << 2,     /* release art is shown 1:1 */
  LK_CAP_LIST = 1 << 3,      /* a scrolling list: the wheel steps rows */
  LK_CAP_BEZEL = 1 << 4      /* the back bar is drawn */
} lk_screen_cap;

/* LK_ARC_* - which parameter the status band's arc shows. NONE is a
 * value and not a default. */
typedef enum {
  LK_ARC_NONE = 0,
  LK_ARC_VOLUME = 1,
  LK_ARC_SEEK = 2
} lk_screen_arc;

/* LK_PARAM_* - which parameter the wheel drives. CURSOR is the list and
 * grid walk (one detent is one row or one cell, not a value on an
 * arc), and NONE is a screen that claims no wheel at all. */
typedef enum {
  LK_PARAM_NONE = 0,
  LK_PARAM_VOLUME = 1,
  LK_PARAM_SEEK = 2,
  LK_PARAM_CURSOR = 3
} lk_screen_param;

/* docs/SCREEN.md, 'the interface, one struct'. There is no frame slot: `draw`
 * and `ind` went with the C pages. `cursor` stays REQUIRED on every row — the
 * one int `c->selection` carries three encodings, and only the unit that writes
 * one can decode it without a screen switch. `name` is the name line as a fact. */
typedef struct lk_screen_page {
  const char *name;    /* the screen's own name line; NULL draws none */
  uint16_t caps;       /* LK_CAP_* - capability flags, NEVER a screen test */
  uint8_t arc;         /* LK_ARC_* - which parameter the status arc shows */
  uint8_t param;       /* LK_PARAM_* - which parameter the wheel drives */
  int32_t (*cursor)(const lk_core *c); /* the page's own cursor readback */
} lk_screen_page;

/* THE CURSOR READBACKS (docs/SCREEN.md, 'The cursor'). Each is the decode owned
 * by the unit that writes that encoding: the ring sector, the row-major grid
 * index, and the legacy selection int. None re-encodes. */
int32_t lk_home_cursor_readback(const lk_core *c);
int32_t lk_browse_cursor_readback(const lk_core *c);
int32_t lk_playing_cursor_readback(const lk_core *c);
int32_t lk_playlist_cursor_readback(const lk_core *c);
int32_t lk_history_cursor_readback(const lk_core *c);
int32_t lk_settings_cursor_readback(const lk_core *c);

/* ROW INDEX == ID, and the enum is the wire (input_state, the wasm exports), so
 * these are assertions about a frozen ABI and not about a preference. */
_Static_assert((int)LK_SCREEN_HOME == 0,
               "table: row 0 is LK_SCREEN_HOME (the enum is wire-visible)");
_Static_assert((int)LK_SCREEN_BROWSE == 1,
               "table: row 1 is LK_SCREEN_BROWSE (the enum is wire-visible)");
_Static_assert((int)LK_SCREEN_PLAYING == 2,
               "table: row 2 is LK_SCREEN_PLAYING (the enum is wire-visible)");
_Static_assert((int)LK_SCREEN_PLAYLIST == 3,
               "table: row 3 is LK_SCREEN_PLAYLIST (the enum is wire-visible)");
_Static_assert((int)LK_SCREEN_HISTORY == 4,
               "table: row 4 is LK_SCREEN_HISTORY (the enum is wire-visible)");
_Static_assert((int)LK_SCREEN_SETTINGS == 5,
               "table: row 5 is LK_SCREEN_SETTINGS (the enum is wire-visible)");

/* THE ROWS. The capability facts are unchanged: input, the status band and the
 * media/pack machinery read them by id. Only the retired C page's `draw` and
 * `ind` columns are gone. The explicit [LK_SCREEN_COUNT] bound rejects a row
 * designated for an id the core does not have. */
static const lk_screen_page lk_screen_pages[LK_SCREEN_COUNT] = {
    [LK_SCREEN_HOME] = {"HOME", LK_CAP_MEDALLION, LK_ARC_VOLUME,
                        LK_PARAM_VOLUME, lk_home_cursor_readback},
    [LK_SCREEN_BROWSE] = {"BROWSE", LK_CAP_BEZEL, LK_ARC_NONE,
                          LK_PARAM_CURSOR, lk_browse_cursor_readback},
    [LK_SCREEN_PLAYING] = {"PLAYING",
                           LK_CAP_MEDALLION | LK_CAP_WEDGES | LK_CAP_BEZEL,
                           LK_ARC_SEEK, LK_PARAM_SEEK,
                           lk_playing_cursor_readback},
    [LK_SCREEN_PLAYLIST] = {"PLAYLIST", LK_CAP_LIST | LK_CAP_BEZEL,
                            LK_ARC_NONE, LK_PARAM_CURSOR,
                            lk_playlist_cursor_readback},
    [LK_SCREEN_HISTORY] = {"HISTORY", LK_CAP_LIST | LK_CAP_BEZEL,
                           LK_ARC_NONE, LK_PARAM_CURSOR,
                           lk_history_cursor_readback},
    [LK_SCREEN_SETTINGS] = {"SETTINGS", LK_CAP_MEDALLION | LK_CAP_BEZEL,
                            LK_ARC_NONE, LK_PARAM_NONE,
                            lk_settings_cursor_readback},
};
_Static_assert(sizeof(lk_screen_pages) / sizeof(lk_screen_pages[0]) ==
                   (size_t)LK_SCREEN_COUNT,
               "table: the page table has exactly one row per LK_SCREEN_* id");

/* THE ONE READER of the table: a bounds check and an address, inlined. An id
 * the enum does not have is not a row — the NULL every caller already checks. */
static inline const lk_screen_page *lk_page(uint8_t id) {
  if (id >= (uint8_t)LK_SCREEN_COUNT)
    return 0;
  return &lk_screen_pages[id];
}

#endif /* LK_SCREEN_TABLE_H */
