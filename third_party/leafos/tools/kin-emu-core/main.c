/* main.c — kin-emu-core, the leafos-core frame dumper and REPL (native).
 * Renders one committed core scene and prints it as ANSI half-blocks
 * or writes a 24-bit PPM (ch*85 per channel) so a human can look at the
 * OS output. `--repl` then turns the same host into a prompt on stdin, so
 * "what does the state machine do if…" is a line of input instead of a new
 * test and a rebuild. Host tool only: libc is fine here. The renderer's own
 * tooling lives in the pinned kin-engines tree and is untouched by this
 * slice. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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

/* The one place a frame becomes a file, so `--ppm` and the REPL's `ppm` cannot
 * print different sentences about the same bytes. */
static int emit_ppm(const char *path, const lk_core *c) {
  if (write_ppm(path, lk_frame(c)) != 0) {
    fprintf(stderr, "kin-emu-core: failed to write %s\n", path);
    return -1;
  }
  printf("wrote %s (%dx%d RGB222) frame=0x%016llx\n", path, LK_COLOR_W,
         LK_COLOR_H, (unsigned long long)lk_frame_hash(c));
  return 0;
}

/* ── The REPL (--repl) ────────────────────────────────────────────────────
 *
 * EVERY state-changing command is ONE `lk_tick` carrying ONE `lk_event`, which
 * is the path a real host takes (`lk_tick` -> `lk_apply_event`): the tool can
 * only reach behaviour a host could reach, and the wire stays the subject. No
 * command writes a core field.
 *
 * `state` reads the public readbacks and nothing else, so the readout cannot
 * disagree with the API it reports, and `frame` prints lk_frame_hash next to
 * the dump so a frame can be compared against a golden instead of eyeballed. */
#define REPL_LINE 256
#define REPL_MAX_TOKENS 4

/* Wire limits a line of input has to respect: lk_event's a/b/c are int16, so a
 * command that wants more than that cannot ride one event and is refused by
 * name rather than silently truncated. The clock angle is the exception worth
 * naming: BAM16 is 0..65535 and the event carries its LOW 16 BITS, which is
 * exactly the full turn once the core reinterprets them. */
#define REPL_CLOCK_MAX 65535

/* Screen ids are the header's (LK_SCREEN_ID order); the names are only for a
 * human reading a state line. */
static const char *const repl_screen_names[LK_SCREEN_COUNT] = {
    "home", "browse", "playing", "playlist", "history", "settings"};

static void usage_repl(void) {
  printf("repl commands (an event command is ONE tick through lk_tick):\n");
  printf("  tap [<clock_bam> <radius>]  pointer tap; bare `tap` = the legacy "
         "-1/0 wire\n");
  printf("  hold <clock_bam> <radius>   pointer hold (PLAYING: ff / like / "
         "rewind)\n");
  printf("  rotate <steps>              signed wheel steps      "
         "(LK_EV_ROTATE)\n");
  printf("  wheel <pos> <touch>         absolute slider sample  "
         "(LK_EV_WHEEL_POS)\n");
  printf("  power <pct> <charging>      battery sample          "
         "(LK_EV_POWER)\n");
  printf("  tick [n]                    n ticks with no events (default 1)\n");
  printf("  state                       one line of public readbacks\n");
  printf("  frame                       frame hash + the ANSI dump\n");
  printf("  ppm <file>                  write the current frame as a PPM\n");
  printf("  quit                        leave (end of input does the same)\n");
  printf("clock_bam is BAM16 (0 = 12 o'clock, 0x4000 = 3 o'clock). The radius\n");
  printf("bands are classify_zone's: r < %d the medallion, %d..%d the wedges,\n",
         LK_MEDALLION_R, LK_MEDALLION_R, LEAFOS_STYLE_SLICE_BAND_OUT);
  printf("past that the bezel ring (and on HOME the item ring, which has no\n");
  printf("wedge band). A tap with radius 0 is the ADDRESSLESS wire, and `a` is\n");
  printf("then no angle: a sector / cell index on HOME and BROWSE, the transport\n");
  printf("toggle on a screen that draws wedges. Bare `tap` is the -1 that means\n");
  printf("'whatever is selected'.\n");
}

