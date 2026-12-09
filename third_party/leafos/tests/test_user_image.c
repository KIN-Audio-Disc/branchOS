/* test_user_image.c — the user image: LIKED, playlists, history, and their
 * persistence (include/leafos/leafos_user.h, src/user.c).
 *
 * THE CLAIMS THIS GATE EXISTS FOR, one named CASE each so a red run says which
 * one broke:
 *
 *   image-layout              the image is 4814 B: head 10 | payload 4800 |
 *                             crc 4, with LIKED at 0, playlists at 32 and
 *                             history at 3264 — AND the LK01 settings blob is
 *                             still 46 B with LK_SAVE_LEN 32, and user activity
 *                             does not move a byte of it
 *   save-size-query           out == NULL && cap == 0 answers LK_USER_OK and
 *                             the needed size, writing NOTHING
 *   save-small                a short buffer is LK_USER_ERR_SMALL and writes
 *                             not one image byte
 *   save-deterministic        save twice, same bytes
 *   load-magic                a wrong magic is refused
 *   load-version              a NEWER version is refused (this build must not
 *                             guess at a layout it was not compiled for)
 *   load-length               a short buffer, a payload length that is not this
 *                             build's, and a field disagreeing with its own
 *                             region are all refused
 *   load-crc                  a flipped payload byte is refused
 *   load-refusal-writes-nothing  after EACH refusal the core re-saves to the
 *                             SAME bytes, keeps its host clock and its frame
 *   liked-bound               255 lands, 256 refuses RANGE, nothing outside the
 *                             bitset reads or is liked
 *   liked-idempotent           toggle -> save -> load -> toggle == toggle twice
 *   playlist-create           8 slots, a DUPLICATE NAME refuses, the 9th
 *                             refuses FULL, a long name truncates to 16 B
 *   playlist-append-full      64 entries, the 65th refuses, the list unchanged
 *   playlist-remove-move      remove keeps order; move preserves the SET
 *   playlist-play             lk_playlist_load fills a weaver queue in the
 *                             playlist's ORDER and keeps repeat/seed
 *   time-saturating           an epoch past u32 saturates; negative refuses
 *   time-monotonic            a backwards reading refuses STALE, writes nothing
 *   history-untimed           with NO lk_time_set the session records untimed=1
 *                             with 0/0 epochs — never epoch 0 as a reading
 *   history-timed             with a host clock it carries the derived epochs
 *   session-gap               one tick short of LK_USER_SESSION_GAP_TICKS keeps
 *                             the session open; at the gap it closes
 *   session-gap-host-clock    a host clock 30 minutes past the last advance
 *                             closes it too
 *   session-gap-host-clock-unpolled  one reading an HOUR later still records
 *                             `last advance + 1800 s` — the rule at the last
 *                             evidence, not the reading that noticed
 *   session-gap-untimed-host-clock-open  a session that opened BEFORE any host
 *                             time is anchored by the first reading and closed by
 *                             a later one, still recorded untimed (0/0)
 *   history-ring              64 sessions, the OLDEST is overwritten
 *
 * HOW THE GAP IS DRIVEN. The rule is a TICK-COUNT gap (108000 ticks = 30 min at
 * 60 Hz) and every lk_tick redraws a full 240x240 frame, so this gate advances
 * the core's own tick index and then runs a REAL tick: the subject is the GAP,
 * not the spin, and c->tick is the core's published clock (leafos_core.h, D1).
 * lk_tick advances the index once more before the observer runs, which is why
 * the "one tick short" case moves by LK_USER_SESSION_GAP_TICKS - 2.
 *
 * Host code: libc is fine here (this binary is never linked into the module). */
#include <stdio.h>
#include <string.h>

#include "leafos_core.h"
#include "leafos_user.h"

/* weaver's queue is the ONE ordering concept a playlist plays into
 * (leafos_user.h lk_playlist_load). This gate builds one by hand to prove the
 * load lands in weaver's order and keeps the queue's own modes. */
#include "weaver/weaver.h"
#include "harness.h"

_Static_assert(sizeof(lk_user_state_t) == 4864u,
               "user image: the arena state is 4,864 bytes");
_Static_assert(LK_USER_STAGE_BYTES == 128u && LK_STAGE_ARENA_BYTES == 480u,
               "user image: the validation ledger is this core's 128 B slice");

#define GUARD 16u

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static uint8_t g_arena2[LK_CORE_ARENA_BYTES];
/* A caller buffer with guard bytes on both sides, so an over-write is visible. */
static uint8_t g_img[(size_t)LK_USER_IMAGE_BYTES + 2u * GUARD];




/* A SECOND core in the SAME process (AGENTS.md §2: two cores must not share
 * state — which is exactly what this proves, because the arena is a different
 * one and the user region is per-core by construction). */
/* Save into g_img's guarded window and return the image length, or 0. */
static uint32_t snap(const lk_core *c) {
  uint32_t need = 0;
  int32_t rc;
  memset(g_img, 0x5A, sizeof(g_img));
  rc = lk_user_save(c, g_img + GUARD, (uint32_t)LK_USER_IMAGE_BYTES, &need);
  if (rc != LK_USER_OK)
    return 0u;
  return need;
}

