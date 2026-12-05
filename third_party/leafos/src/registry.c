/* registry.c — arena-only defaults for the closed set (LEAFOS §2.1).
 *
 * Six data-driven screens (home / browse / playing / playlist / history /
 * settings — the generated screen table 1:1), four layer
 * kinds, the token set, one preset row, motion / look trims, and a demo
 * crate of identity handles (no URLs, no host paths — the port resolves
 * art_id to bytes). Fixed capacities; the tick never grows anything. */
#include "leafos_core.h"

#include "leafos_nav.h"

static void copy_name(char *dst, const char *src) {
  int i = 0;
  while (i < LK_SCREEN_NAME - 1 && src[i] != '\0') {
    dst[i] = src[i];
    i++;
  }
  while (i < LK_SCREEN_NAME) {
    dst[i] = '\0';
    i++;
  }
}

/* Alpha picks baked at init (host rates folded once, LEAFOS §2.2):
 * motion follows fast (0.35 of the gap per tick), volume slow (0.12). */
#define ALPHA_MOTION 22938u /* 0.35 * 65536 */
#define ALPHA_SLOW 7864u    /* 0.12 * 65536 */

void lk_registry_init(lk_registry *r) {
  int i, j;
  if (r == 0)
    return;

  for (i = 0; i < LK_MAX_SCREENS; i++) {
    r->screens[i].id = (uint8_t)i;
    r->screens[i].layer0 = 0;
    r->screens[i].n_layers = 0;
    r->screens[i].tr = (uint8_t)LK_TR_VISIBLE;
    for (j = 0; j < LK_SCREEN_NAME; j++)
      r->screens[i].name[j] = '\0';
  }
  r->screens[0].layer0 = 0;
  r->screens[0].n_layers = 4;
  r->screens[0].tr = (uint8_t)LK_TR_FADE;
  copy_name(r->screens[0].name, "home");
  r->screens[1].layer0 = 0;
  r->screens[1].n_layers = 4;
  r->screens[1].tr = (uint8_t)LK_TR_RISE;
  copy_name(r->screens[1].name, "browse");
  r->screens[2].layer0 = 0;
  r->screens[2].n_layers = 4;
  r->screens[2].tr = (uint8_t)LK_TR_ZOOM;
  /* Screen 2 is PLAYING (renamed from NOW PLAY 2026-11-06: the transport
   * screen is a verb, not a time). The value is unchanged; the alias keeps
   * out-of-tree readers compiling. */
  copy_name(r->screens[2].name, "playing");
  r->screens[3].layer0 = 0;
  r->screens[3].n_layers = 4;
  r->screens[3].tr = (uint8_t)LK_TR_VISIBLE;
  copy_name(r->screens[3].name, "playlist");
  r->screens[4].layer0 = 0;
  r->screens[4].n_layers = 4;
  r->screens[4].tr = (uint8_t)LK_TR_VISIBLE;
  copy_name(r->screens[4].name, "history");
  r->screens[5].layer0 = 0;
  r->screens[5].n_layers = 4;
  r->screens[5].tr = (uint8_t)LK_TR_VISIBLE;
  copy_name(r->screens[5].name, "settings");
  r->n_screens = (uint8_t)LK_NAV_PAGE_COUNT;

  /* The four draw layers exist on every screen (data, not code). */
  r->layers[0].kind = (uint8_t)LK_LAYER_GFX;
  r->layers[0].visible = 1;
  r->layers[0].screen = 0xFF;
  r->layers[0].ch = 0xFF;
  r->layers[0].z = 0;
  r->layers[1].kind = (uint8_t)LK_LAYER_TEXT;
  r->layers[1].visible = 1;
  r->layers[1].screen = 0xFF;
  r->layers[1].ch = 0xFF;
  r->layers[1].z = 1;
  r->layers[2].kind = (uint8_t)LK_LAYER_MENU;
  r->layers[2].visible = 1;
  r->layers[2].screen = 0xFF;
  r->layers[2].ch = 0xFF;
  r->layers[2].z = 2;
  r->layers[3].kind = (uint8_t)LK_LAYER_IND;
  r->layers[3].visible = 1;
  r->layers[3].screen = 0xFF;
  r->layers[3].ch = 0xFF;
  r->layers[3].z = 3;
  r->n_layers = 4;

  r->channels[0].v = 0;
  r->channels[0].target = 0;
  r->channels[0].alpha_q16 = ALPHA_MOTION;
  r->channels[1].v = 128 << 16;
  r->channels[1].target = 128 << 16;
  r->channels[1].alpha_q16 = ALPHA_SLOW;
  for (i = 2; i < LK_MAX_CHANNELS; i++) {
    r->channels[i].v = 0;
    r->channels[i].target = 0;
    r->channels[i].alpha_q16 = ALPHA_SLOW;
  }
  r->n_channels = 2;

  for (i = 0; i < LK_MAX_TRANSFORMS; i++) {
    r->transforms[i].x = 0;
    r->transforms[i].y = 0;
    r->transforms[i].w = 0;
    r->transforms[i].h = 0;
    r->transforms[i].rot = 0;
  }
  /* Slot 0: the disc home position (centre 120,112, radius row). */
  r->transforms[0].x = (lk_q16)(120 * LK_Q16_ONE);
  r->transforms[0].y = (lk_q16)(112 * LK_Q16_ONE);
  r->transforms[0].w = 62;
  r->transforms[0].h = 62;
  r->n_transforms = 1;

  /* The three SYSTEM COLOURS (leafos_core.h LK_TOKEN_*), defaults only: the
   * host Look owns the values (fg = text, bg = base, ac = selection) and this
   * row is the one palette. Palette discipline 2026-10-09: pure black / white
   * / blue only. */
  r->tokens.fg_r = 255;
  r->tokens.fg_g = 255;
  r->tokens.fg_b = 255;
  r->tokens.fg_a = 255;
  r->tokens.bg_r = 0;
  r->tokens.bg_g = 0;
  r->tokens.bg_b = 0;
  r->tokens.bg_a = 255;
  r->tokens.ac_r = 80;
  r->tokens.ac_g = 140;
  r->tokens.ac_b = 255;
  r->tokens.ac_a = 255;
  r->tokens.dither = 1;
  r->tokens._pad[0] = 0;
  r->tokens._pad[1] = 0;
  r->tokens._pad[2] = 0;

  copy_name(r->presets[0].name, "default");
  r->presets[0].token_alt = 0;
  r->presets[0].motion_trim = 0;
  r->presets[0].look_trim = 0;
  r->presets[0]._pad = 0;
  r->n_presets = 1;

  r->motion.pos_steps = 0;
  r->motion.smooth_q16 = 0;
  r->motion.detent_rem = 0;
  r->motion.alpha_q16 = ALPHA_MOTION;

  r->look.bright = 128;
  r->look.contrast = 128;
  r->look.invert = 0;
  r->look._pad = 0;

  /* Demo crate: identity handles only (LEAFOS §2.1). */
  r->crate.count = 8;
  r->crate.selected = 0;
  r->crate._pad[0] = 0;
  r->crate._pad[1] = 0;
  for (i = 0; i < LK_CRATE_MAX; i++) {
    for (j = 0; j < LK_ARTID_LEN; j++)
      r->crate.ids[i][j] = '\0';
  }
  for (i = 0; i < 8; i++) {
    r->crate.ids[i][0] = 'A';
    r->crate.ids[i][1] = 'R';
    r->crate.ids[i][2] = 'T';
    r->crate.ids[i][3] = (char)('0' + (i / 100) % 10);
    r->crate.ids[i][4] = (char)('0' + (i / 10) % 10);
    r->crate.ids[i][5] = (char)('0' + i % 10);
    r->crate.ids[i][6] = '\0';
  }
}

