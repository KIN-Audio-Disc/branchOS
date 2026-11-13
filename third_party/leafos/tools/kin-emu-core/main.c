/* main.c — kin-emu-core, the leafos-core frame dumper (native).
 * Renders one committed core scene and prints it as ANSI half-blocks
 * or writes a 24-bit PPM (ch*85 per channel) so a human can look at the
 * OS output. Host tool only: libc is fine here. The renderer's own tooling
 * lives in the pinned kin-engines tree and is untouched by this slice. */
#include <stdio.h>
#include <string.h>

#include "gyrfalcon_color.h"
#include "scenes_core.h"

static uint8_t g_arena[LK_CORE_ARENA_BYTES];

static uint8_t ch85(uint8_t v222) { return (uint8_t)((v222 & 3u) * 85u); }

static int write_ppm(const char *path, const uint8_t *fb) {
  FILE *f = fopen(path, "wb");
  int x, y;
  if (f == 0)
    return -1;
  fprintf(f, "P6\n%d %d\n255\n", LK_COLOR_W, LK_COLOR_H);
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      uint8_t v = fb[(size_t)y * LK_COLOR_STRIDE + (size_t)x];
      uint8_t px[3];
      px[0] = ch85((uint8_t)(v >> 4));
      px[1] = ch85((uint8_t)(v >> 2));
      px[2] = ch85(v);
      if (fwrite(px, 1, 3, f) != 3) {
        fclose(f);
        return -1;
      }
    }
  }
  fclose(f);
  return 0;
}

static void dump_ansi(const uint8_t *fb) {
  int x, y;
  /* Half-block pairs: two rows per terminal line, 2x horizontal squash
   * so the 240-wide frame fits a wide terminal. */
  for (y = 0; y < LK_COLOR_H; y += 2) {
    for (x = 0; x < LK_COLOR_W; x += 2) {
      uint8_t top = fb[(size_t)y * LK_COLOR_STRIDE + (size_t)x];
      uint8_t bot = fb[(size_t)(y + 1) * LK_COLOR_STRIDE + (size_t)x];
      printf("\x1b[38;2;%d;%d;%dm\x1b[48;2;%d;%d;%dm\xe2\x96\x80",
             ch85((uint8_t)(top >> 4)), ch85((uint8_t)(top >> 2)), ch85(top),
             ch85((uint8_t)(bot >> 4)), ch85((uint8_t)(bot >> 2)), ch85(bot));
    }
    printf("\x1b[0m\n");
  }
}

static void usage(void) {
  int i;
  printf("usage: kin-emu-core --scene NAME [--ansi] [--ppm FILE]\n");
  printf("       kin-emu-core --list\n\nscenes:\n");
  for (i = 0; i < core_scene_total; i++)
    printf("  %s\n", core_scene_names[i]);
}

int main(int argc, char **argv) {
  const char *scene = "boot";
  const char *ppm = 0;
  int ansi = 0;
  int i;
  lk_core *c;
  uint64_t h;
  int idx;

  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--scene") == 0 && i + 1 < argc) {
      scene = argv[++i];
    } else if (strcmp(argv[i], "--ppm") == 0 && i + 1 < argc) {
      ppm = argv[++i];
    } else if (strcmp(argv[i], "--ansi") == 0) {
      ansi = 1;
    } else if (strcmp(argv[i], "--list") == 0) {
      usage();
      return 0;
    } else {
      fprintf(stderr, "kin-emu-core: unknown argument '%s'\n", argv[i]);
      usage();
      return 2;
    }
  }
  if (argc == 1) {
    usage();
    return 0;
  }

  idx = core_scene_index(scene);
  if (idx < 0) {
    fprintf(stderr, "kin-emu-core: unknown scene '%s'\n", scene);
    usage();
    return 2;
  }
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  if (c == 0) {
    fprintf(stderr, "kin-emu-core: lk_init failed\n");
    return 1;
  }
  core_scene_run(idx, c);
  h = lk_frame_hash(c);
  if (ppm != 0) {
    if (write_ppm(ppm, lk_frame(c)) != 0) {
      fprintf(stderr, "kin-emu-core: failed to write %s\n", ppm);
      return 1;
    }
    printf("wrote %s (%dx%d RGB222) frame=0x%016llx\n", ppm, LK_COLOR_W,
           LK_COLOR_H, (unsigned long long)h);
  }
  if (ansi != 0 || ppm == 0)
    dump_ansi(lk_frame(c));
  return 0;
}