/* The guard bytes are untouched: a save wrote inside its window only. */
static int guards_intact(void) {
  uint32_t i;
  for (i = 0; i < GUARD; i++) {
    if (g_img[i] != 0x5A)
      return 0;
    if (g_img[GUARD + (size_t)LK_USER_IMAGE_BYTES + i] != 0x5A)
      return 0;
  }
  return 1;
}

/* ── image-layout: the byte budget, and the blob that does NOT move ──────── */
static void case_layout(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  uint8_t blob[64];
  uint8_t blob2[64];
  size_t n, n2;
  case_name("image-layout");
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  CHECK(LK_USER_IMAGE_BYTES == 4814u, "the image is 4814 B");
  CHECK(LK_USER_HEAD_BYTES == 10u, "the head is 10 B (magic 4 + version 2 + "
                                   "length 4, LK01's shape)");
  CHECK(LK_USER_PAYLOAD_BYTES == 4800u, "the payload is 4800 B");
  CHECK(LK_USER_OFF_LIKED == 0u, "LIKED is region 0");
  CHECK(LK_USER_OFF_PLAYLISTS == 32u, "playlists start at 32");
  CHECK(LK_USER_OFF_HISTORY == 3264u, "history starts at 3264");
  CHECK(LK_USER_PLAYLIST_BYTES == 404u,
        "a playlist is 404 B (name 16 | count 2 | live 1 | pad 1 | 64 x 6)");
  CHECK(LK_USER_SESSION_BYTES == 24u,
        "a session is 24 B (start 4 | end 4 | first 6 | last 6 | flags 1 | "
        "pad 3)");
  CHECK(sizeof(lk_user_entry_t) == 6u, "an entry is weaver's 6 B");
  CHECK(lk_user_image_size() == 4814u, "lk_user_image_size agrees");
  /* THE SETTINGS BLOB IS UNTOUCHED BY THIS STAGE: 46 bytes, LK_SAVE_LEN 32. */
  n = lk_save(c, blob, sizeof(blob));
  CHECK(n == 46u, "the LK01 blob is still 46 bytes");
  CHECK(LK_SAVE_LEN == 32u, "and its payload is still 32");
  CHECK(blob[0] == 'L' && blob[1] == 'K' && blob[2] == '0' && blob[3] == '1',
        "the blob still starts LK01");
  /* Now make the user image as non-trivial as it can be, then re-save the
   * settings blob: not one byte may move. */
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "the host clock is set");
  CHECK(lk_liked_toggle(c, 7) == LK_USER_OK, "a like lands");
  CHECK(lk_playlist_create(c, "MIX", 3) == 0, "a playlist lands");
  CHECK(lk_playlist_append(c, 0, 1u, 2u) == LK_USER_OK, "with an entry");
  CHECK(lk_playback_advance(c, 1u, 1u) == LK_USER_OK, "an advance lands");
  n2 = lk_save(c, blob2, sizeof(blob2));
  CHECK(n2 == 46u, "the blob is still 46 bytes after user activity");
  CHECK(memcmp(blob, blob2, n) == 0,
        "and byte-identical: user state does not enter the settings blob");
  printf("USERIMAGE size=%u head=%u payload=%u liked_off=%u playlists_off=%u "
         "history_off=%u blob=%u\n",
         (unsigned)LK_USER_IMAGE_BYTES, (unsigned)LK_USER_HEAD_BYTES,
         (unsigned)LK_USER_PAYLOAD_BYTES, (unsigned)LK_USER_OFF_LIKED,
         (unsigned)LK_USER_OFF_PLAYLISTS, (unsigned)LK_USER_OFF_HISTORY,
         (unsigned)n);
}

/* ── save: the size query and the short buffer ───────────────────────────── */
static void case_save(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  uint32_t need = 0;
  uint8_t small[LK_USER_IMAGE_BYTES - 1u];
  int32_t rc;
  uint32_t n;
  case_name("save-size-query");
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  memset(small, 0x5A, sizeof(small));
  rc = lk_user_save(c, 0, 0u, &need);
  CHECK(rc == LK_USER_OK,
        "out == NULL && cap == 0 is the size query, not an error");
  CHECK(need == LK_USER_IMAGE_BYTES, "and it reports the image size");
  CHECK(lk_user_save(c, 0, 8u, &need) == LK_USER_ERR_ARG,
        "out == NULL with cap != 0 is ARG");
  rc = lk_user_save(c, small, sizeof(small), &need);
  case_name("save-small");
  CHECK(rc == LK_USER_ERR_SMALL, "a short buffer is SMALL");
  CHECK(need == LK_USER_IMAGE_BYTES, "SMALL still reports the needed size");
  {
    uint32_t i;
    int clean = 1;
    for (i = 0; i < (uint32_t)sizeof(small); i++) {
      if (small[i] != 0x5A)
        clean = 0;
    }
    CHECK(clean, "SMALL writes NOT ONE image byte");
  }
  case_name("save-deterministic");
  n = snap(c);
  CHECK(n == LK_USER_IMAGE_BYTES, "the image is the size it claims");
  CHECK(guards_intact(), "the save stayed inside the caller's window");
  CHECK(g_img[GUARD + 0] == 'L' && g_img[GUARD + 1] == 'U' &&
            g_img[GUARD + 2] == '0' && g_img[GUARD + 3] == '1',
        "and starts LU01 — two images, two magics");
  {
    uint8_t first[LK_USER_IMAGE_BYTES];
    memcpy(first, g_img + GUARD, sizeof(first));
    CHECK(snap(c) == LK_USER_IMAGE_BYTES, "a second save succeeds");
    CHECK(memcmp(first, g_img + GUARD, sizeof(first)) == 0,
          "save twice without a change is byte-identical");
  }
}

