/* test_catalog_mount.c — host test for src/catalog_mount.c.
 *
 * Two devices, one mount: a RAM fake bound through the vtable (with a byte
 * counter, so "bounded reads" is a measurement and not a claim) and the real
 * seeded pack committed as tests/host/fixtures/catalog.seed.pack.
 *
 * The pack is pica's seeded 16-release / 165-record image, packed elsewhere by
 * pica's packer. This repo never generates one; it is committed DATA, like
 * tests/vectors/kdp_v2_core.hex, so the mount is tested against the wire and
 * not against a re-implementation of it.
 *
 * Pinned image (see docs/CATALOG.md "Provenance and ordering"): 1,103,671 B,
 * sha256 1224dbc812bcdc496295d8f5ebd610d9859b05f78d711662bb8afdb636a91277.
 * This is pica's seeded pack from the ART AMENDMENT working tree, not pica's
 * committed pack (364,241 B, sha256 a1623ba1...4570, no art section). The size
 * check below is the pin: a swapped fixture fails here instead of quietly
 * changing what the reported counts mean.
 *
 * SECOND FIXTURE (section 8): tests/host/fixtures/catalog.audio.pack, a verbatim
 * copy of pica's current pack — 676,888 B, sha256 6d614fa0...5488, 10 releases /
 * 10 records, and ten NON-ZERO audio asset ids in both the core and the AUDIO
 * frame. The two fixtures exist because they exercise different branches:
 * the frozen golden has no AUDIO frame at all (codec NONE, audio_asset 0 — the
 * "refuse playback, nothing was provisioned" branch), and the audio pack is the
 * catalogue that actually ships (id -> bytes resolves). Neither is a live
 * catalogue: the device reads /catalog.pica, these are host-only.
 */
#include "catalog_mount.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the RAM fake: the V1 kin_flash_io_t shape, read/capacity only ---- */

typedef struct ram_dev {
  uint8_t *base;
  uint32_t size;
  uint32_t bytes_read;
  uint32_t read_calls;
} ram_dev_t;

static int ram_read(void *ctx, uint32_t addr, uint8_t *out, uint32_t len) {
  ram_dev_t *dev = (ram_dev_t *)ctx;
  if (dev == NULL) {
    return -1;
  }
  if (out == NULL && len != 0u) {
    return -1;
  }
  if (addr > dev->size || len > dev->size - addr) {
    return -1; /* the device refuses an out-of-range read, like flash does */
  }
  if (len != 0u) {
    memcpy(out, dev->base + addr, (size_t)len);
  }
  dev->bytes_read += len;
  dev->read_calls++;
  return 0;
}

static uint32_t ram_capacity(void *ctx) {
  const ram_dev_t *dev = (const ram_dev_t *)ctx;
  return (dev == NULL) ? 0u : dev->size;
}

static kin_catalog_io_t ram_io(ram_dev_t *dev) {
  kin_catalog_io_t io;
  io.read = ram_read;
  io.capacity = ram_capacity;
  io.ctx = dev;
  return io;
}

/* ---- tiny assertion harness (no framework, no globals to leak) ---- */

static int g_failures;
static int g_checks;

static void check(int cond, const char *what) {
  g_checks++;
  if (cond == 0) {
    g_failures++;
    printf("catalog_mount: FAIL %s\n", what);
  }
}

static void check_status(int got, int want, const char *what) {
  g_checks++;
  if (got != want) {
    g_failures++;
    printf("catalog_mount: FAIL %s (got %s, want %s)\n", what,
           kin_catalog_status_name(got), kin_catalog_status_name(want));
  }
}

static void check_text(const uint8_t *got, uint32_t got_len, const char *want,
                       const char *what) {
  size_t want_len = strlen(want);
  g_checks++;
  if ((size_t)got_len != want_len || memcmp(got, want, want_len) != 0) {
    g_failures++;
    printf("catalog_mount: FAIL %s (got \"%.*s\", want \"%s\")\n", what,
           (int)got_len, (const char *)got, want);
  }
}

