/* leafos_settings.h — the typed settings registry (LEAFOS §4: one noun, one
 * authority). A key is an int32 so a door never has to trust a guest enum:
 * the table in src/settings.c is the ONLY definition of a key's type, default
 * and bounds, and every write goes through lk_setting_set. Adding a setting
 * is one table row plus one byte slot in lk_core; no new door is needed. */
#ifndef LEAFOS_SETTINGS_H
#define LEAFOS_SETTINGS_H

#include <stdint.h>

struct lk_core;

/* The one key today. 0..100 in registry units; fade_ms = value * 100
 * (0 = off, 100 = 10 s). The byte is persisted at LK01 payload offset 38. */
typedef enum {
  LK_SETTING_CROSSFADE = 0,
  LK_SETTING_COUNT
} lk_setting_key;

typedef enum {
  LK_SETTING_TYPE_U8 = 0,
  LK_SETTING_TYPE_COUNT
} lk_setting_type;

typedef enum {
  LK_SETTING_OK = 0,
  LK_SETTING_PARAM = -1
} lk_setting_status;

#define LK_SETTING_CROSSFADE_DEFAULT 0
#define LK_SETTING_CROSSFADE_MIN 0
#define LK_SETTING_CROSSFADE_MAX 100
#define LK_SETTING_CROSSFADE_MS_PER_UNIT 100
#define LK_SETTING_CROSSFADE_MS_MAX 10000

/* The registry row, by value so a caller cannot edit a key's contract. */
typedef struct {
  uint8_t type;
  uint8_t reserved[3];
  int32_t def;
  int32_t min;
  int32_t max;
} lk_setting_spec_t;

/* Unknown keys answer 0. The clamp is the table's, reused by load. */
const lk_setting_spec_t *lk_setting_spec(int32_t key);
int32_t lk_setting_clamp(int32_t key, int32_t value);

/* Read and write a core's slot. Every refusal is LK_SETTING_PARAM and writes
 * nothing; an unbound bridge core refuses like an unknown key. */
int32_t lk_setting_get(const struct lk_core *c, int32_t key);
int32_t lk_setting_set(struct lk_core *c, int32_t key, int32_t value);

#endif /* LEAFOS_SETTINGS_H */