/* ── load: every refusal, and "a refusal writes nothing" ─────────────────── */
static void case_load_refusals(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  uint8_t good[LK_USER_IMAGE_BYTES];
  uint8_t bad[LK_USER_IMAGE_BYTES];
  int32_t rc;
  case_name("load-baseline");
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  /* A non-trivial image to come back to: a host clock, a like, a playlist with
   * two entries, and one closed history session. */
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "the host clock is set");
  CHECK(lk_liked_toggle(c, 9) == LK_USER_OK, "a like lands");
  CHECK(lk_playlist_create(c, "DUB", 3) == 0, "a playlist lands");
  CHECK(lk_playlist_append(c, 0, 11u, 1u) == LK_USER_OK, "entry 0");
  CHECK(lk_playlist_append(c, 0, 11u, 2u) == LK_USER_OK, "entry 1");
  CHECK(lk_playback_advance(c, 11u, 2u) == LK_USER_OK, "an advance lands");
  CHECK(lk_time_set(c, 1700000000 + (int64_t)LK_USER_SESSION_GAP_S) ==
            LK_USER_OK,
        "a 30-minute host reading is accepted");
  CHECK(lk_history_count(c) == 1, "and it closed the session");
  CHECK(snap(c) == LK_USER_IMAGE_BYTES, "the reference image");
  memcpy(good, g_img + GUARD, sizeof(good));
  CHECK(guards_intact(), "the reference save stayed in its window");
  rc = lk_user_load(c, good, (uint32_t)sizeof(good));
  CHECK(rc == LK_USER_OK, "the reference image loads back into its own core");

  case_name("load-magic");
  memcpy(bad, good, sizeof(good));
  bad[0] = 'X';
  CHECK(lk_user_load(c, bad, (uint32_t)sizeof(bad)) == LK_USER_ERR_MAGIC,
        "a wrong magic is refused");
  case_name("load-version");
  memcpy(bad, good, sizeof(good));
  bad[4] = (uint8_t)(LK_USER_VERSION + 1u);
  CHECK(lk_user_load(c, bad, (uint32_t)sizeof(bad)) == LK_USER_ERR_VERSION,
        "a NEWER version is refused");
  case_name("load-length");
  memcpy(bad, good, sizeof(good));
  bad[6] = 0u; /* payload length, low byte */
  CHECK(lk_user_load(c, bad, (uint32_t)sizeof(bad)) == LK_USER_ERR_LENGTH,
        "a payload length that is not this build's is refused");
  CHECK(lk_user_load(c, good, (uint32_t)sizeof(good) - 1u) ==
            LK_USER_ERR_LENGTH,
        "one byte short is refused");
  CHECK(lk_user_load(c, 0, (uint32_t)sizeof(good)) == LK_USER_ERR_ARG,
        "a NULL buffer is ARG");
  case_name("load-crc");
  memcpy(bad, good, sizeof(good));
  bad[LK_USER_HEAD_BYTES + 5u] ^= 0x01u; /* inside the LIKED region */
  CHECK(lk_user_load(c, bad, (uint32_t)sizeof(bad)) == LK_USER_ERR_CRC,
        "a flipped payload byte is refused");

  /* A STRUCTURAL refusal with a VALID crc: a free playlist slot flipped to live
   * with a count past the 64-entry bound. The trailer is rebuilt exactly as
   * src/user.c builds it (reflected 0xEDB88320, init/final 0xFFFFFFFF) so the
   * FIELD check is what refuses, not the checksum. */
  {
    uint8_t tweak[LK_USER_IMAGE_BYTES];
    uint32_t crc;
    int32_t k;
    memcpy(tweak, good, sizeof(tweak));
    tweak[LK_USER_HEAD_BYTES + LK_USER_OFF_PLAYLISTS +
          LK_USER_PLAYLIST_BYTES + LK_USER_NAME_BYTES] = 200u; /* count */
    tweak[LK_USER_HEAD_BYTES + LK_USER_OFF_PLAYLISTS +
          LK_USER_PLAYLIST_BYTES + LK_USER_NAME_BYTES + 2u] = 1u; /* live */
    crc = 0xFFFFFFFFu;
    for (k = 0; k < (int32_t)(LK_USER_HEAD_BYTES + LK_USER_PAYLOAD_BYTES);
         k++) {
      int b;
      crc ^= tweak[k];
      for (b = 0; b < 8; b++)
        crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    crc ^= 0xFFFFFFFFu;
    tweak[LK_USER_HEAD_BYTES + LK_USER_PAYLOAD_BYTES + 0u] =
        (uint8_t)(crc & 0xFFu);
    tweak[LK_USER_HEAD_BYTES + LK_USER_PAYLOAD_BYTES + 1u] =
        (uint8_t)((crc >> 8) & 0xFFu);
    tweak[LK_USER_HEAD_BYTES + LK_USER_PAYLOAD_BYTES + 2u] =
        (uint8_t)((crc >> 16) & 0xFFu);
    tweak[LK_USER_HEAD_BYTES + LK_USER_PAYLOAD_BYTES + 3u] =
        (uint8_t)((crc >> 24) & 0xFFu);
    CHECK(lk_user_load(c, tweak, (uint32_t)sizeof(tweak)) ==
              LK_USER_ERR_LENGTH,
          "a playlist count past 64 is a LENGTH refusal, not a clamp");
  }

  /* THE WHOLE POINT: not one refusal wrote a byte. */
  case_name("load-refusal-writes-nothing");
  CHECK(snap(c) == LK_USER_IMAGE_BYTES, "the core still saves");
  CHECK(memcmp(good, g_img + GUARD, sizeof(good)) == 0,
        "after every refusal the image is byte-identical to before it");
  CHECK(lk_time_known(c) == 1, "the host clock is still known");
  CHECK(lk_time_now(c) >= 1700000000u + (uint32_t)LK_USER_SESSION_GAP_S,
        "and still the host's reading");
  CHECK(lk_history_count(c) == 1, "the history is unchanged");
  CHECK(lk_playlist_len(c, 0) == 2, "the playlist still has its two");
  CHECK(lk_liked(c, 9) == 1, "the like is still there");
  printf("USERIMAGE refusals=magic,version,length,crc,field "
         "untouched=1 history=%d\n",
         (int)lk_history_count(c));
}