/* ---- the AUDIO frame, read by the test (FORMAT_V2.md §6, §7.6) ----
 *
 * The mount exposes where a record lives (window/window_end) and not its
 * frames: a frame walk belongs to whoever needs a frame. Reading it here, off
 * the pack bytes, is what makes "this image declares audio" a measurement of
 * the fixture rather than a claim borrowed from docs/CATALOG.md. */

static uint16_t le16(const uint8_t *p) {
  return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/* What one record says about its audio. `has_frame` 0 and every other field 0
 * is the pre-audio state: no AUDIO frame, so codec NONE (AUDIO.md §4). */
typedef struct rec_audio {
  uint32_t core_asset;  /* core +30 */
  uint32_t frame_asset; /* AUDIO payload +6 */
  uint32_t sample_rate; /* AUDIO payload +2 */
  uint16_t frames;
  uint8_t codec;    /* 0 NONE, 1 MP3 */
  uint8_t channels; /* 1 mono, 2 stereo */
  int has_frame;
} rec_audio_t;

static void record_audio(const uint8_t *img, const kin_catalog_t *cat,
                        rec_audio_t *out) {
  uint32_t at;
  uint16_t i;
  memset(out, 0, sizeof(*out));
  if (cat->window_end <= cat->window ||
      cat->window_end - cat->window < 36u) {
    return; /* no resolved record: report the pre-audio state */
  }
  out->core_asset = le32(img + cat->window + 30u);
  out->frames = le16(img + cat->window + 34u);
  at = cat->window + 36u;
  for (i = 0u; i < out->frames; i++) {
    uint16_t id;
    uint16_t size;
    if (at + 4u > cat->window_end) {
      return;
    }
    id = le16(img + at);
    size = le16(img + at + 2u);
    if (at + 4u + size > cat->window_end) {
      return; /* a frame that does not fit its record: stop, do not clamp */
    }
    if (id == 0x000Au && size == 10u) {
      out->has_frame = 1;
      out->codec = img[at + 4u];
      out->channels = img[at + 5u];
      out->sample_rate = le32(img + at + 6u);
      out->frame_asset = le32(img + at + 10u);
    }
    at += 4u + (uint32_t)size;
  }
}

/* ---- fixture loading (host-only: this test is allowed a heap) ---- */

static uint8_t *load_file(const char *path, uint32_t *size_out) {
  FILE *f = fopen(path, "rb");
  long n;
  uint8_t *buf;
  if (f == NULL) {
    fprintf(stderr, "catalog_mount: cannot open fixture %s\n", path);
    exit(2);
  }
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    exit(2);
  }
  n = ftell(f);
  if (n <= 0) {
    fclose(f);
    exit(2);
  }
  rewind(f);
  buf = (uint8_t *)malloc((size_t)n);
  if (buf == NULL) {
    fclose(f);
    exit(2);
  }
  if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
    fclose(f);
    exit(2);
  }
  fclose(f);
  *size_out = (uint32_t)n;
  return buf;
}

/* A mount that was refused must expose nothing: no record reachable, no
 * count, no offsets that would let a later call walk the section. */
static void check_refused_exposes_nothing(kin_catalog_t *cat,
                                          const char *what) {
  kin_catalog_row_t row;
  uint8_t title[8];
  uint8_t line[8];
  char label[96];
  memset(&row, 0, sizeof(row));
  row.title = title;
  row.title_cap = (uint32_t)sizeof(title);
  row.line = line;
  row.line_cap = (uint32_t)sizeof(line);
  snprintf(label, sizeof(label), "%s: first_row refuses", what);
  check_status(kin_catalog_first_row(cat, &row), KIN_CATALOG_ERR_UNMOUNTED,
               label);
  snprintf(label, sizeof(label), "%s: record_count is 0", what);
  check(cat->record_count == 0u, label);
  snprintf(label, sizeof(label), "%s: records_off is 0", what);
  check(cat->records_off == 0u, label);
  snprintf(label, sizeof(label), "%s: window is 0", what);
  check(cat->window == 0u && cat->window_end == 0u, label);
}

