/* table.h — THE SCREEN PAGE TABLE, written in C (docs/SCREEN.md, 'Why the table
 * is C and not generated').
 *
 * One `static const` array of designated initialisers, indexed BY the
 * LK_SCREEN_* id, and the one accessor that reads it (`lk_page`, at the bottom
 * of this file). That is the whole of it: `lk_page(c->screen)` is the dispatch
 * decision src/layers.c used to take with a chain of comparisons, so a seventh
 * screen is a row here and no edit to a layer function. The rows are the same
 * six the generated header carried, field for field and value for value — that
 * header, the JSON it was declared in and the emitter that built it are gone
 * because six rows do not need a second language, a code generator and a
 * freshness check to stay in step with the enum.
 *
 * WHY A HEADER, AND NOT A TABLE.C. The rows name functions this unit does not
 * define, and a table is read through an accessor that inlines to a bounds check
 * and an address. Both facts are why this file is TEXT included by the one TU
 * that reads the table (src/layers.c) rather than a TU of its own, and the second
 * one is measurable: with the array defined in a separate translation unit the C
 * compiler can no longer fold a row field at the use site (an `extern const`
 * object is not a compile-time constant to it), one predicate that used to inline
 * stops inlining, and the published wasm module changes size — `npm test`'s
 * byte-drift row says so by name. The gate's rule is that a translation of this
 * table moves no byte of the artefact, so the table stays where the accessor can
 * see it. (See docs/SCREEN.md for the module-size measurement.)
 *
 * WHAT THE COMPILER NOW CHECKS, WHICH NO TEXT EMITTER COULD. A row names a hook
 * by its C identifier, so every hook is type-checked against `lk_screen_page` in
 * the TU that includes this file; a designator at or past LK_SCREEN_COUNT is an
 * out-of-bounds initialiser; and the assertions below hold the table's element
 * count to the enum and each row's index to its wire-visible value. The emitter's
 * `--check` could only prove that a committed artefact matched the declaration
 * that produced it; nothing in that chain could see a hook whose signature had
 * moved, because the emitter copied the name without its type.
 *
 * WHAT IS ASSERTED HERE AND WHAT IS NOT, stated rather than implied. The element
 * count is a `_Static_assert`, and the explicit `[LK_SCREEN_COUNT]` bound makes
 * an id past the enum a build error. The rule "a row draws something" — with
 * `draw` the only frame slot a row has, a row without one draws a blank screen —
 * CANNOT be a `_Static_assert` on these toolchains, and
 * that is measured rather than assumed: reading a member of a `const` aggregate
 * is not an integer constant expression to arm-none-eabi-gcc ("expression in
 * static assertion is not constant", and the `enum` spelling fails the same way
 * with "enumerator value is not an integer constant"), so a per-row assertion on
 * `row.draw != 0` would break the arm and wasm builds this file is compiled into.
 * The rule is therefore asserted where it can be — tests/test_screen_table.c
 * walks every id through `lk_page` and fails the gate on a row with no `draw` —
 * and
 * the compiler's share of it is that every hook a row DOES name is callable with
 * `lk_core *`, because a row's initialiser is type-checked against the struct. No
 * runtime check is added to the accessor for it: an accessor that validated its
 * table would be a second answer at every frame.
 *
 * THE ROWS ARE THE DECLARATION. Nothing here is derived from another file, and
 * nothing has to be regenerated after an edit: `caps`, `arc` and `param` are the
 * row's declared capability facts, and the predicates in src/layers.c read them.
 */

#ifndef LK_SCREEN_TABLE_H
#define LK_SCREEN_TABLE_H

#include "leafos_core.h"

/* BROWSE's grid painter: the face is still src/browse.c's. No row names it any
 * more — the page (src/screens/browse/page.c) calls it and this file names the
 * page — but the declaration belongs here, with the other facts about rows. */
#include "leafos_browse.h"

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
 * value and not a default: the arc that four screens paint today is
 * this field's absence written as a borrowed value (c->volume). */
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