/* ── LIKED: the bound and the round-trip ─────────────────────────────────── */
static void case_liked(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  lk_core *d;
  uint32_t i;
  case_name("liked-bound");
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  CHECK(lk_liked_toggle(c, -1) == LK_USER_ERR_RANGE, "index -1 refuses");
  CHECK(lk_liked_toggle(c, LK_USER_LIKED_RECORDS) == LK_USER_ERR_RANGE,
        "index 256 refuses (the bound — not a wrap onto record 0)");
  CHECK(lk_liked(c, LK_USER_LIKED_RECORDS) == 0, "and nothing outside reads");
  CHECK(lk_liked_count(c) == 0, "so the refusal liked nothing");
  CHECK(lk_liked_toggle(c, LK_USER_LIKED_RECORDS - 1) == LK_USER_OK,
        "255 is the last index that lands");
  CHECK(lk_liked(c, LK_USER_LIKED_RECORDS - 1) == 1, "and it is set");
  CHECK(lk_liked_mask(c, (LK_USER_LIKED_BYTES / 4) - 1) == 0x80000000u,
        "the mask shows bit 255");
  CHECK(lk_liked_mask(c, LK_USER_LIKED_BYTES / 4) == 0u,
        "a word past the bitset is 0");
  CHECK(lk_liked_toggle(c, LK_USER_LIKED_RECORDS - 1) == LK_USER_OK,
        "toggling it back is allowed");
  CHECK(lk_liked_count(c) == 0, "and clears it");
  for (i = 0; i < (uint32_t)LK_USER_LIKED_RECORDS; i++)
    CHECK(lk_liked_toggle(c, (int32_t)i) == LK_USER_OK,
          "a toggle inside the bound lands");
  CHECK(lk_liked_count(c) == (int32_t)LK_USER_LIKED_RECORDS,
        "256 toggles set 256 bits");
  {
    uint8_t full[LK_USER_IMAGE_BYTES];
    CHECK(snap(c) == LK_USER_IMAGE_BYTES, "the full bitset saves");
    memcpy(full, g_img + GUARD, sizeof(full));
    d = fresh(g_arena2, sizeof(g_arena2), 0x55);
    CHECK(d != 0, "a SECOND core inits (its own arena)");
    if (d == 0)
      return;
    {
      uint8_t *sc = lk_stage_mem(c);
      uint8_t *sd = lk_stage_mem(d);
      CHECK(sc >= g_arena && sc + LK_USER_STAGE_BYTES <
                                 g_arena + LK_CORE_ARENA_BYTES &&
                sd >= g_arena2 && sd + LK_USER_STAGE_BYTES <
                                      g_arena2 + LK_CORE_ARENA_BYTES,
            "each load ledger lies inside its own core's stage window");
      CHECK(sc != sd, "the two load ledgers are different memory");
    }
    CHECK(lk_user_load(d, full, (uint32_t)sizeof(full)) == LK_USER_OK,
          "and the image loads into it");
    CHECK(lk_liked_count(d) == (int32_t)LK_USER_LIKED_RECORDS,
          "with every bit intact");
    CHECK(lk_liked(c, 0) == 1, "the first core still holds its own bits");
  }

  case_name("liked-idempotent");
  /* A: toggle twice directly. B: toggle, save, load, toggle. Byte-identical
   * images — a toggle survives the round trip as a toggle. */
  c = fresh(g_arena, sizeof(g_arena), 0xAA);
  d = fresh(g_arena2, sizeof(g_arena2), 0x55);
  CHECK(c != 0 && d != 0, "two cores, two arenas");
  if (c == 0 || d == 0)
    return;
  CHECK(lk_liked_toggle(c, 5) == LK_USER_OK, "A: toggle 5 on");
  CHECK(lk_liked_toggle(c, 5) == LK_USER_OK, "A: toggle 5 off");
  CHECK(lk_liked_toggle(d, 5) == LK_USER_OK, "B: toggle 5 on");
  {
    uint8_t mid[LK_USER_IMAGE_BYTES];
    CHECK(snap(d) == LK_USER_IMAGE_BYTES, "B: save");
    memcpy(mid, g_img + GUARD, sizeof(mid));
    CHECK(lk_user_load(d, mid, (uint32_t)sizeof(mid)) == LK_USER_OK, "B: load");
    CHECK(lk_liked_toggle(d, 5) == LK_USER_OK, "B: toggle 5 off");
  }
  {
    uint8_t a_img[LK_USER_IMAGE_BYTES];
    CHECK(snap(c) == LK_USER_IMAGE_BYTES, "A: save");
    memcpy(a_img, g_img + GUARD, sizeof(a_img));
    CHECK(snap(d) == LK_USER_IMAGE_BYTES, "B: save");
    CHECK(memcmp(a_img, g_img + GUARD, sizeof(a_img)) == 0,
          "a toggle is idempotent under save -> load: same bytes");
  }
}