/* Design-token setters (S3 host-UI plumbing for the /kin rebuild).
 *
 * State-only writes into the registry token row: channels arrive R, G,
 * B, A order, each clamped to 0..255; alpha is stored verbatim (it is
 * pre-quantised — the panel path has no RGBA blends, LEAFOS.md §8 F3);
 * dither normalises nonzero to 1 (storage only: no render path reads the
 * value — the art blits hardcode dither 1 and the frame writer hardcodes
 * 0 — so setting it changes no frame). NULL core no-ops. These never touch
 * the tick path or any scene's frame bytes (the parity gate renders
 * from init defaults, which are unchanged). Integer-only, no heap.
 * (Prototypes live on the wasm bridge, the sole caller — leafos_core.h
 * is frozen for this slice.) */
static uint8_t lk_tokens_clamp_ch(int32_t v) {
  if (v < 0)
    return 0;
  if (v > 255)
    return 255;
  return (uint8_t)v;
}

void lk_tokens_fg_set(lk_core *c, int32_t r, int32_t g, int32_t b,
                      int32_t a) {
  if (c == 0)
    return;
  c->reg.tokens.fg_r = lk_tokens_clamp_ch(r);
  c->reg.tokens.fg_g = lk_tokens_clamp_ch(g);
  c->reg.tokens.fg_b = lk_tokens_clamp_ch(b);
  c->reg.tokens.fg_a = lk_tokens_clamp_ch(a);
}