/* docs/SCREEN.md, 'the interface, one struct'. `draw` is THE frame slot: a
 * page's row names it and the page draws its WHOLE picture in one function
 * through the sketch verbs, in the order its picture needs — wash, art, face,
 * scrim, controls, rows, band — with the layout's chrome verbs called by the
 * PAGE (docs/SCREEN.md, 'Inheritance, concretely').
 *
 * IT IS THE ONLY FRAME SLOT A ROW HAS. The five columns it replaced (`face` and
 * the `gfx`/`menu`/`ctrl`/`text` passes) and the four `lk_layer_*` routing
 * functions were deleted together in `leafos.screens-last-legacy-pass`, so a
 * row can never name a pass that no longer exists and `lk_draw` has one arm.
 * A row with no `draw` draws a blank screen; that is the failure
 * tests/test_screen_table.c exists for.
 *
 * `cursor` is the READBACK and not a second pass: it takes the core by
 * CONST pointer and returns the page's own cursor, because the one int
 * `c->selection` carries three encodings and the page that writes one is
 * the only unit that can decode it without a screen switch. It is the same
 * shape as a hook (a slot in this struct, named by a row) and a different
 * signature because it is asked, not called to draw. It is REQUIRED on every
 * row.
 *
 * `name` is the screen's own name line as a fact. `ind` is NULL on every
 * row because the status band belongs to the layout
 * (screens/layout.c lk_layer_ind) and there is no per-screen indicator
 * pass.
 */
typedef struct lk_screen_page {
  const char *name;        /* the screen's own name line; NULL draws none */
  uint16_t caps;           /* LK_CAP_* - capability flags, NEVER a screen test */
  uint8_t arc;             /* LK_ARC_* - which parameter the status arc shows */
  uint8_t param;           /* LK_PARAM_* - which parameter the wheel drives */
  void (*draw)(lk_core *); /* THE frame: the page's whole picture, one hook */
  void (*ind)(lk_core *);
  /* the page's own cursor readback - see the `cursor` paragraph above */
  int32_t (*cursor)(const lk_core *c);
} lk_screen_page;

/* THE PAGE BODIES AND READBACKS THAT ARE NOT IN A PUBLISHED HEADER. A row's
 * initialiser needs a declaration before it, so the ones whose own units export
 * no header are declared here — the same declarations src/layers.c used to carry
 * when the row's hooks were named in a generated file. `lk_playlist_draw` and
 * `lk_history_draw` are NOT repeated: include/leafos/leafos_core.h already
 * declares them, and a second spelling of a signature is a thing that can
 * drift. The two PAGE hooks that call those painters are declared here, because
 * a page is not published surface. */
void lk_home_draw(lk_core *c);     /* src/screens/home/page.c, the `draw` slot */
void lk_playing_draw(lk_core *c);  /* src/screens/playing/page.c, the `draw` slot */
/* BROWSE's whole-frame hook, and NOT lk_browse_draw: the grid's painter is the
 * exported body in src/browse.c (include/leafos/leafos_browse.h) and the page
 * CALLS it. Two names on purpose — one is the picture, the other is the frame
 * the picture sits in — so a caller cannot mistake the grid for the screen. */
void lk_browse_page_draw(lk_core *c); /* src/screens/browse/page.c, `draw` */
/* PLAYLIST's whole-frame hook, and NOT lk_playlist_draw — the same split BROWSE
 * makes, for the same reason: the list face is the exported body in
 * src/screens_playlist.c (include/leafos/leafos_core.h, byte-identical) and this
 * page CALLS it. The row names the frame, never the painter. */
void lk_playlist_page_draw(lk_core *c); /* src/screens/playlist/page.c, `draw` */
/* HISTORY's whole-frame hook, and NOT lk_history_draw — the same split BROWSE
 * and PLAYLIST make, for the same reason: the session timeline is the exported
 * body in src/screens_history.c (include/leafos/leafos_core.h, byte-identical)
 * and this page CALLS it. The row names the frame, never the painter. */