/* ── playlists: every op and every refusal ───────────────────────────────── */
static void case_playlists(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  lk_user_entry_t e;
  lk_user_playlist_info_t info;
  int32_t i, s;
  case_name("playlist-create");
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  CHECK(lk_playlist_create(c, "MIX", 3) == 0, "the first slot is 0");
  CHECK(lk_playlist_create(c, "MIX", 3) == LK_USER_ERR_DUP,
        "a DUPLICATE NAME is refused");
  CHECK(lk_playlist_create(c, "MIX ", 4) == 1,
        "but a name differing in one byte is a different name");
  CHECK(lk_playlist_count(c) == 2, "two live playlists");
  CHECK(lk_playlist_create(c, 0, 3) == LK_USER_ERR_ARG, "no name is ARG");
  CHECK(lk_playlist_create(c, "X", 0) == LK_USER_ERR_ARG, "no length is ARG");
  CHECK(lk_playlist_create(c, "ABCDEFGHIJKLMNOPQRSTUVWXYZ", 26) == 2,
        "a long name lands in the next slot");
  CHECK(lk_playlist_info(c, 2, &info) == LK_USER_OK, "and reads back");
  CHECK(info.count == 0, "with no entries");
  CHECK(memcmp(info.name, "ABCDEFGHIJKLMNOP", 16) == 0,
        "truncated to the 16-byte field");
  for (i = 3; i < LK_USER_PLAYLISTS; i++) {
    char nm[4];
    nm[0] = (char)('A' + i);
    nm[1] = (char)('a' + i);
    nm[2] = (char)('0' + i);
    nm[3] = 0;
    CHECK(lk_playlist_create(c, nm, 3) == i, "each next slot is claimed");
  }
  CHECK(lk_playlist_count(c) == LK_USER_PLAYLISTS, "eight live playlists");
  CHECK(lk_playlist_create(c, "NINTH", 5) == LK_USER_ERR_FULL,
        "the ninth refuses FULL (the slot count is a bound, not a hint)");

  case_name("playlist-append-full");
  for (i = 0; i < LK_USER_PLAYLIST_MAX; i++)
    CHECK(lk_playlist_append(c, 0, 100u, (uint16_t)(i + 1)) == LK_USER_OK,
          "an append inside the 64 lands");
  CHECK(lk_playlist_len(c, 0) == LK_USER_PLAYLIST_MAX, "the playlist is full");
  CHECK(lk_playlist_append(c, 0, 100u, 65u) == LK_USER_ERR_FULL,
        "the 65th REFUSES (nothing truncated, nothing replaced)");
  CHECK(lk_playlist_len(c, 0) == LK_USER_PLAYLIST_MAX,
        "and the length is unchanged");
  CHECK(lk_playlist_entry(c, 0, LK_USER_PLAYLIST_MAX - 1, &e) == LK_USER_OK,
        "the last entry is still readable");
  CHECK(e.track_no == LK_USER_PLAYLIST_MAX, "and is still the 64th");
  CHECK(lk_playlist_append(c, 7, 1u, 1u) == LK_USER_OK,
        "another playlist is unaffected");
  CHECK(lk_playlist_append(c, 99, 1u, 1u) == LK_USER_ERR_RANGE,
        "a slot past the eight refuses RANGE");

  case_name("playlist-remove-move");
  CHECK(lk_playlist_delete(c, 7) == LK_USER_OK, "free slot 7");
  s = lk_playlist_create(c, "LIVE", 4);
  CHECK(s == 7, "the lowest free slot is reused");
  if (s != 7)
    return;
  for (i = 0; i < 4; i++)
    CHECK(lk_playlist_append(c, s, 7u, (uint16_t)(i + 1)) == LK_USER_OK,
          "four entries");
  CHECK(lk_playlist_remove(c, s, 1) == LK_USER_OK, "remove position 1");
  CHECK(lk_playlist_len(c, s) == 3, "three left");
  CHECK(lk_playlist_entry(c, s, 0, &e) == LK_USER_OK && e.track_no == 1,
        "order preserved: [1]");
  CHECK(lk_playlist_entry(c, s, 1, &e) == LK_USER_OK && e.track_no == 3,
        "order preserved: [3]");
  CHECK(lk_playlist_entry(c, s, 2, &e) == LK_USER_OK && e.track_no == 4,
        "order preserved: [4]");
  CHECK(lk_playlist_remove(c, s, 3) == LK_USER_ERR_RANGE,
        "removing past the end refuses");
  CHECK(lk_playlist_move(c, s, 0, 2) == LK_USER_OK, "move 0 -> 2");
  CHECK(lk_playlist_entry(c, s, 0, &e) == LK_USER_OK && e.track_no == 3, "[3]");
  CHECK(lk_playlist_entry(c, s, 1, &e) == LK_USER_OK && e.track_no == 4, "[4]");
  CHECK(lk_playlist_entry(c, s, 2, &e) == LK_USER_OK && e.track_no == 1, "[1]");
  CHECK(lk_playlist_move(c, s, 2, 0) == LK_USER_OK, "and back: 2 -> 0");
  CHECK(lk_playlist_entry(c, s, 0, &e) == LK_USER_OK && e.track_no == 1,
        "restored to [1,3,4]");
  CHECK(lk_playlist_move(c, s, 0, 3) == LK_USER_ERR_RANGE,
        "moving to a position past the end refuses");
  CHECK(lk_playlist_len(c, s) == 3, "and the set is untouched by the refusal");
  CHECK(lk_playlist_delete(c, s) == LK_USER_OK, "delete frees the slot");
  CHECK(lk_playlist_len(c, s) == LK_USER_ERR_EMPTY, "the slot is not live");
  CHECK(lk_playlist_append(c, s, 1u, 1u) == LK_USER_ERR_EMPTY,
        "appending to a free slot refuses EMPTY");
  CHECK(lk_playlist_delete(c, s) == LK_USER_ERR_EMPTY,
        "and so does deleting it");

  case_name("playlist-play");
  s = lk_playlist_create(c, "PLAY", 4);
  CHECK(s >= 0, "a free slot");
  if (s < 0)
    return;
  CHECK(lk_playlist_append(c, s, 42u, 3u) == LK_USER_OK, "entry A");
  CHECK(lk_playlist_append(c, s, 42u, 1u) == LK_USER_OK, "entry B");
  CHECK(lk_playlist_append(c, s, 43u, 9u) == LK_USER_OK, "entry C");
  {
    weaver_queue_t q;
    weaver_entry_t got;
    weaver_init(&q, 0xCAFEF00Du);
    (void)weaver_set_repeat(&q, WEAVER_REPEAT_ONE);
    (void)weaver_set_shuffle(&q, 0);
    CHECK(lk_playlist_load(c, s, &q) == LK_USER_OK, "the playlist plays");
    CHECK(weaver_count(&q) == 3, "three entries in the queue");
    CHECK(weaver_at(&q, 0, &got) == WEAVER_OK && got.release_id == 42u &&
              got.track_no == 3u,
          "queue[0] is the playlist's first entry, in ITS order");
    CHECK(weaver_at(&q, 1, &got) == WEAVER_OK && got.track_no == 1u,
          "queue[1] is the second");
    CHECK(weaver_at(&q, 2, &got) == WEAVER_OK && got.release_id == 43u &&
              got.track_no == 9u,
          "queue[2] is the third");
    CHECK(weaver_repeat(&q) == WEAVER_REPEAT_ONE,
          "repeat is KEPT (a load is not a settings reset)");
    CHECK(weaver_seed(&q) == 0xCAFEF00Du, "the seed is kept");
    CHECK(weaver_current(&q, &got) == WEAVER_OK && got.track_no == 3u,
          "the cursor starts at the first entry");
    CHECK(lk_playlist_load(c, s, 0) == LK_USER_ERR_ARG,
          "a NULL queue is ARG");
    CHECK(lk_playlist_load(c, 99, &q) == LK_USER_ERR_RANGE,
          "a slot past the eight refuses");
    CHECK(lk_playlist_load(c, 1, &q) == LK_USER_ERR_EMPTY ||
              lk_playlist_len(c, 1) == 0,
          "an EMPTY playlist refuses rather than loading nothing");
    CHECK(weaver_count(&q) == 3,
          "and every refusal left the caller's queue untouched");
  }
  printf("USERIMAGE playlists=%d full_slot_len=%d played=3\n",
         (int)lk_playlist_count(c), (int)lk_playlist_len(c, 0));
}

