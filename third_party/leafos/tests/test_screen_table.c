/* test_screen_table.c — the screen page table's own gate (src/screens/table.h).
 *
 * WHAT THIS IS FOR. The table used to be declared in JSON and emitted into a
 * header, and the gate's only proof was `generate.py --check`: it regenerated
 * the header in memory and compared it with the committed one. That proved the
 * artefact matched the declaration that produced it, and NOTHING else — in
 * particular nothing proved that the table matched the LK_SCREEN_* enum
 * (docs/SCREEN.md, 'Why the table is C and not generated'). The table is C now,
 * so the compiler took the half it can see: every hook in a row is type-checked
 * against `lk_screen_page`, a designator past LK_SCREEN_COUNT does not compile,
 * and the element count is asserted against LK_SCREEN_COUNT in table.h itself
 * (`_Static_assert`, not a loop — see there, and see the header comment there
 * for why the per-row "draws something" rule cannot be a static assertion on
 * arm-none-eabi-gcc). What is left for a reader to check by VALUE is this file.
 *
 * WHAT IT ASSERTS, walking the table through its one reader `lk_page`:
 *   1. every LK_SCREEN_* id has a row — `lk_page(id)` is non-NULL for all six,
 *      so no id falls into the accessor's out-of-range branch;
 *   2. every row is COMPLETE: a name line and the required cursor readback;
 *   3. every row NAMES A DRAW HOOK: `draw` is the only frame slot a row has —
 *      the `gfx`/`menu`/`ctrl`/`text` columns and the `face` field were deleted
 *      with the four `lk_layer_*` routing functions
 *      (`leafos.screens-last-legacy-pass`) — so a row without one draws a blank
 *      screen, and that is the failure this test exists for. `ind` is
 *      deliberately NOT counted: the status band belongs to the layout
 *      (src/screens/layout.c lk_layer_ind), it is NULL on every row, and a row
 *      whose only hook were `ind` would still draw nothing;
 *   4. an id the enum does not have is NOT a row: LK_SCREEN_COUNT and 255 both
 *      answer NULL, which is the "draws nothing" the old switch chain's default
 *      branch was.
 *
 * RULE 4 USED TO BE "draw AND THE LEGACY PASSES ARE ALTERNATIVES". It is gone
 * with the alternatives: a row has one frame slot, so there is nothing left for
 * it to name twice.
 *
 * WHAT IT DOES NOT DO, on purpose: it does not call a hook. Every non-NULL hook
 * in the table is callable with `lk_core *` because that is the row type the
 * initialiser is checked against — the COMPILER proves it, in table.h, and a
 * runtime call here would prove nothing the build had not already refused. It
 * also does not pin a row's VALUES (caps/arc/param): those are a declaration of
 * what each screen is, and the frames, the predicates and the goldens are where
 * a wrong value shows up.
 *
 * Exit non-zero on any failure. CTest row: screen-table.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "leafos_core.h"
#include "screens/table.h"

static int failures = 0;

#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      failures++;                                                              \
      printf("CHECK FAILED: ");                                                \
      printf(__VA_ARGS__);                                                     \
      printf("\n");                                                            \
    }                                                                          \
  } while (0)

/* Does this row name the pass that paints? `ind` is excluded: the layout owns
 * the status band, so an `ind` hook is never called and cannot stand in for a
 * face (see the header comment). */
static int row_names_draw(const lk_screen_page *p) { return p->draw != 0; }

int main(void) {
  int id;
  static const char *const expected[LK_SCREEN_COUNT] = {
      [LK_SCREEN_HOME] = "HOME",       [LK_SCREEN_BROWSE] = "BROWSE",
      [LK_SCREEN_PLAYING] = "PLAYING", [LK_SCREEN_PLAYLIST] = "PLAYLIST",
      [LK_SCREEN_HISTORY] = "HISTORY", [LK_SCREEN_SETTINGS] = "SETTINGS",
  };

  /* THE TABLE'S SIZE IS AN ASSERTION IN C, not a loop here: table.h carries
   * `_Static_assert(sizeof(table) / sizeof(table[0]) == LK_SCREEN_COUNT, ...)`.
   * This test starts from the enum, which is the other side of that claim. */
  printf("screen-table: LK_SCREEN_COUNT is %d\n", (int)LK_SCREEN_COUNT);

  for (id = 0; id < (int)LK_SCREEN_COUNT; id++) {
    const lk_screen_page *p = lk_page((uint8_t)id);

    /* 1. every id has a row: NULL here means the table is short, and the frame
     * would be drawn by no page at all. */
    CHECK(p != 0, "id %d (%s) has no row: the table is incomplete", id,
          expected[id] != 0 ? expected[id] : "?");
    if (p == 0)
      continue;

    /* The row is the id's own: this is what the designated initialisers assert
     * and what the enum's value means. */
    CHECK(p->name != 0, "id %d has a row with no name line", id);
    if (p->name != 0 && expected[id] != 0)
      CHECK(strcmp(p->name, expected[id]) == 0,
            "id %d is %s but its row's name line is %s", id, expected[id],
            p->name);

    /* 2. the readback is REQUIRED on every row: `lk_screen_cursor` falls back to
     * the legacy field only for an id with no row, and a row that omitted this
     * would make every screen's cursor silently the same answer. */
    CHECK(p->cursor != 0,
          "id %d (%s) names no cursor readback; every row requires one", id,
          p->name != 0 ? p->name : "?");

    /* 3. a row with no `draw` is a blank screen: the build cannot see it (see
     * table.h's header for the measured reason), so the gate does. */
    CHECK(row_names_draw(p),
          "id %d (%s) names no `draw` hook: `draw` is the row's only frame "
          "slot, so this row would draw a blank screen",
          id, p->name != 0 ? p->name : "?");

    /* `ind` is a slot the layout owns: it is NULL on every row today. */
    CHECK(p->ind == 0,
          "id %d (%s) names an `ind` hook; the status band is the layout's "
          "and there is no per-screen indicator pass",
          id, p->name != 0 ? p->name : "?");
  }

  /* 4. an id the enum does not have is not a row — the same NULL the switch
   * chain's default branch was, and every frame depends on nothing extra being
   * drawn for it. */
  CHECK(lk_page((uint8_t)LK_SCREEN_COUNT) == 0,
        "id LK_SCREEN_COUNT (%d) answered a row: the accessor must answer NULL "
        "past the table",
        (int)LK_SCREEN_COUNT);
  CHECK(lk_page(255u) == 0, "id 255 answered a row: the accessor must answer "
                            "NULL past the table");

  if (failures != 0) {
    printf("screen-table: %d failure(s)\n", failures);
    return 1;
  }
  printf("screen-table: %d row(s), one per LK_SCREEN_* id, each naming the one "
         "`draw` hook that paints it and answering its own cursor\n",
         (int)LK_SCREEN_COUNT);
  return 0;
}
