/* test_as_playlist.c — the fixture writer and the replay verifier for the
 * AssemblyScript↔C page parity gate.
 *
 * WRITE MODE (default): drive the REAL C page (src/screens/playlist/page.c,
 * through lk_draw) on a real lk_core with a deterministic fixture. The sketch
 * capture door (leafos_sketch.h) records every closed segment as
 * [u16 LE length][wire frame bytes]; this binary writes those bytes plus the
 * packed page input to the temp dir the node test names. Nothing here draws a
 * pixel or builds an op by hand: every byte comes from the shipped page.
 *
 * VERIFY MODE: `test_as_playlist verify <dir>`. Read the C and AS captures,
 * compare them byte for byte, then execute both streams through gfx_exec_frame
 * on two identical fresh cores, quantise both frames and compare lk_frame_hash.
 * The final line carries the two answers the node test prints as AS_PARITY.
 *
 * Host code: libc is fine; this binary is never linked into the core module. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"       /* gfx_hash_frame */
#include "gyrfalcon_color.h" /* c_init, c_quantize_frame, LK_COLOR_* */
#include "gyrfalcon_ops.h"   /* gfx_exec_frame */
#include "leafos_core.h"
#include "leafos_sketch.h"
#include "leafos_user.h"

#define CAPTURE_BYTES 32768u
#define INPUT_BYTES 4096u
#define MAX_PLAYLISTS 8
#define MAX_ENTRIES 64
#define NAME_BYTES 16

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static uint8_t g_capture[CAPTURE_BYTES];
static uint8_t g_input[INPUT_BYTES];
static uint8_t g_stream_c[CAPTURE_BYTES];
static uint8_t g_stream_as[CAPTURE_BYTES];
static int g_failures;

#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      g_failures++;                                                            \
      printf("CHECK FAILED: ");                                                \
      printf(__VA_ARGS__);                                                     \
      printf("\n");                                                            \
    }                                                                          \
  } while (0)

static void path(char *dst, size_t cap, const char *dir, const char *name) {
  size_t n = strlen(dir);
  if (n > 0 && dir[n - 1] == '/') n--;
  if (n + 1 + strlen(name) + 1 > cap) {
    printf("CHECK FAILED: fixture path too long\n");
    g_failures++;
    dst[0] = '\0';
    return;
  }
  memcpy(dst, dir, n);
  dst[n] = '/';
  strcpy(dst + n + 1, name);
}

static void put8(uint8_t *b, size_t off, uint32_t v) { b[off] = (uint8_t)v; }

static void put16(uint8_t *b, size_t off, uint32_t v) {
  b[off] = (uint8_t)v;
  b[off + 1u] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *b, size_t off, uint32_t v) {
  b[off] = (uint8_t)v;
  b[off + 1u] = (uint8_t)(v >> 8);
  b[off + 2u] = (uint8_t)(v >> 16);
  b[off + 3u] = (uint8_t)(v >> 24);
}

static size_t read_file(const char *path_name, uint8_t *dst, size_t cap) {
  FILE *f = fopen(path_name, "rb");
  size_t n;
  if (f == 0) {
    printf("CHECK FAILED: cannot open %s\n", path_name);
    g_failures++;
    return 0u;
  }
  n = fread(dst, 1u, cap, f);
  if (ferror(f) != 0) {
    printf("CHECK FAILED: reading %s\n", path_name);
    g_failures++;
  }
  fclose(f);
  return n;
}

static int write_file(const char *path_name, const uint8_t *src, size_t n) {
  FILE *f = fopen(path_name, "wb");
  if (f == 0) {
    printf("CHECK FAILED: cannot write %s\n", path_name);
    g_failures++;
    return 0;
  }
  if (n != 0u && fwrite(src, 1u, n, f) != n) {
    printf("CHECK FAILED: short write to %s\n", path_name);
    g_failures++;
    fclose(f);
    return 0;
  }
  fclose(f);
  return 1;
}