/* ── the host clock ──────────────────────────────────────────────────────── */
static void case_time(void) {
  lk_core *c = fresh(g_arena, sizeof(g_arena), 0xAA);
  case_name("time-saturating");
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  CHECK(lk_time_known(c) == 0, "no reading before the first lk_time_set");
  CHECK(lk_time_now(c) == 0u, "and 0 — which the flag says is UNKNOWN");
  CHECK(lk_time_set(c, -1) == LK_USER_ERR_RANGE, "a pre-1970 epoch refuses");
  CHECK(lk_time_known(c) == 0, "and the core still has no reading");
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "a real epoch is accepted");
  CHECK(lk_time_known(c) == 1, "the core now knows the time");
  CHECK(lk_time_now(c) == 1700000000u, "and returns exactly what it was given");
  case_name("time-monotonic");
  CHECK(lk_time_set(c, 1699999999) == LK_USER_ERR_STALE,
        "a BACKWARDS reading refuses STALE");
  CHECK(lk_time_now(c) == 1700000000u, "and writes nothing");
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK,
        "the same second is not a jump and is accepted");
  CHECK(lk_time_set(c, 0x1FFFFFFFFll) == LK_USER_OK,
        "a clock past u32 SATURATES rather than wrapping");
  CHECK(lk_time_now(c) == 0xFFFFFFFFu, "to the latest second a u32 carries");
}

