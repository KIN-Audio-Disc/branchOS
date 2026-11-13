/* leafos_core_registry.h — the S2 closed-set registry (LEAFOS S2 / §2.1).
 *
 * Contract: every field below exists on the device, so the whole struct
 * may enter the lk_save blob. Host-only state (Discogs results, panel
 * chrome, art bytes) has no member here by construction. All storage is
 * arena-carved at lk_init: fixed capacities, no growth, no heap (D3).
 *
 * Integer only (D2): geometry and animation run Q16.16 (lk_q16); colour
 * is bytes. The registry never names pixels, the DOM, or HTTP.
 */
#ifndef LEAFOS_CORE_REGISTRY_H
#define LEAFOS_CORE_REGISTRY_H

#include <stddef.h>
#include <stdint.h>

#include "leafos_core_events.h"

/* Fixed capacities — the byte budget the device has (D3). */
#define LK_MAX_SCREENS 8
#define LK_MAX_LAYERS 16
#define LK_MAX_CHANNELS 16
#define LK_MAX_TRANSFORMS 16
#define LK_MAX_PRESETS 8
#define LK_CRATE_MAX 32
#define LK_ARTID_LEN 12
#define LK_SCREEN_NAME 16

/* Q16.16 fixed point: the only geometry / animation vocabulary (D2). */
typedef int32_t lk_q16;
#define LK_Q16_ONE ((lk_q16)65536)
#define LK_Q16_HALF ((lk_q16)32768)

/* One integer-decay channel: v chases target by lk_ease_step (LEAFOS §2.2).
 * alpha_q16 is fixed at init from the host rate; the tick never divides. */
typedef struct {
  int32_t v;
  int32_t target;
  uint32_t alpha_q16;
} lk_channel;

/* Draw-layer slot. kind is one of LK_LAYER_* (see leafos_core.h); visible
 * applies instantly with no transition (LEAFOS S2). ch indexes channels,
 * 0xFF when the layer runs unmodulated. */
typedef struct {
  uint8_t kind;
  int8_t visible;
  uint8_t screen;
  uint8_t ch;
  int32_t z;
} lk_layer;

/* A placed transform: x / y are Q16.16 pixels, w / h plain pixels,
 * rot is BAM16 (LK_TURN per full turn, matching the gfx arc unit). */
typedef struct {
  lk_q16 x, y;
  int32_t w, h;
  int32_t rot;
} lk_transform;

/* Design tokens: device-renderable values only (bytes + paint picks). */
typedef struct {
  uint8_t fg_r, fg_g, fg_b, fg_a;
  uint8_t bg_r, bg_g, bg_b, bg_a;
  uint8_t ac_r, ac_g, ac_b, ac_a;
  uint8_t dither;
  uint8_t _pad[3];
} lk_tokens;

/* A preset: a named token pick plus motion / look trims. */
typedef struct {
  char name[LK_SCREEN_NAME];
  uint8_t token_alt;
  uint8_t motion_trim;
  uint8_t look_trim;
  uint8_t _pad;
} lk_preset;

/* Motion state: pos_steps accumulates the host-unwrapped ROTATE deltas
 * verbatim; smooth_q16 eases toward pos_steps each tick; detent_rem keeps
 * the sub-detent remainder so slow turns never lose a step. */
typedef struct {
  int32_t pos_steps;
  lk_q16 smooth_q16;
  int32_t detent_rem;
  uint32_t alpha_q16;
} lk_motion;

/* Look state: integer display trims (brightness / contrast steps). */
typedef struct {
  uint8_t bright;
  uint8_t contrast;
  uint8_t invert;
  uint8_t _pad;
} lk_look;

/* Crate: count + selection + identity handles only (LEAFOS §2.1 — no
 * URLs, no host paths; the port resolves art_id to bytes). */
typedef struct {
  uint8_t count;
  uint8_t selected;
  uint8_t _pad[2];
  char ids[LK_CRATE_MAX][LK_ARTID_LEN];
} lk_crate;

/* Screen descriptor: a data row, never render code (LEAFOS S2 rule).
 * layer0 / n_layers index the layer table; tr is the LK_TR_* entry
 * transition for this screen. */
typedef struct {
  uint8_t id;
  uint8_t layer0;
  uint8_t n_layers;
  uint8_t tr;
  char name[LK_SCREEN_NAME];
} lk_screen_desc;

/* The closed set. Counts never exceed the LK_MAX_* capacities. */
typedef struct {
  lk_screen_desc screens[LK_MAX_SCREENS];
  uint8_t n_screens;
  uint8_t _p0[3];
  lk_layer layers[LK_MAX_LAYERS];
  uint8_t n_layers;
  uint8_t _p1[3];
  lk_channel channels[LK_MAX_CHANNELS];
  uint8_t n_channels;
  uint8_t _p2[3];
  lk_transform transforms[LK_MAX_TRANSFORMS];
  uint8_t n_transforms;
  uint8_t _p3[3];
  lk_tokens tokens;
  lk_preset presets[LK_MAX_PRESETS];
  uint8_t n_presets;
  uint8_t _p4[3];
  lk_motion motion;
  lk_look look;
  lk_crate crate;
} lk_registry;

/* Registry defaults (registry.c): 3 data-driven screens, 4 layer kinds,
 * the token set, one preset row, and a demo crate of identity handles. */
void lk_registry_init(lk_registry *r);

/* One integer-decay step (ease_q16.c, LEAFOS §2.2):
 *   v += ((target - v) * a) >> 16   (exact, deterministic). */
void lk_ease_step(int32_t *v, int32_t target, uint32_t alpha_q16);

/* Core-owned PRNG (prng.c, D4): xorshift32. The seed lives in the core
 * and is fixed at init; the core never calls the libc generator. */
uint32_t lk_prng_next(uint32_t *seed);

#endif /* LEAFOS_CORE_REGISTRY_H */