int main(void) {
  uint8_t *pack;
  uint32_t pack_size;
  ram_dev_t dev;
  kin_catalog_t cat;
  kin_catalog_row_t row;
  uint8_t title[64];
  uint8_t line[64];
  uint8_t save;

  pack = load_file(CATALOG_SEED_PACK_PATH, &pack_size);
  printf("catalog_mount: fixture %s, %" PRIu32 " bytes\n",
         CATALOG_SEED_PACK_PATH, pack_size);
  check(pack_size == 1103671u,
        "fixture is the pinned seeded pack (1,103,671 B, sha256 1224dbc8...)");
  printf("catalog_mount: pinned image sha256 "
         "1224dbc812bcdc496295d8f5ebd610d9859b05f78d711662bb8afdb636a91277\n");

  dev.base = pack;
  dev.size = pack_size;
  dev.bytes_read = 0;
  dev.read_calls = 0;

  /* ---- 1. mount the seeded pack and report what it holds ---- */
  check_status(kin_catalog_mount(ram_io(&dev), 0u, &cat), KIN_CATALOG_OK,
               "mount seeded pack");
  printf("catalog_mount: mounted records=%" PRIu32 " strings=%" PRIu32
         " vocab=%u roles=%u art=%" PRIu32 " total=%" PRIu32 "\n",
         cat.record_count, cat.string_count, (unsigned)cat.vocab_count,
         (unsigned)cat.role_count, cat.art_count, cat.total_size);
  check(cat.record_count == 165u, "165 records");
  check(cat.string_count == 261u, "261 strings");
  check(cat.vocab_count == 29u, "29 vocabulary entries");
  check(cat.role_count == 2u, "2 credit roles");
  check(cat.art_count == 16u, "16 release art entries (one per release)");
  check(cat.total_size == 1103671u, "image size from the header");
  check(cat.records_bytes == 16508u, "record section is 16,508 bytes");
  check(cat.art_off > cat.strings_off && cat.art_off < cat.records_off,
        "art table sits in the gap before the records");

  /* The mount is offsets, not bytes: a 1 MiB image costs a struct. */
  printf("catalog_mount: mount state = %u bytes for a %" PRIu32
         "-byte pack\n",
         (unsigned)sizeof(kin_catalog_t), pack_size);
  check(sizeof(kin_catalog_t) < 128u, "mount state is a handful of offsets");

  /* ---- 2. the first record's fixed core, through the vtable ---- */
  memset(&row, 0, sizeof(row));
  row.title = title;
  row.title_cap = (uint32_t)sizeof(title);
  row.line = line;
  row.line_cap = (uint32_t)sizeof(line);
  check_status(kin_catalog_first_row(&cat, &row), KIN_CATALOG_OK,
               "first row");
  printf("catalog_mount: row[0] id=%" PRIu32 " track=%u duration=%" PRIu32
         " album=%" PRIu32 " title=\"%.*s\" line=\"%.*s\"\n",
         row.id, (unsigned)row.track_no, row.duration_s, row.album_id,
         (int)row.title_len, (const char *)title, (int)row.line_len,
         (const char *)line);
  check(row.id == 1u, "record 0 id is 1");
  check(row.track_no == 1u, "record 0 track number is 1");
  check(row.duration_s == 459u, "record 0 duration is 459 s");
  check(row.album_id == 1u, "record 0 album id is 1");
  check_text(title, row.title_len, "Part I - Acknowledgement",
             "record 0 title");
  /* The line is the FOLD, not the canonical bytes: lowercase ASCII. */
  check_text(line, row.line_len, "john coltrane", "record 0 folded line");
  check(cat.window == cat.records_off, "window is the first record's offset");
  check(cat.window_end > cat.window, "window has a non-zero extent");

  /* ---- 3. enumerate: the first three titles ---- */
  {
    uint32_t i;
    for (i = 1u; i < 3u; i++) {
      memset(&row, 0, sizeof(row));
      row.title = title;
      row.title_cap = (uint32_t)sizeof(title);
      row.line = line;
      row.line_cap = (uint32_t)sizeof(line);
      check_status(kin_catalog_row_at(&cat, i, &row), KIN_CATALOG_OK,
                   "row walk");
      printf("catalog_mount: row[%" PRIu32 "] id=%" PRIu32 " track=%u"
             " title=\"%.*s\" line=\"%.*s\"\n",
             i, row.id, (unsigned)row.track_no, (int)row.title_len,
             (const char *)title, (int)row.line_len, (const char *)line);
      if (i == 1u) {
        check_text(title, row.title_len, "Part II - Resolution", "row 1 title");
        check(row.track_no == 2u, "row 1 track number is 2");
      }
      if (i == 2u) {
        check_text(title, row.title_len,
                   "Part III - Pursuance / Part IV - Psalm", "row 2 title");
        check(row.track_no == 3u, "row 2 track number is 3");
      }
    }
  }

  /* ---- 3b. the frozen golden's audio branch: pre-audio, and refused ----
   *
   * This is the branch a device is in before kin_provision.py runs, and it is
   * the reason the seed pack is kept: the refusal is tested against a real
   * image. Measured, not assumed: the golden carries NO AUDIO frame at all, so
   * the state is codec NONE (AUDIO.md §4), not "MP3 with asset 0" — and the
   * core's audio_asset is 0 in every record, which is the id-0 refusal. */
  {
    uint32_t with_frame = 0u;
    uint32_t declares_audio = 0u;
    uint32_t i;
    for (i = 0u; i < cat.record_count; i++) {
      rec_audio_t ra;
      memset(&row, 0, sizeof(row));
      row.title = title;
      row.title_cap = (uint32_t)sizeof(title);
      row.line = line;
      row.line_cap = (uint32_t)sizeof(line);
      check_status(kin_catalog_row_at(&cat, i, &row), KIN_CATALOG_OK,
                   "census row walk");
      record_audio(pack, &cat, &ra);
      if (ra.has_frame != 0) {
        with_frame++;
      }
      if (ra.core_asset != 0u) {
        declares_audio++;
      }
    }
    printf("catalog_mount: seed pack audio census: %" PRIu32 " of %" PRIu32
           " records carry an AUDIO frame, %" PRIu32
           " declare a non-zero audio id\n",
           with_frame, cat.record_count, declares_audio);
    check(with_frame == 0u,
          "no record in the frozen golden carries an AUDIO frame (codec NONE)");
    check(declares_audio == 0u,
          "every record's core audio_asset is 0: the pre-provisioning refusal");
  }

  /* ---- 4. bounded reads: the mount never pulls the pack into RAM ---- */
  dev.bytes_read = 0;
  dev.read_calls = 0;
  check_status(kin_catalog_mount(ram_io(&dev), 0u, &cat), KIN_CATALOG_OK,
               "re-mount for the byte count");
  memset(&row, 0, sizeof(row));
  row.title = title;
  row.title_cap = (uint32_t)sizeof(title);
  row.line = line;
  row.line_cap = (uint32_t)sizeof(line);
  check_status(kin_catalog_first_row(&cat, &row), KIN_CATALOG_OK,
               "first row for the byte count");
  printf("catalog_mount: mount+first_row read %" PRIu32 " of %" PRIu32
         " bytes in %" PRIu32 " vtable calls\n",
         dev.bytes_read, pack_size, dev.read_calls);
  check(dev.bytes_read < 4096u,
        "mount+first_row reads fewer than 4 KiB of a 1.05 MiB pack");
  check(dev.bytes_read < pack_size / 100u,
        "mount+first_row reads under 1% of the pack");

  /* ---- 5. refusals: each named, and nothing reachable afterwards ---- */
  save = pack[0];
  pack[0] = (uint8_t)'X';
  check_status(kin_catalog_mount(ram_io(&dev), 0u, &cat),
               KIN_CATALOG_ERR_MAGIC, "wrong magic is refused");
  printf("catalog_mount: refusal wrong magic -> %s\n",
         kin_catalog_status_name(KIN_CATALOG_ERR_MAGIC));
  check_refused_exposes_nothing(&cat, "wrong magic");
  pack[0] = save;

  save = pack[4];
  pack[4] = (uint8_t)3; /* version 3: a future pack this reader must refuse */
  check_status(kin_catalog_mount(ram_io(&dev), 0u, &cat),
               KIN_CATALOG_ERR_VERSION, "bad version is refused");
  printf("catalog_mount: refusal bad version -> %s\n",
         kin_catalog_status_name(KIN_CATALOG_ERR_VERSION));
  check_refused_exposes_nothing(&cat, "bad version");
  pack[4] = save;

  save = pack[45]; /* header CRC covers [0, 44); byte 45 is inside it */
  pack[45] = (uint8_t)(save ^ 0xFFu);
  check_status(kin_catalog_mount(ram_io(&dev), 0u, &cat), KIN_CATALOG_ERR_CRC,
               "header CRC mismatch is refused");
  printf("catalog_mount: refusal header CRC -> %s\n",
         kin_catalog_status_name(KIN_CATALOG_ERR_CRC));
  check_refused_exposes_nothing(&cat, "header CRC");
  pack[45] = save;

  /* A device too short to hold even a header, and one that stops one byte
   * before the image ends: both are truncation, not a parse error. */
  dev.size = 40u;
  check_status(kin_catalog_mount(ram_io(&dev), 0u, &cat),
               KIN_CATALOG_ERR_TRUNCATED, "device shorter than a header");
  printf("catalog_mount: refusal truncated (capacity 40) -> %s\n",
         kin_catalog_status_name(KIN_CATALOG_ERR_TRUNCATED));
  check_refused_exposes_nothing(&cat, "truncated device");
  dev.size = pack_size - 1u;
  check_status(kin_catalog_mount(ram_io(&dev), 0u, &cat),
               KIN_CATALOG_ERR_TRUNCATED, "device one byte short of the image");
  printf("catalog_mount: refusal truncated (capacity %" PRIu32 ") -> %s\n",
         dev.size, kin_catalog_status_name(KIN_CATALOG_ERR_TRUNCATED));
  check_refused_exposes_nothing(&cat, "truncated image");
  dev.size = pack_size;

  /* A vtable that cannot read is a programming error, not a corrupt pack. */
  {
    kin_catalog_io_t bad = ram_io(&dev);
    bad.read = NULL;
    check_status(kin_catalog_mount(bad, 0u, &cat), KIN_CATALOG_ERR_ARG,
                 "vtable without read is refused");
    check_refused_exposes_nothing(&cat, "no read");
  }

  /* ---- 6. argument and bounds discipline on a mounted pack ---- */
  check_status(kin_catalog_mount(ram_io(&dev), 0u, &cat), KIN_CATALOG_OK,
               "re-mount for the argument checks");
  memset(&row, 0, sizeof(row));
  row.title = title;
  row.title_cap = (uint32_t)sizeof(title);
  row.line = line;
  row.line_cap = (uint32_t)sizeof(line);
  check_status(kin_catalog_row_at(&cat, cat.record_count, &row),
               KIN_CATALOG_ERR_MISSING, "row past the end is missing");
  check_status(kin_catalog_row_at(&cat, 0u, NULL), KIN_CATALOG_ERR_ARG,
               "NULL row is an argument error");

  /* A title buffer one byte too small: named refusal, not a truncated string. */
  memset(title, 0xAA, sizeof(title));
  memset(&row, 0, sizeof(row));
  row.title = title;
  row.title_cap = 4u;
  row.line = line;
  row.line_cap = (uint32_t)sizeof(line);
  check_status(kin_catalog_first_row(&cat, &row), KIN_CATALOG_ERR_SMALL,
               "short title buffer is refused");
  check(row.title_len == 24u, "refusal still reports the needed title length");
  check(title[0] == 0xAAu && title[4] == 0xAAu,
        "short title buffer was not partially written");

  /* Length query: NULL buffer, zero cap. */
  {
    uint32_t need = 0u;
    check_status(kin_catalog_string_at(&cat, 1u, KIN_CATALOG_STRING_FOLD, NULL,
                                       0u, &need),
                 KIN_CATALOG_ERR_SMALL, "length query is a named refusal");
    check(need == 13u, "folded line \"john coltrane\" is 13 bytes");
    check_status(kin_catalog_string_at(&cat, cat.string_count,
                                       KIN_CATALOG_STRING_FOLD, line,
                                       (uint32_t)sizeof(line), &need),
                 KIN_CATALOG_ERR_MISSING, "string past the table is missing");
  }

  /* ---- 7. the same pack, mounted at a non-zero device offset ---- */
  {
    uint8_t *offset_pack = (uint8_t *)calloc((size_t)pack_size + 4096u, 1u);
    ram_dev_t offset_dev;
    if (offset_pack == NULL) {
      printf("catalog_mount: FAIL could not allocate the offset pack\n");
      g_failures++;
    } else {
      memcpy(offset_pack + 4096, pack, (size_t)pack_size);
      offset_dev.base = offset_pack;
      offset_dev.size = pack_size + 4096u;
      offset_dev.bytes_read = 0;
      offset_dev.read_calls = 0;
      check_status(kin_catalog_mount(ram_io(&offset_dev), 4096u, &cat),
                   KIN_CATALOG_OK, "mount at base 4096");
      printf("catalog_mount: mount at base=4096 records=%" PRIu32
             " art=%" PRIu32 "\n",
             cat.record_count, cat.art_count);
      check(cat.record_count == 165u, "offset mount finds 165 records");
      check(cat.base == 4096u, "offset mount records its base");
      /* Section 6 left `row` pointing at a 4-byte title buffer on purpose. */
      memset(&row, 0, sizeof(row));
      row.title = title;
      row.title_cap = (uint32_t)sizeof(title);
      row.line = line;
      row.line_cap = (uint32_t)sizeof(line);
      check_status(kin_catalog_first_row(&cat, &row), KIN_CATALOG_OK,
                   "offset mount first row");
      check_text(title, row.title_len, "Part I - Acknowledgement",
                 "offset mount record 0 title");
      free(offset_pack);
    }
  }

  /* ---- 8. the second fixture: the audio-carrying pack ----
   *
   * A verbatim copy of pica's current pack, committed next to the frozen
   * golden. Same reader, different image: this one declares a non-zero audio
   * asset id on every record, which is the catalogue that actually ships and
   * the one an id-to-bytes test has to be run against. */
  {
    uint8_t *audio_pack;
    uint32_t audio_size = 0u;
    ram_dev_t audio_dev;
    kin_catalog_t acat;
    uint32_t ids[10];
    uint32_t i;
    uint32_t with_frame = 0u;
    uint32_t non_zero = 0u;
    uint32_t agree = 0u;
    uint32_t mp3_stereo = 0u;

    audio_pack = load_file(CATALOG_AUDIO_PACK_PATH, &audio_size);
    printf("catalog_mount: audio fixture %s, %" PRIu32 " bytes\n",
           CATALOG_AUDIO_PACK_PATH, audio_size);
    check(audio_size == 676888u,
          "audio fixture is the pinned pack (676,888 B, sha256 6d614fa0...)");
    printf("catalog_mount: pinned audio image sha256 "
           "6d614fa0013e71f17923197dd34d224413d56566c8334e3c79d8cba0c6745488\n");

    audio_dev.base = audio_pack;
    audio_dev.size = audio_size;
    audio_dev.bytes_read = 0;
    audio_dev.read_calls = 0;
    check_status(kin_catalog_mount(ram_io(&audio_dev), 0u, &acat),
                 KIN_CATALOG_OK, "mount the audio fixture");
    printf("catalog_mount: audio pack records=%" PRIu32 " strings=%" PRIu32
           " vocab=%u roles=%u art=%" PRIu32 " total=%" PRIu32 "\n",
           acat.record_count, acat.string_count, (unsigned)acat.vocab_count,
           (unsigned)acat.role_count, acat.art_count, acat.total_size);
    check(acat.record_count == 10u, "10 records");
    check(acat.string_count == 49u, "49 strings");
    check(acat.vocab_count == 23u, "23 vocabulary entries");
    check(acat.role_count == 2u, "2 credit roles");
    check(acat.art_count == 10u, "10 release art entries");
    check(acat.total_size == 676888u, "image size from the header");
    check(acat.records_bytes == 1130u, "record section is 1,130 bytes");

    memset(&row, 0, sizeof(row));
    row.title = title;
    row.title_cap = (uint32_t)sizeof(title);
    row.line = line;
    row.line_cap = (uint32_t)sizeof(line);
    check_status(kin_catalog_first_row(&acat, &row), KIN_CATALOG_OK,
                 "audio pack first row");
    check(row.id == 1u && row.track_no == 1u, "record 0 is id 1, track 1");
    check(row.duration_s == 463u, "record 0 duration is 463 s");
    check(row.album_id == 1u, "record 0 album id is 1");
    check_text(title, row.title_len, "Part I - Acknowledgement",
               "record 0 title");
    check_text(line, row.line_len, "john coltrane", "record 0 folded line");

    for (i = 0u; i < acat.record_count && i < 10u; i++) {
      rec_audio_t ra;
      memset(&row, 0, sizeof(row));
      row.title = title;
      row.title_cap = (uint32_t)sizeof(title);
      row.line = line;
      row.line_cap = (uint32_t)sizeof(line);
      check_status(kin_catalog_row_at(&acat, i, &row), KIN_CATALOG_OK,
                   "audio pack row walk");
      record_audio(audio_pack, &acat, &ra);
      if (ra.has_frame != 0) {
        with_frame++;
      }
      if (ra.core_asset != 0u) {
        non_zero++;
      }
      if (ra.frame_asset == ra.core_asset) {
        agree++;
      }
      if (ra.codec == 1u && ra.channels == 2u && ra.sample_rate == 44100u) {
        mp3_stereo++;
      }
      ids[i] = ra.core_asset;
      printf("catalog_mount: audio rec[%" PRIu32 "] record id=%" PRIu32
             " track=%u codec=%u channels=%u rate=%" PRIu32
             " asset=%" PRIu32 "\n",
             i, row.id, (unsigned)row.track_no, (unsigned)ra.codec,
             (unsigned)ra.channels, ra.sample_rate, ra.core_asset);
    }
    check(with_frame == 10u, "every record carries an AUDIO frame");
    check(non_zero == 10u, "every record declares a NON-ZERO audio asset id");
    check(agree == 10u, "the frame's asset agrees with the core's on all ten");
    check(mp3_stereo == 10u, "all ten are MP3 44.1 kHz stereo");
    {
      uint32_t a;
      uint32_t b;
      uint32_t same = 0u;
      for (a = 0u; a < 10u; a++) {
        for (b = a + 1u; b < 10u; b++) {
          if (ids[a] == ids[b]) {
            same++;
          }
        }
      }
      check(same == 0u, "the ten audio ids are distinct");
    }
    printf("catalog_mount: the audio pack is the ten-id catalogue an id->bytes "
           "test needs\n");
    free(audio_pack);
  }

  printf("catalog_mount: %d checks, %d failures\n", g_checks, g_failures);
  free(pack);
  return (g_failures == 0) ? 0 : 1;
}
