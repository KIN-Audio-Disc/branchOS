/* settings.c — the typed registry's ONE writer (leafos_settings.h).
 *
 * The row is data, not code: a second key adds a row, a slot in lk_core and a
 * case in cslot()/put_u8() — never another door or another schema. The byte lives
 * in the core's padding (sizeof(lk_core) stays 4304), so two cores in one
 * process never share a setting (AGENTS.md §2). */
#include "leafos_settings.h"

#include "leafos_core.h"

static const lk_setting_spec_t lk_setting_rows[LK_SETTING_COUNT] = {
  /* type, reserved, default, min, max */
  { LK_SETTING_TYPE_U8, { 0u, 0u, 0u }, 0, 0, 100 }
};

_Static_assert(sizeof(lk_setting_rows) / sizeof(lk_setting_rows[0]) ==
                   (size_t)LK_SETTING_COUNT,
               "settings: every key needs exactly one typed row");

/* Named stores, not a generic pointer write: the single-writer map can see
 * every field this registry owns. */
static void put_u8(struct lk_core *c, int32_t key, uint8_t value) {
  if (key == (int32_t)LK_SETTING_CROSSFADE)
    c->setting_crossfade = value;
}

static const uint8_t *cslot(const struct lk_core *c, int32_t key) {
  if (c == 0 || key < 0 || key >= (int32_t)LK_SETTING_COUNT)
    return 0;
  if (key == (int32_t)LK_SETTING_CROSSFADE)
    return &c->setting_crossfade;
  return 0;
}

const lk_setting_spec_t *lk_setting_spec(int32_t key) {
  if (key < 0 || key >= (int32_t)LK_SETTING_COUNT)
    return 0;
  return &lk_setting_rows[key];
}

int32_t lk_setting_clamp(int32_t key, int32_t value) {
  const lk_setting_spec_t *spec = lk_setting_spec(key);
  if (spec == 0)
    return (int32_t)LK_SETTING_PARAM;
  if (value < spec->min)
    return spec->min;
  if (value > spec->max)
    return spec->max;
  return value;
}

int32_t lk_setting_get(const struct lk_core *c, int32_t key) {
  const uint8_t *p = cslot(c, key);
  if (p == 0 || lk_setting_spec(key) == 0)
    return (int32_t)LK_SETTING_PARAM;
  return (int32_t)*p;
}

int32_t lk_setting_set(struct lk_core *c, int32_t key, int32_t value) {
  const lk_setting_spec_t *spec = lk_setting_spec(key);
  int32_t clamped;
  if (c == 0 || spec == 0 || spec->type != LK_SETTING_TYPE_U8)
    return (int32_t)LK_SETTING_PARAM;
  clamped = lk_setting_clamp(key, value);
  if (clamped < 0)
    return (int32_t)LK_SETTING_PARAM;
  put_u8(c, key, (uint8_t)clamped);
  return (int32_t)LK_SETTING_OK;
}
