/* test_hsb.c — HSB colour and the hue-aware lerp (leafos_hsb.h).
 *
 * PROPERTIES, not this implementation's output: every check is a claim a caller
 * is allowed to rely on. The measured numbers (the round-trip worst error, the
 * lerped hue, the two midpoints) are printed as well as asserted, so the bound
 * in each assertion can be read against the run.
 *
 * What this proves, in the order that matters:
 *   1. the six-sector wheel is right at the six primaries/secondaries, byte
 *      exact, and hue 65536 is the same colour as 0
 *   2. saturation 0 is grey (r == g == b) for EVERY hue; brightness 0 is black
 *      for every hue and saturation
 *   3. rgba -> hsb -> rgba is within 1 per channel over a grid sweep AND over a
 *      deterministic pseudo-random sweep
 *   4. THE HUE LERP TRAVELS THE SHORT WAY: red -> a hue just below the turn
 *      lands near the turn (~64765), not at the linear midpoint (32000)
 *   5. the payoff: a red -> cyan midpoint is still a full-value hue in HSB and
 *      flat grey in RGB — the muddy fade this function exists to remove
 *   6. endpoints are exact and an out-of-range weight clamps
 *
 * THE HUE OF A PRIMARY. Hue is Q16 TURNS, so green is one third of the turn
 * (21845) and blue is two thirds (43691); the secondaries sit halfway between
 * (yellow 10923, cyan 32768, magenta 54613). Green is NOT 10923 — that is 60
 * degrees, the yellow between red and green — because the projection is the
 * standard SIX-sector one, where each sector spans one sixth of a turn.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "leafos_hsb.h"

static int failures = 0;

#define CHECK(cond, ...)                                                                           \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      failures++;                                                                                  \
      printf("CHECK FAILED: ");                                                                    \
      printf(__VA_ARGS__);                                                                         \
      printf("\n");                                                                                \
    }                                                                                              \
  } while (0)

#define Q 65536

/* Circular distance between two hues, in [0, 32768]. A hue comparison that did
 * not wrap would call 65530 and 6 "far apart" when they are 12 units apart. */
static int32_t hue_gap(int32_t a, int32_t b) {
  int32_t d = (int32_t)(((uint32_t)a - (uint32_t)b) & (uint32_t)(LK_TURN - 1));
  if (d > LK_TURN / 2)
    d -= LK_TURN;
  return d < 0 ? -d : d;
}