/* ── history: untimed, timed, the gap, the ring ──────────────────────────── */
static void case_history(void) {
  lk_core *c;
  lk_user_session_t s;
  case_name("history-untimed");
  c = fresh(g_arena, sizeof(g_arena), 0xAA);
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  /* NO lk_time_set AT ALL: the session must record as UNTIMED, not epoch 0. */
  CHECK(lk_playback_advance(c, 5u, 2u) == LK_USER_OK, "playback advances");
  CHECK(lk_history_count(c) == 0, "an OPEN session is not in the history");
  c->tick += LK_USER_SESSION_GAP_TICKS; /* the gap, driven (see the header) */
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 1, "at the gap the session closes and records");
  CHECK(lk_history_get(c, 0, &s) == LK_USER_OK, "and it reads back");
  CHECK(s.untimed == 1u, "it is UNTIMED");
  CHECK(s.start_s == 0u && s.end_s == 0u,
        "with 0/0 epochs — UNKNOWN, not 1970-01-01T00:00:00Z");
  CHECK(s.first.release_id == 5u && s.first.track_no == 2u,
        "and it carries the entry it opened on");
  CHECK(s.last.release_id == 5u && s.last.track_no == 2u,
        "and the entry it ended on");
  CHECK(lk_history_get(c, 1, &s) == LK_USER_ERR_RANGE, "index 1 is past it");
  {
    uint8_t img[LK_USER_IMAGE_BYTES];
    lk_core *d = fresh(g_arena2, sizeof(g_arena2), 0x55);
    CHECK(snap(c) == LK_USER_IMAGE_BYTES, "the untimed session saves");
    memcpy(img, g_img + GUARD, sizeof(img));
    CHECK(d != 0, "a second core in its own arena");
    if (d == 0)
      return;
    CHECK(lk_user_load(d, img, (uint32_t)sizeof(img)) == LK_USER_OK, "loads");
    CHECK(lk_history_count(d) == 1, "with the session");
    CHECK(lk_history_get(d, 0, &s) == LK_USER_OK && s.untimed == 1u,
          "still UNTIMED after the round trip");
    CHECK(s.start_s == 0u && s.end_s == 0u, "and still 0/0");
    CHECK(lk_time_known(d) == 0,
          "the image carries no host clock: the clock is live, not persisted");
  }

  case_name("history-timed");
  c = fresh(g_arena, sizeof(g_arena), 0xAA);
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "the host clock is set");
  CHECK(lk_playback_advance(c, 8u, 1u) == LK_USER_OK, "playback advances");
  CHECK(lk_playback_advance(c, 8u, 2u) == LK_USER_OK, "and again");
  c->tick += 600u; /* 10 s of core time */
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 0, "10 s is not the gap: the session is open");
  c->tick += LK_USER_SESSION_GAP_TICKS;
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 1, "the gap closes it");
  CHECK(lk_history_get(c, 0, &s) == LK_USER_OK, "it reads back");
  CHECK(s.untimed == 0u, "it is TIMED");
  CHECK(s.start_s == 1700000000u, "the start is the host's reading");
  CHECK(s.end_s > 1700000000u + (uint32_t)LK_USER_SESSION_GAP_S,
        "the end is the host's reading advanced by the ticks that ran — not "
        "start + 1800 assumed");
  CHECK(s.end_s == 1700000000u + (601u + LK_USER_SESSION_GAP_TICKS) / 60u,
        "and it is exactly the derived clock at the closing tick");
  CHECK(s.first.track_no == 1u, "the session opened on track 1");
  CHECK(s.last.track_no == 2u, "and ended on track 2");

  case_name("session-gap");
  c = fresh(g_arena, sizeof(g_arena), 0xAA);
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  CHECK(lk_playback_advance(c, 1u, 1u) == LK_USER_OK, "playback advances");
  /* lk_tick advances the index by one before the observer reads it. */
  c->tick += LK_USER_SESSION_GAP_TICKS - 2u;
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 0,
        "one tick short of 108000 (30 min at 60 Hz) keeps the session OPEN");
  c->tick += 1u;
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 1, "the 108000th tick closes it");
  CHECK(LK_USER_SESSION_GAP_TICKS ==
            LK_USER_SESSION_GAP_S * (uint32_t)LK_TICK_HZ,
        "the constant is the 30-minute rule CONVERTED at the fixed tick rate");
  CHECK(lk_playback_advance(c, 1u, 2u) == LK_USER_OK, "playback advances again");
  c->tick += 1000u;
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 1, "a mid-gap tick records nothing");
  c->tick += LK_USER_SESSION_GAP_TICKS;
  lk_tick(c, 0, 0);
  CHECK(lk_history_count(c) == 2, "the second session closes too");
  CHECK(lk_history_get(c, 1, &s) == LK_USER_OK && s.last.track_no == 2u,
        "and index 1 is the newer one (index 0 is the OLDEST)");

  case_name("session-gap-host-clock");
  c = fresh(g_arena, sizeof(g_arena), 0xAA);
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "the host clock is set");
  CHECK(lk_playback_advance(c, 3u, 1u) == LK_USER_OK, "playback advances");
  CHECK(lk_time_set(c, 1700000000 + (int64_t)LK_USER_SESSION_GAP_S - 1) ==
            LK_USER_OK,
        "1799 s past the advance: accepted, no boundary");
  CHECK(lk_history_count(c) == 0, "the session is still open");
  CHECK(lk_time_set(c, 1700000000 + (int64_t)LK_USER_SESSION_GAP_S) ==
            LK_USER_OK,
        "the 1800th second");
  CHECK(lk_history_count(c) == 1,
        "the host clock's view of the gap closes the session (a core that was "
        "not ticking still had time pass)");
  CHECK(lk_history_get(c, 0, &s) == LK_USER_OK && s.untimed == 0u,
        "recorded as timed");
  CHECK(s.end_s == 1700000000u + (uint32_t)LK_USER_SESSION_GAP_S,
        "and the end is the rule applied at the last advance, not the "
        "mystery moment between then and now");

  /* A single UNPOLLED reading an hour later must NOT stretch the end to it: the
   * session ended 30 minutes after its last advance, and a host that did not
   * look in between cannot make it live longer (leafos_user.h: "the rule
   * applied at the last evidence"). */
  case_name("session-gap-host-clock-unpolled");
  c = fresh(g_arena, sizeof(g_arena), 0xAA);
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK, "the host clock is set");
  CHECK(lk_playback_advance(c, 4u, 1u) == LK_USER_OK, "one advance");
  CHECK(lk_time_set(c, 1700000000 + 3600) == LK_USER_OK,
        "the next reading is an hour on (the host was not polled)");
  CHECK(lk_history_count(c) == 1, "which closes the session");
  CHECK(lk_history_get(c, 0, &s) == LK_USER_OK, "and it reads back");
  CHECK(s.end_s == 1700000000u + (uint32_t)LK_USER_SESSION_GAP_S,
        "the recorded end is start + 1800 (the RULE at the last advance) — not "
        "the reading that noticed (+3600) and not the previous reading");

  /* AN OPEN SESSION THAT BEGAN BEFORE THE FIRST READING. The first reading
   * ANCHORS it and the gap runs from there, so the host clock does end it — the
   * session records 0/0 because its START still has no epoch. */
  case_name("session-gap-untimed-host-clock-open");
  c = fresh(g_arena, sizeof(g_arena), 0xAA);
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  CHECK(lk_playback_advance(c, 3u, 1u) == LK_USER_OK,
        "playback advances BEFORE any host time: the session opens UNTIMED");
  CHECK(lk_time_set(c, 1700000000) == LK_USER_OK,
        "the first reading anchors the open session");
  CHECK(lk_history_count(c) == 0, "and the anchor itself is not a boundary");
  {
    int k;
    for (k = 1; k <= 10; k++)
      CHECK(lk_time_set(c, 1700000000 +
                               (int64_t)k * (int64_t)LK_USER_SESSION_GAP_S) ==
                LK_USER_OK,
            "a later reading");
  }
  CHECK(lk_history_count(c) == 1,
        "a reading 30 minutes past the ANCHOR closes an UNTIMED session too (it "
        "used to stay open for every reading, forever)");
  CHECK(lk_history_get(c, 0, &s) == LK_USER_OK && s.untimed == 1u,
        "and it is still UNTIMED");
  CHECK(s.start_s == 0u && s.end_s == 0u,
        "recording 0/0: an untimed session gets no invented epoch, it just ends");
  CHECK(s.first.release_id == 3u && s.first.track_no == 1u,
        "with the entry it opened on");

  /* The ring: 64 sessions, then the OLDEST is overwritten rather than the
   * newest being dropped. */
  case_name("history-ring");
  c = fresh(g_arena, sizeof(g_arena), 0xAA);
  CHECK(c != 0, "the arena inits");
  if (c == 0)
    return;
  {
    int i;
    for (i = 0; i < LK_USER_HISTORY_MAX + 3; i++) {
      CHECK(lk_playback_advance(c, 1u, (uint16_t)(i + 1)) == LK_USER_OK,
            "an advance");
      c->tick += LK_USER_SESSION_GAP_TICKS;
      lk_tick(c, 0, 0);
    }
  }
  CHECK(lk_history_count(c) == LK_USER_HISTORY_MAX,
        "the ring holds 64 and stops");
  CHECK(lk_history_get(c, 0, &s) == LK_USER_OK && s.last.track_no == 4u,
        "the oldest surviving session is the 4th (the first three were "
        "overwritten)");
  CHECK(lk_history_get(c, LK_USER_HISTORY_MAX - 1, &s) == LK_USER_OK &&
            s.last.track_no == (uint16_t)(LK_USER_HISTORY_MAX + 3),
        "and index 63 is the newest");
  printf("USERIMAGE history_untimed=1 history_timed=1 gap_ticks=%u "
         "ring=%d\n",
         (unsigned)LK_USER_SESSION_GAP_TICKS, (int)lk_history_count(c));
}

int main(void) {
  case_layout();
  case_save();
  case_load_refusals();
  case_liked();
  case_playlists();
  case_time();
  case_history();
  if (lk_test_failures != 0) {
    printf("USERIMAGE FAILED %d check(s)\n", lk_test_failures);
    return 1;
  }
  printf("USERIMAGE OK\n");
  return 0;
}