void lk_history_page_draw(lk_core *c); /* src/screens/history/page.c, `draw` */
/* SETTINGS' whole-frame hook, and the first page whose frame carries a control
 * ABOVE the scrim as well as a face below it. The composer and the name line it
 * sequences are the bodies below: the row names THIS function, and the hook
 * CALLS both halves in the order the scrim's position requires — they are not
 * row hooks and cannot be, because `draw` is the only frame slot a row has.
 * tests/test_settings_parity.c measures that order rather than asserting it. */
void lk_settings_page_draw(lk_core *c); /* src/screens/settings/page.c, `draw` */
void lk_settings_menu(lk_core *c);      /* src/screens/settings/page.c, frozen */
void lk_settings_ctrl(lk_core *c);      /* src/screens/settings/page.c, frozen */

/* THE READBACK HOOKS (docs/SCREEN.md, 'The cursor'). Each one is the page's OWN
 * decode of its own cursor encoding, in the unit that writes that encoding: the
 * ring sector (home/page.c), the row-major grid index (browse.c), and the legacy
 * `c->selection` int as PLAYLIST, HISTORY, PLAYING and SETTINGS store it. NOT ONE
 * OF THEM RE-ENCODES: the packed PLAYLIST panes stay packed, the grid index stays
 * row * LK_BROWSE_COLS + col, and the ring stays home_sel. */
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

/* THE TABLE. `static` to the TU that includes this file and returned by address
 * from `lk_page` below: src/layers.c is the ONE reader, so no other unit reads a
 * row's fields. The explicit [LK_SCREEN_COUNT] bound is the first check — a row
 * designated for an id the core does not have does not compile. */