/* ── write mode: the real page, the real sketch, the real ops ───────────── */

static void make_fixture(const char *dir) {
  lk_core *c;
  char inputs_path[1024];
  char ops_path[1024];
  size_t off = 23u;
  int32_t slot_a, slot_b, p;
  uint8_t live[MAX_PLAYLISTS];
  size_t live_n = 0u;
  const char *names[2] = {"MIX 1", "CHILL"};
  size_t n;

  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), 0);
  CHECK(c != 0, "the core inits");
  if (c == 0) return;

  /* fixed registry tokens, layers[2] visible and the polar menu on;
   * layers[3] invisible and scrim_touch 0 => the two trailing painters emit
   * nothing, so the capture is the page's own complete op production. */
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYLIST);
  c->reg.tokens.fg_r = 238u; c->reg.tokens.fg_g = 238u; c->reg.tokens.fg_b = 242u;
  c->reg.tokens.bg_r = 16u;  c->reg.tokens.bg_g = 20u;  c->reg.tokens.bg_b = 32u;
  c->reg.tokens.ac_r = 80u;  c->reg.tokens.ac_g = 140u; c->reg.tokens.ac_b = 255u;
  c->reg.layers[2].visible = 1u;
  c->menu_polar = 1u;
  c->reg.layers[3].visible = 0u;
  c->scrim_touch = 0u;

  (void)lk_liked_toggle(c, 5);
  (void)lk_liked_toggle(c, 11);
  (void)lk_liked_toggle(c, 42);
  slot_a = lk_playlist_create(c, names[0], (uint32_t)strlen(names[0]));
  slot_b = lk_playlist_create(c, names[1], (uint32_t)strlen(names[1]));
  CHECK(slot_a == 0 && slot_b == 1, "two live playlists in slots 0 and 1");
  CHECK(lk_playlist_append(c, slot_a, 40u, 1u) == LK_USER_OK, "MIX 1 entry 0");
  CHECK(lk_playlist_append(c, slot_a, 41u, 2u) == LK_USER_OK, "MIX 1 entry 1");
  CHECK(lk_playlist_append(c, slot_b, 7u, 3u) == LK_USER_OK, "CHILL entry 0");
  CHECK(lk_playlist_append(c, slot_b, 8u, 4u) == LK_USER_OK, "CHILL entry 1");
  CHECK(lk_playlist_append(c, slot_b, 9u, 5u) == LK_USER_OK, "CHILL entry 2");
  c->selection = 2; /* LIST pane, row 2 = CHILL: a known cursor with an accent */

  CHECK(lk_sketch_capture_set(c, g_capture, sizeof(g_capture)) == GFX_OP_OK,
        "the capture door installs at a segment boundary");
  lk_draw(c);
  n = lk_sketch_capture_len(c);
  CHECK(n != 0u && n < CAPTURE_BYTES, "the page closed captured segments: %u B",
        (unsigned)n);
  CHECK(lk_sketch_capture_overflow(c) == 0, "the capture door did not overflow");

  for (p = 0; p < MAX_PLAYLISTS; p++) {
    if (lk_playlist_len(c, p) >= 0) live[live_n++] = (uint8_t)p;
  }
  CHECK(live_n == 2u, "exactly two live slots to pack");

  memset(g_input, 0, sizeof(g_input));
  put8(g_input, 0, 0x50u); put8(g_input, 1, 1u);
  put8(g_input, 2, c->reg.tokens.fg_r);
  put8(g_input, 3, c->reg.tokens.fg_g);
  put8(g_input, 4, c->reg.tokens.fg_b);
  put8(g_input, 5, c->reg.tokens.bg_r);
  put8(g_input, 6, c->reg.tokens.bg_g);
  put8(g_input, 7, c->reg.tokens.bg_b);
  put8(g_input, 8, c->reg.tokens.ac_r);
  put8(g_input, 9, c->reg.tokens.ac_g);
  put8(g_input, 10, c->reg.tokens.ac_b);
  put8(g_input, 11, 255u); /* LEAFOS_STYLE_ACCENT_ALPHA */
  put8(g_input, 12, c->reg.layers[2].visible);
  put8(g_input, 13, c->menu_polar);
  put32(g_input, 14, (uint32_t)c->selection);
  put32(g_input, 18, (uint32_t)lk_liked_count(c));
  put8(g_input, 22, (uint32_t)live_n);
  off = 23u;
  for (p = 0; p < (int32_t)live_n; p++) {
    lk_user_playlist_info_t info;
    int32_t slot = live[p];
    int32_t len = lk_playlist_len(c, slot);
    int32_t e;
    CHECK(lk_playlist_info(c, slot, &info) == LK_USER_OK, "slot %d is live", slot);
    put8(g_input, off++, (uint32_t)slot);
    memcpy(g_input + off, info.name, (size_t)NAME_BYTES);
    off += NAME_BYTES;
    CHECK(len >= 0 && len <= MAX_ENTRIES, "slot %d has a bounded length", slot);
    put8(g_input, off++, (uint32_t)len);
    for (e = 0; e < len; e++) {
      lk_user_entry_t entry;
      CHECK(lk_playlist_entry(c, slot, (uint16_t)e, &entry) == LK_USER_OK,
            "entry %d reads", e);
      put32(g_input, off, entry.release_id); off += 4u;
      put16(g_input, off, entry.track_no);  off += 2u;
    }
  }
  CHECK(off <= INPUT_BYTES, "the packed input fits its buffer");

  path(inputs_path, sizeof(inputs_path), dir, "inputs.bin");
  path(ops_path, sizeof(ops_path), dir, "c_ops.bin");
  write_file(inputs_path, g_input, off);
  write_file(ops_path, g_capture, n);
  printf("FIXTURE inputs=%u c_ops=%u liked=%d selection=%d\n", (unsigned)off,
         (unsigned)n, lk_liked_count(c), c->selection);
}