static void usage(void) {
  int i;
  printf("usage: kin-emu-core --scene NAME [--ansi] [--ppm FILE]\n");
  printf("       kin-emu-core --repl [--scene NAME] [--ansi] [--ppm FILE]\n");
  printf("       kin-emu-core --list\n\nscenes:\n");
  for (i = 0; i < core_scene_total; i++)
    printf("  %s\n", core_scene_names[i]);
  printf("\n--repl drives the machine by hand on stdin, from the state the scene\n"
         "left behind. --ansi and --ppm still act on that scene's frame, printed\n"
         "before the first prompt (a bare --repl stays quiet); with neither, use\n"
         "the `frame` / `ppm` commands.\n\n");
  usage_repl();
}

/* Split on blanks, in place. Returns the token count (0 for a blank line). */
static int repl_tokenize(char *line, char **tok, int max) {
  int n = 0;
  char *p = line;
  for (;;) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
      p++;
    if (*p == 0)
      return n;
    if (n == max)
      return n; /* extra tokens are ignored, never mistaken for a missing one */
    tok[n++] = p;
    while (*p != 0 && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
      p++;
    if (*p != 0)
      *p++ = 0;
  }
}

/* Decimal, or hex with an explicit 0x (no bare-leading-zero octal: a radius of
 * 010 read as 8 would be a silent lie). -1 on junk, on trailing characters. */