static const lk_screen_page lk_screen_pages[LK_SCREEN_COUNT] = {
    [LK_SCREEN_HOME] =
        {
            /* MENU ONLY: no WEDGES, so no wedge verb may resolve here.
             * The ring is the six sectors; the medallion swallows. */
            .name = "HOME",
            .caps = LK_CAP_MEDALLION,
            .arc = LK_ARC_VOLUME,
            .param = LK_PARAM_VOLUME,
            .draw = lk_home_draw,
            .cursor = lk_home_cursor_readback,
        },
    [LK_SCREEN_BROWSE] =
        {
            .name = "BROWSE",
            .caps = LK_CAP_BEZEL,
            .arc = LK_ARC_NONE,
            .param = LK_PARAM_CURSOR,
            /* `draw` IS THIS ROW'S ONLY FRAME SLOT (docs/SCREEN.md, 'the
             * interface, one struct'). The grid itself is still src/browse.c's
             * lk_browse_draw — exported, frozen and called by this hook — so
             * this row names the page that sequences the frame, not the
             * painter. The two gates the deleted menu pass applied
             * (layers[2].visible and menu_polar) live in the hook, and
             * tests/test_browse_parity.c pins the frame to the numbers the
             * legacy sequence proved. */
            .draw = lk_browse_page_draw,
            .cursor = lk_browse_cursor_readback,
        },
    [LK_SCREEN_PLAYING] =
        {
            /* TRANSPORT ONLY in the spoke band: the only WEDGES row, and
             * therefore the only screen a wedge verb may resolve on. */
            .name = "PLAYING",
            .caps = LK_CAP_MEDALLION | LK_CAP_WEDGES | LK_CAP_BEZEL,
            .arc = LK_ARC_SEEK,
            .param = LK_PARAM_SEEK,
            .draw = lk_playing_draw,
            .cursor = lk_playing_cursor_readback,
        },
    [LK_SCREEN_PLAYLIST] =
        {
            .name = "PLAYLIST",
            .caps = LK_CAP_LIST | LK_CAP_BEZEL,
            .arc = LK_ARC_NONE,
            .param = LK_PARAM_CURSOR,
            /* `draw` IS THIS ROW'S ONLY FRAME SLOT. The list itself is still
             * src/screens_playlist.c's lk_playlist_draw — exported, frozen and
             * called by this hook — so this row names the page that sequences
             * the frame, not the face. The two gates the deleted menu pass
             * applied (layers[2].visible and menu_polar) live in the hook, and
             * tests/test_playlist_parity.c pins the frame to the numbers the
             * legacy sequence proved. The PACKED cursor encoding in
             * `c->selection` does not move: the page neither reads nor writes
             * it, and lk_playlist_cursor_readback answers as it always did. */
            .draw = lk_playlist_page_draw,
            .cursor = lk_playlist_cursor_readback,
        },
    [LK_SCREEN_HISTORY] =
        {
            .name = "HISTORY",
            .caps = LK_CAP_LIST | LK_CAP_BEZEL,
            .arc = LK_ARC_NONE,
            .param = LK_PARAM_CURSOR,
            /* `draw` IS THIS ROW'S ONLY FRAME SLOT. The timeline itself is
             * still src/screens_history.c's lk_history_draw — exported, frozen
             * and called by this hook — so this row names the page that
             * sequences the frame, not the face. The two gates the deleted menu
             * pass applied (layers[2].visible and menu_polar) live in the hook,
             * and tests/test_history_parity.c pins the frame to the numbers the
             * legacy sequence proved. The ROW-INDEX encoding in `c->selection`
             * does not move: the page neither reads nor writes it, and
             * lk_history_cursor_readback answers as it always did. */
            .draw = lk_history_page_draw,
            .cursor = lk_history_cursor_readback,
        },
    [LK_SCREEN_SETTINGS] =
        {
            .name = "SETTINGS",
            .caps = LK_CAP_MEDALLION | LK_CAP_BEZEL,
            .arc = LK_ARC_NONE,
            .param = LK_PARAM_NONE,
            /* `draw` IS THIS ROW'S ONLY FRAME SLOT, and SETTINGS is the row
             * whose picture IS the split the scrim makes: `lk_settings_page_draw`
             * sequences the frame and CALLS lk_settings_menu (the centre
             * composer, BELOW the scrim) and lk_settings_ctrl (the name line,
             * ABOVE it) under the same two gates the deleted menu and ctrl
             * passes applied — layers[2].visible and menu_polar. Both bodies are
             * the shipped painters and both keep their declarations above;
             * neither is a row hook, because a row has one frame slot.
             * tests/test_settings_parity.c measures the order rather than
             * asserting it. The legacy selection int in `c->selection` does not
             * move: the page neither reads nor writes it. */
            .draw = lk_settings_page_draw,
            .cursor = lk_settings_cursor_readback,
        },
};

/* ONE ROW PER LK_SCREEN_* ID, asserted rather than hoped for. With the explicit
 * bound above, a gap in the middle is the only way the table can come up short —
 * and a gap is a zeroed row, which tests/test_screen_table.c rejects by walking
 * every id (see this file's header for why that half is a test and not an
 * assertion here). A table that grows a row the enum does not have fails either
 * assertion, and a row whose designator is past the bound fails to compile. */
_Static_assert(sizeof(lk_screen_pages) / sizeof(lk_screen_pages[0]) ==
                   (size_t)LK_SCREEN_COUNT,
               "table: the page table has exactly one row per LK_SCREEN_* id");

/* THE ONE READER of the table. `id` is a LK_SCREEN_* value and the answer is
 * that id's row.
 *
 * AN ID THE CORE DOES NOT HAVE IS NOT A ROW: `id >= LK_SCREEN_COUNT` answers
 * NULL, which draws nothing — the same frame the switch chain this table
 * replaced drew for an unknown screen. Every caller therefore checks for NULL
 * before dereferencing, exactly as it did against the previous accessor.
 *
 * `static inline` for the same reason the previous accessor was: it is a bounds
 * check and an address, and a call per layer pass per frame is a cost this table
 * does not have to add. */
static inline const lk_screen_page *lk_page(uint8_t id) {
  if (id >= (uint8_t)LK_SCREEN_COUNT)
    return 0;
  return &lk_screen_pages[id];
}

#endif /* LK_SCREEN_TABLE_H */