/* ── verify mode: execute both streams on identical fresh cores ─────────── */

static uint64_t replay(const uint8_t *stream, size_t len) {
  uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_core *c;
  size_t off = 0u;
  int segments = 0;

  memset(arena, 0, sizeof(arena));
  c = lk_init(arena, sizeof(arena), 0);
  if (c == 0) return 0u;
  /* lk_init drew a boot frame. Clear its work and packed frame and re-init the
   * canvas so each stream starts from the SAME fresh renderer state. */
  memset(c->work, 0, (size_t)LK_COLOR_WORK_BYTES);
  memset(c->fb, 0, (size_t)LK_COLOR_FB_BYTES);
  c_init(&c->cc, c->work, c->fb, LK_COLOR_W, LK_COLOR_H);

  while (off + 2u <= len) {
    size_t n = (size_t)stream[off] | ((size_t)stream[off + 1u] << 8);
    gfx_exec_result r;
    if (n == 0u || off + 2u + n > len) {
      printf("CHECK FAILED: malformed capture stream at %u\n", (unsigned)off);
      g_failures++;
      break;
    }
    r = gfx_exec_frame(&c->cc, stream + off + 2u, n);
    if (r.status != GFX_EXEC_OK) {
      printf("CHECK FAILED: exec status %d at segment %d\n", (int)r.status,
             segments);
      g_failures++;
    }
    off += 2u + n;
    segments += 1;
  }
  CHECK(off == len && segments > 0, "the whole stream was %d segments", segments);
  c_quantize_frame(&c->cc, 0);
  return lk_frame_hash(c);
}