void lk_tokens_bg_set(lk_core *c, int32_t r, int32_t g, int32_t b,
                      int32_t a) {
  if (c == 0)
    return;
  c->reg.tokens.bg_r = lk_tokens_clamp_ch(r);
  c->reg.tokens.bg_g = lk_tokens_clamp_ch(g);
  c->reg.tokens.bg_b = lk_tokens_clamp_ch(b);
  c->reg.tokens.bg_a = lk_tokens_clamp_ch(a);
}

void lk_tokens_ac_set(lk_core *c, int32_t r, int32_t g, int32_t b,
                      int32_t a) {
  if (c == 0)
    return;
  c->reg.tokens.ac_r = lk_tokens_clamp_ch(r);
  c->reg.tokens.ac_g = lk_tokens_clamp_ch(g);
  c->reg.tokens.ac_b = lk_tokens_clamp_ch(b);
  c->reg.tokens.ac_a = lk_tokens_clamp_ch(a);
}

void lk_tokens_dither_set(lk_core *c, int32_t on) {
  if (c == 0)
    return;
  c->reg.tokens.dither = on != 0 ? (uint8_t)1 : (uint8_t)0;
}

/* Design-token readers: the other half of the setters above (contracts in
 * leafos_core.h). One packed uint32 per row so C, wasm and JS read the same
 * expression — `r << 24 | g << 16 | b << 8 | a` — instead of three channels
 * and an alpha in whatever order each language happens to pick.
 *
 * 0 is the "unknown slot" answer (and the no-core answer). It can also be a
 * REAL row only when all four channels are 0 — fully transparent black, which
 * this panel path cannot paint (alpha is pre-quantised and there are no
 * blends, LEAFOS.md §8 F3), so the two cases are not confusable in practice:
 * a caller that asked for 0/1/2 knows its slot, and a host that wrote 0,0,0,0
 * deliberately gets what it wrote. Pure reads: integer-only, no heap, no
 * render, no tick. */
uint32_t lk_tokens_get(const lk_core *c, int32_t slot) {
  const lk_tokens *t;
  if (c == 0)
    return 0;
  t = &c->reg.tokens;
  switch (slot) {
  case LK_TOKEN_TEXT:
    return ((uint32_t)t->fg_r << 24) | ((uint32_t)t->fg_g << 16) |
           ((uint32_t)t->fg_b << 8) | (uint32_t)t->fg_a;
  case LK_TOKEN_BASE:
    return ((uint32_t)t->bg_r << 24) | ((uint32_t)t->bg_g << 16) |
           ((uint32_t)t->bg_b << 8) | (uint32_t)t->bg_a;
  case LK_TOKEN_SELECTION:
    return ((uint32_t)t->ac_r << 24) | ((uint32_t)t->ac_g << 16) |
           ((uint32_t)t->ac_b << 8) | (uint32_t)t->ac_a;
  default:
    return 0;
  }
}

int32_t lk_tokens_dither_get(const lk_core *c) {
  if (c == 0)
    return 0;
  return c->reg.tokens.dither != 0 ? 1 : 0;
}

/* Layer visibility (contracts in leafos_core.h). The layer table is data
 * (registry rows), so the verb lives here next to the defaults that fill it,
 * not in the renderer that consults it — the four layer bodies keep their
 * single `visible == 0` early-out and know nothing about who writes it. */
void lk_layer_visible_set(lk_core *c, int32_t slot, int32_t on) {
  if (c == 0)
    return;
  if (slot < 0 || slot >= (int32_t)c->reg.n_layers)
    return; /* unknown slot: no-op, never a table growth */
  c->reg.layers[slot].visible = on != 0 ? (int8_t)1 : (int8_t)0;
}

int32_t lk_layer_visible_get(const lk_core *c, int32_t slot) {
  if (c == 0)
    return -1;
  if (slot < 0 || slot >= (int32_t)c->reg.n_layers)
    return -1;
  return c->reg.layers[slot].visible != 0 ? 1 : 0;
}