static int repl_int(const char *s, int *out) {
  char *end = 0;
  long v;
  int base = (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10;
  v = strtol(s, &end, base);
  if (end == s || *end != 0)
    return -1;
  if (v < -2147483647L || v > 2147483647L)
    return -1;
  *out = (int)v;
  return 0;
}

/* One event, one tick: the host's unit of work, and the only writer here. */
static void repl_event(lk_core *c, uint16_t type, int a, int b) {
  lk_event e;
  e.type = type;
  e.a = (int16_t)a;
  e.b = (int16_t)b;
  e.c = 0;
  lk_tick(c, &e, 1);
}

static void repl_state(const lk_core *c) {
  int s = lk_screen(c);
  /* -1/-1 is lk_battery's "no sample has arrived" (it writes NOTHING then), so
   * `power` has a visible effect and a missing gauge is not a flat battery. */
  int pct = -1, charging = -1;
  (void)lk_battery(c, &pct, &charging);
  printf("state screen=%s playing=%d seek=%d media=%d/%d queue=%d/%d "
         "selection=%d reason=\"%s\" scrub=%d battery=%d/%d tick=%u\n",
         (s >= 0 && s < (int)LK_SCREEN_COUNT) ? repl_screen_names[s] : "unknown",
         lk_playing(c), lk_seek(c), lk_media_duration(c), lk_media_position(c),
         lk_queue_index(c), lk_queue_count(c), lk_selection(c),
         lk_reason_text(lk_reason(c)), lk_playing_scrub(c), pct, charging,
         (unsigned)lk_tick_index(c));
}

static int run_repl(lk_core *c) {
  char line[REPL_LINE];
  printf("kin-emu-core repl — `help` for the vocabulary, `quit` to leave\n");
  for (;;) {
    char *tok[REPL_MAX_TOKENS];
    int n, a, b, i;
    printf("kin> ");
    fflush(stdout);
    if (fgets(line, sizeof line, stdin) == 0) {
      printf("\n");
      break;
    }
    n = repl_tokenize(line, tok, REPL_MAX_TOKENS);
    if (n == 0)
      continue;

    if (strcmp(tok[0], "quit") == 0 || strcmp(tok[0], "exit") == 0)
      break;
    if (strcmp(tok[0], "help") == 0 || strcmp(tok[0], "?") == 0) {
      usage_repl();
      continue;
    }
    if (strcmp(tok[0], "tap") == 0 || strcmp(tok[0], "hold") == 0) {
      uint16_t type = tok[0][0] == 'h' ? LK_EV_LONGPRESS : LK_EV_TAP;
      if (n == 1 && type == LK_EV_TAP) {
        repl_event(c, type, -1, 0); /* the legacy addressless tap */
        continue;
      }
      if (n == 3 && repl_int(tok[1], &a) == 0 && repl_int(tok[2], &b) == 0 &&
          a >= 0 && a <= REPL_CLOCK_MAX && b >= 0 && b <= INT16_MAX) {
        repl_event(c, type, a, b);
        continue;
      }
      printf("%s: expected `%s <clock_bam 0..65535> <radius 0..32767>`%s\n",
             tok[0], tok[0], type == LK_EV_TAP ? " (or bare `tap`)" : "");
      continue;
    }
    if (strcmp(tok[0], "rotate") == 0) {
      if (n == 2 && repl_int(tok[1], &a) == 0 && a >= INT16_MIN &&
          a <= INT16_MAX) {
        repl_event(c, LK_EV_ROTATE, a, 0);
        continue;
      }
      printf("rotate: expected `rotate <steps -32768..32767>`\n");
      continue;
    }
    if (strcmp(tok[0], "wheel") == 0) {
      if (n == 3 && repl_int(tok[1], &a) == 0 && repl_int(tok[2], &b) == 0 &&
          a >= 0 && a <= LK_WHEEL_POS_MAX) {
        repl_event(c, LK_EV_WHEEL_POS, a, b != 0 ? 1 : 0);
        continue;
      }
      printf("wheel: expected `wheel <pos 0..%d> <touch>`\n", LK_WHEEL_POS_MAX);
      continue;
    }
    if (strcmp(tok[0], "power") == 0) {
      if (n == 3 && repl_int(tok[1], &a) == 0 && repl_int(tok[2], &b) == 0) {
        repl_event(c, LK_EV_POWER, a, b != 0 ? 1 : 0); /* the core clamps */
        continue;
      }
      printf("power: expected `power <pct 0..100> <charging>`\n");
      continue;
    }
    if (strcmp(tok[0], "tick") == 0) {
      int count = 1;
      if (n == 2 && (repl_int(tok[1], &count) != 0 || count < 0)) {
        printf("tick: expected `tick [n >= 0]`\n");
        continue;
      }
      if (n > 2) {
        printf("tick: expected `tick [n >= 0]`\n");
        continue;
      }
      for (i = 0; i < count; i++)
        lk_tick(c, 0, 0);
      continue;
    }
    if (strcmp(tok[0], "state") == 0) {
      repl_state(c);
      continue;
    }
    if (strcmp(tok[0], "frame") == 0) {
      printf("frame=0x%016llx tick=%u\n",
             (unsigned long long)lk_frame_hash(c),
             (unsigned)lk_tick_index(c));
      dump_ansi(lk_frame(c));
      continue;
    }
    if (strcmp(tok[0], "ppm") == 0) {
      if (n == 2) {
        (void)emit_ppm(tok[1], c);
        continue;
      }
      printf("ppm: expected `ppm <file>`\n");
      continue;
    }
    printf("kin-emu-core: unknown command '%s' (try `help`)\n", tok[0]);
  }
  return 0;
}

int main(int argc, char **argv) {
  const char *scene = "boot";
  const char *ppm = 0;
  int ansi = 0;
  int repl = 0;
  int i;
  lk_core *c;
  int idx;

  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--scene") == 0 && i + 1 < argc) {
      scene = argv[++i];
    } else if (strcmp(argv[i], "--ppm") == 0 && i + 1 < argc) {
      ppm = argv[++i];
    } else if (strcmp(argv[i], "--ansi") == 0) {
      ansi = 1;
    } else if (strcmp(argv[i], "--repl") == 0) {
      repl = 1;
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
  /* The dump flags act on the SCENE's frame and before the prompt, so adding
   * --repl to a `--scene` run leaves its bytes exactly as they were. */
  if (ppm != 0) {
    if (emit_ppm(ppm, c) != 0)
      return 1;
  }
  if (ansi != 0 || (ppm == 0 && repl == 0))
    dump_ansi(lk_frame(c));
  if (repl != 0)
    return run_repl(c);
  return 0;
}