static void verify(const char *dir) {
  char c_path[1024];
  char as_path[1024];
  size_t nc, na, i;
  int identical = 0;
  uint64_t hc, ha;
  int hash_equal = 0;

  path(c_path, sizeof(c_path), dir, "c_ops.bin");
  path(as_path, sizeof(as_path), dir, "as_ops.bin");
  nc = read_file(c_path, g_stream_c, sizeof(g_stream_c));
  na = read_file(as_path, g_stream_as, sizeof(g_stream_as));
  identical = (nc == na);
  if (identical) {
    for (i = 0u; i < nc; i++) {
      if (g_stream_c[i] != g_stream_as[i]) { identical = 0; break; }
    }
  }
  if (!identical) {
    printf("CHECK FAILED: op bytes differ (c=%u as=%u)\n", (unsigned)nc,
           (unsigned)na);
    g_failures++;
    /* Still replay both: the hash line says whether the drift moved a pixel. */
  }
  hc = replay(g_stream_c, nc);
  ha = replay(g_stream_as, na);
  hash_equal = (hc == ha);
  if (!hash_equal) {
    printf("CHECK FAILED: frame hash differs c=%016llx as=%016llx\n",
           (unsigned long long)hc, (unsigned long long)ha);
    g_failures++;
  }
  printf("VERIFY identical=%d hash_equal=%d c_hash=%016llx as_hash=%016llx\n",
         identical, hash_equal, (unsigned long long)hc, (unsigned long long)ha);
  printf("AS_PARITY identical=%d hash_equal=%d\n", identical, hash_equal);
}

/* The capture door's detach contract: removing the recorder must not rewind
 * the sketch's frame sequence. Two draws with the door installed measure the
 * per-draw step; the draw after detaching must continue from the same counter. */
static void seq_check(void) {
  lk_core *c;
  const uint8_t *frame;
  size_t len = 0u;
  uint8_t first, second, after_detach, step;

  memset(g_arena, 0, sizeof(g_arena));
  c = lk_init(g_arena, sizeof(g_arena), 0);
  CHECK(c != 0, "seq: the core inits");
  if (c == 0) return;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYLIST);
  c->reg.layers[2].visible = 1u;
  c->menu_polar = 1u;

  CHECK(lk_sketch_capture_set(c, g_capture, sizeof(g_capture)) == GFX_OP_OK,
        "seq: the capture door installs");
  lk_draw(c);
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len >= 2u, "seq: the first draw closed a segment");
  if (frame == 0 || len < 2u) return;
  first = frame[1];
  lk_draw(c);
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len >= 2u, "seq: the second draw closed a segment");
  if (frame == 0 || len < 2u) return;
  second = frame[1];

  CHECK(lk_sketch_capture_set(c, 0, 0u) == GFX_OP_OK,
        "seq: detaching the door is accepted");
  lk_draw(c);
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len >= 2u, "seq: the draw after detaching closed a segment");
  if (frame == 0 || len < 2u) return;
  after_detach = frame[1];
  step = (uint8_t)(second - first);
  CHECK(step != 0u, "seq: a draw advances the frame counter");
  CHECK(after_detach == (uint8_t)(second + step),
        "seq: detach must not rewind frame_seq (first=%u second=%u after=%u)",
        (unsigned)first, (unsigned)second, (unsigned)after_detach);
  printf("CAPTURE SEQ first=%u second=%u after_detach=%u\n", (unsigned)first,
         (unsigned)second, (unsigned)after_detach);
}

int main(int argc, char **argv) {
  if (argc >= 2 && strcmp(argv[1], "seq") == 0) {
    seq_check();
    return g_failures == 0 ? 0 : 1;
  }
  if (argc >= 2 && strcmp(argv[1], "verify") == 0) {
    if (argc < 3) {
      printf("usage: test_as_playlist verify <dir>\n");
      return 2;
    }
    verify(argv[2]);
    return g_failures == 0 ? 0 : 1;
  }
  if (argc < 2) {
    printf("usage: test_as_playlist <dir>\n");
    return 2;
  }
  make_fixture(argv[1]);
  return g_failures == 0 ? 0 : 1;
}