static int same_rgba(lk_rgba a, lk_rgba b) {
  return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

/* The largest per-channel difference between two colours (alpha excluded: the
 * goldens here are about colour, and alpha is proved separately). */
static int channel_error(lk_rgba a, lk_rgba b) {
  int e = 0;
  int d;
  d = (int)a.r - (int)b.r;
  if (d < 0)
    d = -d;
  if (d > e)
    e = d;
  d = (int)a.g - (int)b.g;
  if (d < 0)
    d = -d;
  if (d > e)
    e = d;
  d = (int)a.b - (int)b.b;
  if (d < 0)
    d = -d;
  if (d > e)
    e = d;
  return e;
}

/* rgba -> hsb -> rgba: the round trip whose error must stay inside one unit. */
static lk_rgba round_trip(lk_rgba c) {
  int32_t h;
  int32_t s;
  int32_t v;
  lk_rgba_to_hsb(c, &h, &s, &v);
  return lk_hsb_to_rgba(h, s, v, c.a);
}

/* ctest runs from build/, a direct host run from the source root. The table
 * is shared with the AS golden test, so both runners must find the same file. */
static FILE *open_corner_csv(char *path, size_t cap, const char *argv0) {
  FILE *f = fopen("tests/fixtures/p5-colour-corners.csv", "r");
  if (f != NULL) {
    snprintf(path, cap, "tests/fixtures/p5-colour-corners.csv");
    return f;
  }
  f = fopen("../tests/fixtures/p5-colour-corners.csv", "r");
  if (f != NULL) {
    snprintf(path, cap, "../tests/fixtures/p5-colour-corners.csv");
    return f;
  }
  if (argv0 == NULL) return NULL;
  {
    const char *p = argv0;
    const char *last = NULL;
    while (*p != '\0') {
      if (*p == '/') last = p;
      p++;
    }
    if (last != NULL && (size_t)(last - argv0) + 48 < cap) {
      int n = snprintf(path, cap, "%.*s/../tests/fixtures/p5-colour-corners.csv",
                       (int)(last - argv0), argv0);
      if (n > 0 && (size_t)n < cap) return fopen(path, "r");
    }
  }
  return NULL;
}

/* The byte-facing C authorities against the table the AS stream emits. A
 * missing or malformed table is a failure here, never a skipped section. */
static void check_corner_csv(const char *argv0) {
  static const int hues[6] = {0, 43, 85, 128, 171, 213};
  char path[512];
  char header[32];
  char mode[8];
  FILE *f = open_corner_csv(path, sizeof(path), argv0);
  int rows = 0;
  int ok = 1;

  if (f == NULL) {
    CHECK(0, "cross-language p5 colour corners: cannot open tests/fixtures/p5-colour-corners.csv");
    return;
  }
  if (fscanf(f, "%31s", header) != 1 || strcmp(header, "mode,h,r,g,b,a") != 0) {
    ok = 0;
    printf("  p5 colour corners: bad header '%s'\n", header);
  }
  for (;;) {
    int h, r, g, b, a;
    int n = fscanf(f, " %7[^,],%d,%d,%d,%d,%d", mode, &h, &r, &g, &b, &a);
    if (n == EOF) break;
    if (n != 6) {
      ok = 0;
      printf("  p5 colour corners: row %d is malformed\n", rows + 1);
      break;
    }
    rows++;
    if (rows > 12) {
      ok = 0;
      printf("  p5 colour corners: more than twelve rows\n");
      break;
    }
    {
      const char *want_mode = rows <= 6 ? "HSB" : "HSL";
      lk_rgba want;
      lk_rgba got;
      if (strcmp(mode, want_mode) != 0 || h != hues[(rows - 1) % 6] || a != 255 ||
          r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) {
        ok = 0;
        printf("  p5 colour corners: row %d is %s/%d/(%d,%d,%d,%d)\n", rows, mode, h, r, g,
               b, a);
        continue;
      }
      want.r = (uint8_t)r; want.g = (uint8_t)g; want.b = (uint8_t)b; want.a = (uint8_t)a;
      got = strcmp(mode, "HSB") == 0
              ? lk_hsb_to_rgba_byte((uint8_t)h, 255, 255, (uint8_t)a)
              : lk_hsl_to_rgba_byte((uint8_t)h, 255, 128, (uint8_t)a);
      if (!same_rgba(got, want)) {
        ok = 0;
        printf("  p5 colour corners: %s h=%d -> (%d,%d,%d,%d), want (%d,%d,%d,%d)\n",
               mode, h, (int)got.r, (int)got.g, (int)got.b, (int)got.a,
               (int)want.r, (int)want.g, (int)want.b, (int)want.a);
      }
    }
  }
  fclose(f);
  CHECK(rows == 12 && ok, "cross-language p5 colour corners: %s must hold all twelve AS wheel rows",
        path);
  printf("p5 colour corners: %s -> twelve byte-facing C rows agree\n", path);
}

int main(int argc, char **argv) {
  int i;

  /* ---- 1. the wheel: six primaries/secondaries, byte exact --------------- */
  {
    static const struct {
      const char *name;
      int32_t hue;
      uint8_t r, g, b;
    } wheel[] = {
        {"red", 0, 255, 0, 0},      {"yellow", 10923, 255, 255, 0},
        {"green", 21845, 0, 255, 0}, {"cyan", 32768, 0, 255, 255},
        {"blue", 43691, 0, 0, 255},  {"magenta", 54613, 255, 0, 255},
    };
    const int n = (int)(sizeof(wheel) / sizeof(wheel[0]));
    int exact = 1;

    for (i = 0; i < n; i++) {
      lk_rgba got = lk_hsb_to_rgba(wheel[i].hue, Q, Q, 255);
      if (got.r != wheel[i].r || got.g != wheel[i].g || got.b != wheel[i].b) {
        exact = 0;
        printf("  %s (hue %d) -> (%d,%d,%d), want (%d,%d,%d)\n", wheel[i].name, (int)wheel[i].hue,
               (int)got.r, (int)got.g, (int)got.b, (int)wheel[i].r, (int)wheel[i].g,
               (int)wheel[i].b);
      }
    }
    CHECK(exact, "the six sectors must be byte-exact at red/yellow/green/cyan/blue/magenta");
    /* The axis is circular: a full turn IS 0, and it wraps in both directions. */
    CHECK(same_rgba(lk_hsb_to_rgba(Q, Q, Q, 255), lk_hsb_to_rgba(0, Q, Q, 255)),
          "hue 65536 (a full turn) must be the same colour as hue 0");
    CHECK(same_rgba(lk_hsb_to_rgba(-10923, Q, Q, 255), lk_hsb_to_rgba(54613, Q, Q, 255)),
          "a negative hue must wrap onto the circle (-10923 == 54613 == magenta)");
    CHECK(same_rgba(lk_hsb_to_rgba(54613 + Q, Q, Q, 255), lk_hsb_to_rgba(54613, Q, Q, 255)),
          "a hue one full turn too high must wrap to the same colour");
    printf("wheel: red 0, yellow 10923, green 21845, cyan 32768, blue 43691, magenta 54613"
           " (all byte-exact, hue wraps both ways)\n");
  }

  /* ---- 2. the degenerate axes -------------------------------------------- */
  {
    int grey_ok = 1;
    int black_ok = 1;
    int32_t h;
    const int32_t brights[] = {1, 2, 256, 32768, 65535, Q};
    const int nb = (int)(sizeof(brights) / sizeof(brights[0]));
    int k;
    lk_rgba alpha_check;

    /* Saturation 0: grey at EVERY hue and brightness. */
    for (h = 0; h < LK_TURN; h += 263) {
      for (k = 0; k < nb; k++) {
        lk_rgba c = lk_hsb_to_rgba(h, 0, brights[k], 255);
        if (c.r != c.g || c.g != c.b)
          grey_ok = 0;
      }
    }
    CHECK(grey_ok, "saturation 0 must give r == g == b at every hue and brightness");

    /* Brightness 0: black at EVERY hue and saturation. */
    for (h = 0; h < LK_TURN; h += 263) {
      int32_t s;
      for (s = 0; s <= Q; s += 4096) {
        lk_rgba c = lk_hsb_to_rgba(h, s, 0, 255);
        if (c.r != 0 || c.g != 0 || c.b != 0)
          black_ok = 0;
      }
    }
    CHECK(black_ok, "brightness 0 must give black at every hue and saturation");

    /* Alpha is passed through and never influences the colour. */
    alpha_check = lk_hsb_to_rgba(21845, Q, Q, 77);
    CHECK(alpha_check.a == 77, "alpha must be written through verbatim (got %d)",
          (int)alpha_check.a);
    CHECK(alpha_check.r == 0 && alpha_check.g == 255 && alpha_check.b == 0,
          "alpha must not disturb the colour (got %d,%d,%d)", (int)alpha_check.r,
          (int)alpha_check.g, (int)alpha_check.b);

    /* The inverse's stated answers for the two degenerate colours. */
    {
      int32_t gh;
      int32_t gs;
      int32_t gv;
      int32_t bh;
      int32_t bs;
      int32_t bv;
      const lk_rgba grey = {128, 128, 128, 255};
      const lk_rgba black = {0, 0, 0, 255};
      lk_rgba_to_hsb(grey, &gh, &gs, &gv);
      lk_rgba_to_hsb(black, &bh, &bs, &bv);
      CHECK(gh == 0, "grey must report hue 0, got %d", (int)gh);
      CHECK(gs == 0, "grey must report saturation 0, got %d", (int)gs);
      CHECK(gv == 32897, "grey 128 must report brightness round(128*65536/255) = 32897, got %d",
            (int)gv);
      CHECK(bh == 0 && bs == 0 && bv == 0, "black must report 0/0/0, got %d/%d/%d", (int)bh,
            (int)bs, (int)bv);
    }
    printf("degenerate: sat 0 -> grey at every hue, bright 0 -> black, alpha passed through\n");
  }

  /* ---- 3. the round trip, over a grid and over a pseudo-random sweep ------ */
  {
    int worst = 0;
    lk_rgba worst_c = {0, 0, 0, 0};
    int r;
    int g;
    int b;
    int e;

    for (r = 0; r <= 255; r += 15) {
      for (g = 0; g <= 255; g += 15) {
        for (b = 0; b <= 255; b += 15) {
          lk_rgba c;
          c.r = (uint8_t)r;
          c.g = (uint8_t)g;
          c.b = (uint8_t)b;
          c.a = 255;
          e = channel_error(c, round_trip(c));
          if (e > worst) {
            worst = e;
            worst_c = c;
          }
        }
      }
    }
    CHECK(worst <= 1, "grid round trip must be within 1 per channel; worst %d at (%d,%d,%d)",
          worst, (int)worst_c.r, (int)worst_c.g, (int)worst_c.b);

    /* A deterministic pseudo-random sweep, so the grid's arithmetic spacing does
     * not hide a whole class of colours. The hash is a pure function of
     * (seed, index), so this is the same 4096 colours on every run. */
    for (i = 0; i < 4096; i++) {
      lk_rgba c;
      c.r = (uint8_t)(lk_noise_q16(11u, i * 3 + 0) / 257);
      c.g = (uint8_t)(lk_noise_q16(23u, i * 3 + 1) / 257);
      c.b = (uint8_t)(lk_noise_q16(37u, i * 3 + 2) / 257);
      c.a = 255;
      e = channel_error(c, round_trip(c));
      if (e > worst) {
        worst = e;
        worst_c = c;
      }
    }
    CHECK(worst <= 1,
          "any colour's round trip must be within 1 per channel; worst %d at (%d,%d,%d)", worst,
          (int)worst_c.r, (int)worst_c.g, (int)worst_c.b);
    printf("round trip: worst %d per channel over an 18^3 grid + 4096 hashed colours\n", worst);
  }

  /* ---- 4. THE HUE LERP GOES THE SHORT WAY -------------------------------- */
  {
    /* Red (hue 0) to a hue just below the turn: the two are 1536 units apart the
     * short way, and 64000 apart the long way. */
    const lk_rgba red = {255, 0, 0, 255};
    const lk_rgba near_turn = lk_hsb_to_rgba(64000, Q, Q, 255);
    const lk_rgba mid = lk_lerp_color_hsb(red, near_turn, Q / 2);
    int32_t ha;
    int32_t sa;
    int32_t va;
    int32_t hb;
    int32_t sb;
    int32_t vb;
    int32_t hm;
    int32_t sm;
    int32_t vm;
    int32_t naive_hue;
    lk_rgba naive;

    lk_rgba_to_hsb(red, &ha, &sa, &va);
    lk_rgba_to_hsb(near_turn, &hb, &sb, &vb);
    lk_rgba_to_hsb(mid, &hm, &sm, &vm);

    CHECK(ha == 0, "red must report hue 0, got %d", (int)ha);
    CHECK(hue_gap(hb, 64000) <= 128, "the far end's hue must round-trip to 64000, got %d",
          (int)hb);

    /* THE ASSERTION THIS FUNCTION EXISTS FOR: the midpoint landed NEAR THE TURN,
     * not at 32000, the midpoint of a naive linear hue lerp. */
    CHECK(hue_gap(hm, 64000) < 2048,
          "the short-way midpoint must land within 2048 of 64000 (near the turn); got %d", (int)hm);
    CHECK(hm > 32768 || hm < 1024,
          "the short-way midpoint must be near the turn, not at 32000; got %d", (int)hm);
    CHECK(hue_gap(hm, 32000) > 20000,
          "the midpoint must NOT be the linear hue midpoint 32000; got %d (only %d away)", (int)hm,
          (int)hue_gap(hm, 32000));

    /* Spelled as the difference that matters: the naive answer is a teal, the
     * correct one is still red. Recomputed here from the same inverse the lerp
     * uses, so the comparison is one function against another, not against a
     * number copied from src/hsb.c. */
    naive_hue = lk_lerp_q16(ha, hb, Q / 2);
    naive = lk_hsb_to_rgba(naive_hue, lk_lerp_q16(sa, sb, Q / 2), lk_lerp_q16(va, vb, Q / 2), 255);
    CHECK(hue_gap(naive_hue, 32000) <= 128, "the naive hue midpoint is ~32000, got %d",
          (int)naive_hue);
    CHECK(mid.r > 200 && mid.g < 60,
          "the HSB midpoint must still be RED (got %d,%d,%d); the linear one is (%d,%d,%d)",
          (int)mid.r, (int)mid.g, (int)mid.b, (int)naive.r, (int)naive.g, (int)naive.b);
    CHECK(channel_error(mid, naive) > 100,
          "the HSB midpoint must differ sharply from the linear one (%d,%d,%d vs %d,%d,%d)",
          (int)mid.r, (int)mid.g, (int)mid.b, (int)naive.r, (int)naive.g, (int)naive.b);

    /* Symmetry: the same pair the other way round must travel the same arc. */
    {
      const lk_rgba back = lk_lerp_color_hsb(near_turn, red, Q / 2);
      int32_t hback;
      int32_t sback;
      int32_t vback;
      lk_rgba_to_hsb(back, &hback, &sback, &vback);
      CHECK(hue_gap(hback, hm) <= 64,
            "a -> b and b -> a must meet at the same hue the short way (%d vs %d)", (int)hm,
            (int)hback);
      CHECK(hue_gap(hback, 32000) > 20000,
            "the reverse midpoint must not be the linear one either (got %d)", (int)hback);
    }
    printf("hue lerp: red(0) -> 64000 at t=0.5 gives hue %d (linear would give %d); colour "
           "(%d,%d,%d) vs (%d,%d,%d)\n",
           (int)hm, (int)naive_hue, (int)mid.r, (int)mid.g, (int)mid.b, (int)naive.r,
           (int)naive.g, (int)naive.b);
  }

  /* ---- 5. the payoff: the muddy-grey fade -------------------------------- */
  {
    const lk_rgba red = {255, 0, 0, 255};
    const lk_rgba cyan = {0, 255, 255, 255};
    const lk_rgba rgb_mid = lk_lerp_color(red, cyan, Q / 2);
    const lk_rgba hsb_mid = lk_lerp_color_hsb(red, cyan, Q / 2);
    const lk_rgba grey = {128, 128, 128, 255};
    int hsb_max = hsb_mid.r > hsb_mid.g ? hsb_mid.r : hsb_mid.g;
    int hsb_min = hsb_mid.r < hsb_mid.g ? hsb_mid.r : hsb_mid.g;

    if (hsb_mid.b > hsb_max)
      hsb_max = hsb_mid.b;
    if (hsb_mid.b < hsb_min)
      hsb_min = hsb_mid.b;

    /* The component-wise fade of two complementary colours IS grey. Stated as an
     * assertion so the contrast with HSB is not folklore. */
    CHECK(channel_error(rgb_mid, grey) <= 1,
          "the RGB midpoint of red and cyan must be grey (got %d,%d,%d)", (int)rgb_mid.r,
          (int)rgb_mid.g, (int)rgb_mid.b);
    /* The hue fade is not: full value, full saturation, one channel at nothing. */
    CHECK(hsb_max >= 247, "the HSB midpoint of red and cyan must stay at full value (max %d)",
          hsb_max);
    CHECK(hsb_min <= 8, "the HSB midpoint of red and cyan must stay fully saturated (min %d)",
          hsb_min);
    CHECK(hsb_mid.g >= 247, "the HSB midpoint of red and cyan must be the half-turn hue, green at "
                            "full (got %d)",
          (int)hsb_mid.g);
    printf("red -> cyan at t=0.5: RGB (%d,%d,%d) flat grey, HSB (%d,%d,%d) still a full hue\n",
           (int)rgb_mid.r, (int)rgb_mid.g, (int)rgb_mid.b, (int)hsb_mid.r, (int)hsb_mid.g,
           (int)hsb_mid.b);
  }

  /* ---- 6. endpoints and the weight -------------------------------------- */
  {
    static const struct {
      lk_rgba a, b;
    } pairs[] = {
        {{255, 0, 0, 255}, {0, 0, 255, 128}},
        {{17, 200, 40, 0}, {250, 3, 90, 255}},
        {{0, 0, 0, 255}, {255, 255, 255, 255}},
        {{128, 128, 128, 64}, {129, 129, 129, 200}},
        {{255, 255, 0, 255}, {0, 128, 255, 255}},
    };
    const int n = (int)(sizeof(pairs) / sizeof(pairs[0]));
    int endpoints_ok = 1;
    int clamp_ok = 1;

    for (i = 0; i < n; i++) {
      if (!same_rgba(lk_lerp_color_hsb(pairs[i].a, pairs[i].b, 0), pairs[i].a))
        endpoints_ok = 0;
      if (!same_rgba(lk_lerp_color_hsb(pairs[i].a, pairs[i].b, Q), pairs[i].b))
        endpoints_ok = 0;
      /* Outside [0, 65536] clamps to the endpoints: nothing wraps. */
      if (!same_rgba(lk_lerp_color_hsb(pairs[i].a, pairs[i].b, -5000), pairs[i].a))
        clamp_ok = 0;
      if (!same_rgba(lk_lerp_color_hsb(pairs[i].a, pairs[i].b, 99999), pairs[i].b))
        clamp_ok = 0;
    }
    CHECK(endpoints_ok, "t=0 must return a EXACTLY and t=65536 must return b EXACTLY (r,g,b,a)");
    CHECK(clamp_ok, "a weight outside [0,65536] must clamp to the endpoints");

    /* A grey-to-grey fade has no hue to travel: it is a plain brightness mix and
     * every intermediate stays grey. */
    {
      const lk_rgba dark = {40, 40, 40, 255};
      const lk_rgba light = {200, 200, 200, 255};
      int grey_ok = 1;
      int32_t t;
      for (t = 0; t <= Q; t += 4096) {
        lk_rgba m = lk_lerp_color_hsb(dark, light, t);
        if (m.r != m.g || m.g != m.b)
          grey_ok = 0;
      }
      CHECK(grey_ok, "grey -> grey must stay grey at every weight");
    }
    /* A fade to the SAME colour is that colour at any weight (within the round
     * trip's one unit, which is the byte grid's own resolution). */
    {
      const lk_rgba c = {31, 170, 90, 255};
      int32_t t;
      int stable = 1;
      for (t = 0; t <= Q; t += 4096)
        if (channel_error(lk_lerp_color_hsb(c, c, t), c) > 1)
          stable = 0;
      CHECK(stable, "a fade of a colour to itself must stay within 1 per channel at every weight");
    }
    printf("endpoints: exact on r,g,b,a at both ends, weight clamps, grey stays grey, c -> c "
           "stable\n");
  }

  /* ---- 7. the byte-facing doors (p5 / AS colour input domain) ----------- */
  {
    /* Hue is 256 steps per turn, so 43/85/128/171/213 name the six corners
     * approximately; the exact Q16 wheel is pinned in section 1 above. */
    static const struct {
      const char *name;
      uint8_t h;
      uint8_t r, g, b;
    } wheel[] = {
        {"red", 0, 255, 0, 0},       {"yellow", 43, 253, 255, 0},
        {"green", 85, 2, 255, 0},    {"cyan", 128, 0, 255, 255},
        {"blue", 171, 2, 0, 255},    {"magenta", 213, 253, 0, 255},
    };
    int exact = 1;
    int grey_hsl = 1;
    int32_t h;
    int k;

    for (k = 0; k < (int)(sizeof(wheel) / sizeof(wheel[0])); k++) {
      lk_rgba got = lk_hsb_to_rgba_byte(wheel[k].h, 255, 255, 255);
      if (got.r != wheel[k].r || got.g != wheel[k].g || got.b != wheel[k].b) {
        exact = 0;
        printf("  HSB byte hue %d -> %d,%d,%d, want %d,%d,%d\n",
               (int)wheel[k].h, (int)got.r, (int)got.g, (int)got.b,
               (int)wheel[k].r, (int)wheel[k].g, (int)wheel[k].b);
      }
    }
    CHECK(exact, "the byte-facing HSB wheel must land on the six byte corners");
    CHECK(same_rgba(lk_hsb_to_rgba_byte(0, 0, 128, 77),
                    ((lk_rgba){128, 128, 128, 77})),
          "byte HSB sat 0 must be grey with the alpha copied");
    CHECK(same_rgba(lk_hsb_to_rgba_byte(171, 255, 0, 255),
                    ((lk_rgba){0, 0, 0, 255})),
          "byte HSB brightness 0 must be black");

    /* HSL: full saturation at lightness 128 is a full-chroma colour, lightness
     * 0/255 are black/white, and saturation 0 is grey at every hue. */
    CHECK(same_rgba(lk_hsl_to_rgba_byte(0, 255, 128, 255),
                    ((lk_rgba){255, 1, 1, 255})),
          "HSL 0/255/128 must be red (byte 128 is just above half)");
    CHECK(same_rgba(lk_hsl_to_rgba_byte(43, 255, 128, 255),
                    ((lk_rgba){253, 255, 1, 255})),
          "HSL byte hue 43 must be yellow (253,255,1)");
    CHECK(same_rgba(lk_hsl_to_rgba_byte(85, 255, 128, 255),
                    ((lk_rgba){3, 255, 1, 255})),
          "HSL byte hue 85 must be green (3,255,1)");
    CHECK(same_rgba(lk_hsl_to_rgba_byte(128, 255, 128, 255),
                    ((lk_rgba){1, 255, 255, 255})),
          "HSL byte hue 128 must be cyan (1,255,255)");
    CHECK(same_rgba(lk_hsl_to_rgba_byte(171, 255, 128, 255),
                    ((lk_rgba){3, 1, 255, 255})),
          "HSL byte hue 171 must be blue (3,1,255)");
    CHECK(same_rgba(lk_hsl_to_rgba_byte(0, 255, 64, 255),
                    ((lk_rgba){128, 0, 0, 255})),
          "HSL lightness 64 halves the full red channel");
    CHECK(same_rgba(lk_hsl_to_rgba_byte(0, 0, 128, 91),
                    ((lk_rgba){128, 128, 128, 91})),
          "HSL saturation 0 must be grey with the alpha copied");
    for (h = 0; h < 256; h += 17) {
      lk_rgba dark = lk_hsl_to_rgba_byte((uint8_t)h, 255, 0, 255);
      lk_rgba light = lk_hsl_to_rgba_byte((uint8_t)h, 255, 255, 255);
      lk_rgba grey = lk_hsl_to_rgba_byte((uint8_t)h, 0, 128, 255);
      if (!same_rgba(dark, ((lk_rgba){0, 0, 0, 255})) ||
          !same_rgba(light, ((lk_rgba){255, 255, 255, 255})) ||
          grey.r != grey.g || grey.g != grey.b)
        grey_hsl = 0;
    }
    CHECK(grey_hsl, "HSL l=0/l=255 are black/white and s=0 is grey at every hue");
    CHECK(same_rgba(lk_hsl_to_rgba(10923, Q, Q / 2, 255),
                    ((lk_rgba){255, 255, 0, 255})),
          "the Q16 HSL authority must be byte-exact at yellow");
    printf("byte doors: HSB and HSL both pinned on the six byte wheel corners\n");
  }

  /* ---- 8. the shared AS/C colour-corner table ------------------------- */
  check_corner_csv(argc > 0 ? argv[0] : NULL);

  if (failures == 0) {
    printf("hsb gate: OK — 8 property groups\n");
    return 0;
  }
  printf("hsb gate: %d failure(s)\n", failures);
  return 1;
}
