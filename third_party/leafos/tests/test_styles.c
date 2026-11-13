/* test_styles.c — the style-surface gate (T1, additive).
 *
 * WHAT THIS IS. styles/leafos.styles.json is the single source for the
 * style surface; tools/genstyles/genstyles.py compiles it to
 * include/leafos/leafos_styles.h (this TU's subject) and to
 * styles/styles.generated.mjs (the website mirror, checked by
 * tests/leafos-styles.test.mjs). The generated header already self-guards
 * with _Static_asserts; this TU re-asserts the SAME relations through the
 * macros, so the gate names the claim that broke instead of the file that
 * broke it, and so the CMake target below fails the BUILD — not a frame —
 * when a style edit stops making sense:
 *
 *   - exactly three colour slots, and every role is one (slot, alpha) pair
 *   - medallion-r < slice-band-in <= slice-band-out < aperture
 *   - spike-apex-r < medallion-r
 *   - every type step em_px in 6..32, every role alpha <= 255
 *
 * T1 READS NOTHING: no screen includes this header yet (that migration is
 * T2), so this binary proving the relations is the whole behavioural claim.
 * Integer only, no heap, no float: the header has no code to violate that
 * with, and this TU adds none.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "leafos/leafos_styles.h"

/* ── exactly three colour slots; every role is one (slot, alpha) ──────── */

_Static_assert(LEAFOS_STYLE_SLOT_COUNT == 3,
               "test_styles: the style surface names exactly three slots");
_Static_assert(LEAFOS_STYLE_SLOT_TEXT == 0 &&
               LEAFOS_STYLE_SLOT_BASE == 1 &&
               LEAFOS_STYLE_SLOT_SELECTION == 2,
               "test_styles: slots are text 0 / base 1 / selection 2");
_Static_assert(LEAFOS_STYLE_INK_SLOT == LEAFOS_STYLE_SLOT_TEXT &&
               LEAFOS_STYLE_INK_ALPHA == 255,
               "test_styles: ink is TEXT @ 255");
_Static_assert(LEAFOS_STYLE_GROUND_SLOT == LEAFOS_STYLE_SLOT_BASE &&
               LEAFOS_STYLE_GROUND_ALPHA == 255,
               "test_styles: ground is BASE @ 255");
_Static_assert(LEAFOS_STYLE_ACCENT_SLOT == LEAFOS_STYLE_SLOT_SELECTION &&
               LEAFOS_STYLE_ACCENT_ALPHA == 255,
               "test_styles: accent is SELECTION @ 255");
_Static_assert(LEAFOS_STYLE_ACCENT_DIM_SLOT == LEAFOS_STYLE_SLOT_SELECTION &&
               LEAFOS_STYLE_ACCENT_DIM_ALPHA == 96,
               "test_styles: accent-dim is SELECTION @ 96");
_Static_assert(LEAFOS_STYLE_SCRIM_SLOT == LEAFOS_STYLE_SLOT_BASE &&
               LEAFOS_STYLE_SCRIM_ALPHA == 128,
               "test_styles: scrim is BASE @ 128");
_Static_assert(LEAFOS_STYLE_HAIRLINE_SLOT == LEAFOS_STYLE_SLOT_TEXT &&
               LEAFOS_STYLE_HAIRLINE_ALPHA == 64,
               "test_styles: hairline is TEXT @ 64");

/* ── geometry ordering: the medallion, the band, the aperture ──────────── */

_Static_assert(LEAFOS_STYLE_MEDALLION_R < LEAFOS_STYLE_SLICE_BAND_IN,
               "test_styles: medallion-r < slice-band-in");
_Static_assert(LEAFOS_STYLE_SLICE_BAND_IN <= LEAFOS_STYLE_SLICE_BAND_OUT,
               "test_styles: slice-band-in <= slice-band-out");
_Static_assert(LEAFOS_STYLE_SLICE_BAND_OUT < LEAFOS_STYLE_APERTURE_R,
               "test_styles: slice-band-out < aperture");
_Static_assert(LEAFOS_STYLE_SPIKE_APEX_R < LEAFOS_STYLE_MEDALLION_R,
               "test_styles: spike-apex-r < medallion-r");

/* ── type scale bounds and role alpha bounds ───────────────────────────── */

_Static_assert(LEAFOS_STYLE_TYPE_LABEL_EM_PX >= 6 &&
               LEAFOS_STYLE_TYPE_LABEL_EM_PX <= 32,
               "test_styles: label em_px outside 6..32");
_Static_assert(LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX >= 6 &&
               LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX <= 32,
               "test_styles: label-small em_px outside 6..32");
_Static_assert(LEAFOS_STYLE_TYPE_TITLE_EM_PX >= 6 &&
               LEAFOS_STYLE_TYPE_TITLE_EM_PX <= 32,
               "test_styles: title em_px outside 6..32");
_Static_assert(LEAFOS_STYLE_TYPE_BODY_EM_PX >= 6 &&
               LEAFOS_STYLE_TYPE_BODY_EM_PX <= 32,
               "test_styles: body em_px outside 6..32");
_Static_assert(LEAFOS_STYLE_TYPE_VALUE_EM_PX >= 6 &&
               LEAFOS_STYLE_TYPE_VALUE_EM_PX <= 32,
               "test_styles: value em_px outside 6..32");
_Static_assert(LEAFOS_STYLE_INK_ALPHA <= 255,
               "test_styles: ink alpha outside 0..255");
_Static_assert(LEAFOS_STYLE_GROUND_ALPHA <= 255,
               "test_styles: ground alpha outside 0..255");
_Static_assert(LEAFOS_STYLE_ACCENT_ALPHA <= 255,
               "test_styles: accent alpha outside 0..255");
_Static_assert(LEAFOS_STYLE_ACCENT_DIM_ALPHA <= 255,
               "test_styles: accent-dim alpha outside 0..255");
_Static_assert(LEAFOS_STYLE_SCRIM_ALPHA <= 255,
               "test_styles: scrim alpha outside 0..255");
_Static_assert(LEAFOS_STYLE_HAIRLINE_ALPHA <= 255,
               "test_styles: hairline alpha outside 0..255");

/* ── T2: the no-magic gate (style-no-magic) ───────────────────────────────
 *
 * The migration moved the visual constants onto the style tokens; this gate
 * keeps them there. It scans the migrated surfaces for BARE NUMBERS in the
 * positions that must now name a token, and compares every finding against
 * tests/style-allowlist.json, the baseline of literals that may remain:
 *
 *   covered positions (comments and string/char literals are stripped first;
 *   backslash continuations are joined; matching is on whitespace-collapsed
 *   text, so a finding is one logical line or one whole call):
 *     src/radial.h                every `#define LK_RADIAL_...` expansion
 *     include/leafos/leafos_core.h the motion/geometry macros named below
 *     src/input.c                 every `#define` expansion, plus any bare
 *                                 number on a tick-field store
 *                                 (flash/param/scrub/hint/reason/radial_last/
 *                                 scrim_touch)
 *     src/layers.c                tok() alpha args, lk_radial_em() args,
 *                                 lk_text_draw_styled() em args
 *     src/radial.c                token()/sel_ink() alpha args,
 *                                 lk_radial_fill_sectors() numeric args,
 *                                 `em > N` / `em = N`, one LK_RADIAL_ define
 *   NOT covered (out of contract scope or not a style concept): everything
 *   else — draw.c/tick.c/cd.c internals, coordinates, loop counters, bit
 *   masks (0x..), identifiers that merely contain digits (Q8, DEG_X10).
 *
 * A finding whose text is not a baseline entry is a NEW violation (fail).
 * A baseline entry whose text no longer occurs is STALE (fail): the baseline
 * pins what remains, so fixing a literal means deleting its entry too.
 * `--dump-findings` prints every current finding (one per line,
 * `file || snippet`) for rebuilding the baseline; `--no-magic` is the gate.
 *
 * Demonstrated 2026-11-06 (T2 delivery): with the committed tree the gate
 * prints `style-no-magic: OK (28 baseline entries pinned, 28 findings, 0
 * new)` and exits 0; temporarily changing layers.c's allowlisted
 * `tok(c, LK_TOKEN_SELECTION, 128)` to `tok(c, LK_TOKEN_SELECTION, 200)`
 * prints `style-no-magic: FAIL: NEW bare literal in src/layers.c:
 * 'tok(c, LK_TOKEN_SELECTION, 200)' (no baseline entry)` plus `FAIL: STALE
 * baseline entry for src/layers.c: 'tok(c, LK_TOKEN_SELECTION, 128)' ...`
 * and exits 1; reverting restores OK. Both failure modes are live, not
 * aspirational. */

#ifndef LEAFOS_SRCDIR
#define LEAFOS_SRCDIR "."
#endif

static char *gate_read(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    long n;
    char *b;
    size_t got;
    if (f == 0)
        return 0;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 0;
    }
    n = ftell(f);
    if (n < 0 || n > 1048576) {
        fclose(f);
        return 0;
    }
    rewind(f);
    b = (char *)malloc((size_t)n + 1u);
    if (b == 0) {
        fclose(f);
        return 0;
    }
    got = fread(b, 1, (size_t)n, f);
    fclose(f);
    b[got] = '\0';
    if (out_len != 0)
        *out_len = got;
    return b;
}

/* Blank comments and string/char literals (they keep newlines, so line
 * structure survives). Escapes inside literals are honoured. */
static void gate_strip_noise(char *s) {
    char *p = s;
    while (*p != '\0') {
        if (p[0] == '/' && p[1] == '*') {
            p[0] = ' ';
            p[1] = ' ';
            p += 2;
            while (*p != '\0' && !(p[0] == '*' && p[1] == '/')) {
                if (*p != '\n')
                    *p = ' ';
                p++;
            }
            if (*p != '\0') {
                p[0] = ' ';
                p[1] = ' ';
                p += 2;
            }
        } else if (p[0] == '/' && p[1] == '/') {
            *p++ = ' ';
            *p++ = ' ';
            while (*p != '\0' && *p != '\n')
                *p++ = ' ';
        } else if (*p == '\"' || *p == '\'') {
            char q = *p;
            *p++ = ' ';
            while (*p != '\0' && *p != q) {
                if (*p == '\\' && p[1] != '\0') {
                    *p++ = ' ';
                    if (*p != '\n')
                        *p = ' ';
                    p++;
                } else {
                    if (*p != '\n')
                        *p = ' ';
                    p++;
                }
            }
            if (*p == q)
                *p++ = ' ';
        } else {
            p++;
        }
    }
}

/* Join backslash-newline continuations (a define's expansion is one line). */
static void gate_join_cont(char *s) {
    char *r = s;
    char *w = s;
    while (*r != '\0') {
        if (r[0] == '\\' && r[1] == '\n') {
            r += 2;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

static int gate_isalnum_(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') || c == '_';
}

/* A whole trimmed token that is an integer literal: optional `-`, digits,
 * optional u/U/l/L suffix. Macros, casts and expressions are not. */
static int gate_is_number(const char *t) {
    const char *p = t;
    if (*p == '-')
        p++;
    if (*p < '0' || *p > '9')
        return 0;
    while (*p >= '0' && *p <= '9')
        p++;
    while (*p == 'u' || *p == 'U' || *p == 'l' || *p == 'L')
        p++;
    return *p == '\0';
}

/* A digit-run in a define expansion that is a real literal: not part of an
 * identifier (Q8, DEG_X10) and not hex (0x01u bit masks). Bounded: only the
 * first `n` chars are read, so callers must not pass an unterminated line. */
static int gate_line_has_number_n(const char *line, size_t n) {
    size_t i = 0;
    while (i < n && line[i] != '\0') {
        char c = line[i];
        if (c >= '0' && c <= '9') {
            if (i > 0 && gate_isalnum_(line[i - 1])) {
                while (i < n && line[i] != '\0' && gate_isalnum_(line[i]))
                    i++;
                continue;
            }
            if (c == '0' && i + 1u < n &&
                (line[i + 1u] == 'x' || line[i + 1u] == 'X')) {
                i += 2u;
                while (i < n && line[i] != '\0' &&
                       ((line[i] >= '0' && line[i] <= '9') ||
                        (line[i] >= 'a' && line[i] <= 'f') ||
                        (line[i] >= 'A' && line[i] <= 'F')))
                    i++;
                continue;
            }
            return 1;
        }
        i++;
    }
    return 0;
}

static int gate_line_has_number(const char *line) {
    return gate_line_has_number_n(line, strlen(line));
}

typedef struct {
    char file[64];
    char *snippet; /* normalised finding text */
} gate_finding;

#define GATE_MAX_FINDINGS 256

static gate_finding g_finds[GATE_MAX_FINDINGS];
static int g_nfinds = 0;

static char *gate_normalise(const char *s, size_t n) {
    char *o = (char *)malloc(n + 1u);
    size_t w = 0;
    size_t i = 0;
    int space = 1;
    if (o == 0)
        return 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' ||
                      s[i] == '\r'))
        i++;
    for (; i < n; i++) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            space = 1;
        } else {
            if (space != 0 && w > 0)
                o[w++] = ' ';
            o[w++] = c;
            space = 0;
        }
    }
    o[w] = '\0';
    return o;
}

static void gate_push(const char *file, const char *s, size_t n) {
    char *norm;
    if (g_nfinds >= GATE_MAX_FINDINGS)
        return;
    norm = gate_normalise(s, n);
    if (norm == 0 || norm[0] == '\0') {
        free(norm);
        return;
    }
    snprintf(g_finds[g_nfinds].file, sizeof(g_finds[g_nfinds].file), "%s",
             file);
    g_finds[g_nfinds].snippet = norm;
    g_nfinds++;
}

/* Split a call's top-level comma args (depth-aware: casts and nested calls
 * contain commas and parens). Returns the arg count; args are normalised. */
static int gate_call_args(const char *inner, char args[][128], int maxargs) {
    int depth = 0;
    int n = 0;
    size_t start = 0;
    size_t i = 0;
    size_t len = strlen(inner);
    char tmp[1024];
    for (i = 0; i <= len; i++) {
        char c = inner[i];
        if (c == '(')
            depth++;
        else if (c == ')')
            depth--;
        if ((c == ',' && depth == 0) || c == '\0') {
            size_t k = start;
            size_t w = 0;
            int space = 1;
            if (n >= maxargs)
                break;
            while (k < i &&
                   (inner[k] == ' ' || inner[k] == '\t' || inner[k] == '\n' ||
                    inner[k] == '\r'))
                k++;
            for (; k < i; k++) {
                char d = inner[k];
                if (d == ' ' || d == '\t' || d == '\n' || d == '\r') {
                    space = 1;
                } else {
                    if (space != 0 && w > 0)
                        tmp[w++] = ' ';
                    if (w + 1u < sizeof(tmp))
                        tmp[w++] = d;
                    space = 0;
                }
            }
            tmp[w] = '\0';
            snprintf(args[n], 128, "%s", tmp);
            n++;
            start = i + 1u;
        }
    }
    return n;
}

/* For every `name(` call in `text`, extract the call and run `check` on its
 * normalised arg vector. `snippet_end` bounds the finding text. */
static void gate_scan_calls(const char *file, const char *text,
                            const char *name, int want_arg, int any_arg,
                            int em_position) {
    size_t nl = strlen(name);
    const char *p = text;
    (void)em_position;
    while ((p = strstr(p, name)) != 0) {
        const char *open;
        const char *q;
        int depth;
        char args[10][128];
        int nargs;
        char full[512];
        /* A call, not a definition or a longer identifier. */
        if ((p > text && gate_isalnum_(p[-1])) || p[nl] != '(') {
            p += nl;
            continue;
        }
        open = p + nl;
        depth = 0;
        q = open;
        while (*q != '\0') {
            if (*q == '(')
                depth++;
            else if (*q == ')') {
                depth--;
                if (depth == 0)
                    break;
            }
            q++;
        }
        if (*q == '\0')
            break;
        {
            char inner[1024];
            size_t il = (size_t)(q - open - 1u);
            if (il >= sizeof(inner))
                il = sizeof(inner) - 1u;
            memcpy(inner, open + 1u, il);
            inner[il] = '\0';
            nargs = gate_call_args(inner, args, 10);
            if (any_arg != 0) {
                int i;
                for (i = 0; i < nargs; i++) {
                    if (gate_is_number(args[i])) {
                        size_t fl = (size_t)(q - p + 1u);
                        if (fl >= sizeof(full))
                            fl = sizeof(full) - 1u;
                        memcpy(full, p, fl);
                        full[fl] = '\0';
                        gate_push(file, full, fl);
                        break;
                    }
                }
            } else if (want_arg >= 0 && want_arg < nargs &&
                       gate_is_number(args[want_arg])) {
                size_t fl = (size_t)(q - p + 1u);
                if (fl >= sizeof(full))
                    fl = sizeof(full) - 1u;
                memcpy(full, p, fl);
                full[fl] = '\0';
                gate_push(file, full, fl);
            }
        }
        p = q + 1u;
    }
}

/* One file's rules. Findings accumulate in g_finds. */
static void gate_scan_file(const char *file, char *text) {
    if (strcmp(file, "src/radial.h") == 0) {
        char *line = text;
        while (*line != '\0') {
            char *eol = strchr(line, '\n');
            size_t n = eol != 0 ? (size_t)(eol - line) : strlen(line);
            if (n >= 8u && strncmp(line, "#define ", 8) == 0 &&
                strncmp(line + 8, "LK_RADIAL_", 10) == 0 &&
                gate_line_has_number_n(line, n))
                gate_push(file, line, n);
            if (eol == 0)
                break;
            line = eol + 1;
        }
    } else if (strcmp(file, "include/leafos/leafos_core.h") == 0) {
        static const char *const keep[] = {"LK_FLASH_TICKS",
                                           "LK_PARAM_TICKS",
                                           "LK_POLAR_HOLD_TICKS",
                                           "LK_PLAYING_SCRUB_TICKS",
                                           "LK_SCRIM_IDLE_TICKS",
                                           "LK_SCRIM_MAX",
                                           "LK_MEDALLION_R",
                                           "LK_BACK_R_IN",
                                           "LK_BACK_R_OUT",
                                           "LK_PLAYING_FF_STEP",
                                           "LK_PLAYING_RW_STEP",
                                           0};
        char *line = text;
        while (*line != '\0') {
            char *eol = strchr(line, '\n');
            size_t n = eol != 0 ? (size_t)(eol - line) : strlen(line);
            if (n >= 8u && strncmp(line, "#define ", 8) == 0) {
                int i;
                for (i = 0; keep[i] != 0; i++) {
                    size_t kl = strlen(keep[i]);
                    if (strncmp(line + 8, keep[i], kl) == 0 &&
                        (line[8 + kl] == ' ' || line[8 + kl] == '\t') &&
                        gate_line_has_number_n(line, n)) {
                        gate_push(file, line, n);
                        break;
                    }
                }
            }
            if (eol == 0)
                break;
            line = eol + 1;
        }
    } else if (strcmp(file, "src/input.c") == 0) {
        static const char *const fields[] = {"flash_ticks",
                                             "param_ticks",
                                             "scrub_ticks",
                                             "hint_ticks",
                                             "reason_ticks",
                                             "radial_last",
                                             "scrim_touch",
                                             0};
        char *line = text;
        while (*line != '\0') {
            char *eol = strchr(line, '\n');
            size_t n = eol != 0 ? (size_t)(eol - line) : strlen(line);
            char tmp[512];
            if (n >= sizeof(tmp))
                n = sizeof(tmp) - 1u;
            memcpy(tmp, line, n);
            tmp[n] = '\0';
            if (n >= 8u && strncmp(tmp, "#define ", 8) == 0 &&
                gate_line_has_number(tmp)) {
                gate_push(file, line, n);
            } else {
                /* A bare number stored into a tick field is a hardcoded
                 * count. Tick-derived stores (`= c->tick ...`) are skipped,
                 * and so are pure-zero resets (`= 0` clears a window; it is
                 * not a duration). What remains is a hardcoded count. */
                int i;
                for (i = 0; fields[i] != 0; i++) {
                    const char *f = strstr(tmp, fields[i]);
                    const char *eq;
                    const char *rhs;
                    char tok[64];
                    size_t w = 0;
                    if (f == 0)
                        continue;
                    if ((f > tmp && gate_isalnum_(f[-1])) ||
                        gate_isalnum_(f[strlen(fields[i])]))
                        continue;
                    eq = strchr(f, '=');
                    if (eq == 0 || (eq > f && eq[-1] == '=') || eq[1] == '=')
                        continue;
                    rhs = eq + 1;
                    if (strstr(rhs, "tick") != 0)
                        continue; /* derived from the tick, not a count */
                    while (*rhs == ' ' || *rhs == '\t' || *rhs == '(') {
                        if (*rhs == '(') {
                            int depth = 1;
                            rhs++;
                            while (*rhs != '\0' && depth > 0) {
                                if (*rhs == '(')
                                    depth++;
                                else if (*rhs == ')')
                                    depth--;
                                rhs++;
                            }
                        } else {
                            rhs++;
                        }
                    }
                    while (*rhs != '\0' && *rhs != ' ' && *rhs != '\t' &&
                           *rhs != ';' && *rhs != ',') {
                        if (w + 1u < sizeof(tok))
                            tok[w++] = *rhs;
                        rhs++;
                    }
                    tok[w] = '\0';
                    if (gate_is_number(tok) != 0) {
                        const char *d = tok;
                        int allzero = 1;
                        if (*d == '-')
                            d++;
                        while (*d != '\0') {
                            if (*d != '0' && *d != 'u' && *d != 'U' &&
                                *d != 'l' && *d != 'L')
                                allzero = 0;
                            d++;
                        }
                        if (allzero == 0)
                            gate_push(file, line, n);
                    }
                }
            }
            if (eol == 0)
                break;
            line = eol + 1;
        }
    } else if (strcmp(file, "src/layers.c") == 0) {
        gate_scan_calls(file, text, "tok", 2, 0, 0);
        gate_scan_calls(file, text, "lk_radial_em", 1, 0, 0);
        gate_scan_calls(file, text, "lk_text_draw_styled", 5, 0, 1);
        gate_scan_calls(file, text, "lk_text_draw_shadowed", 5, 0, 1);
    } else if (strcmp(file, "src/radial.c") == 0) {
        char *line = text;
        gate_scan_calls(file, text, "token", 2, 0, 0);
        gate_scan_calls(file, text, "sel_ink", 1, 0, 0);
        gate_scan_calls(file, text, "lk_radial_fill_sectors", -1, 1, 0);
        while (*line != '\0') {
            char *eol = strchr(line, '\n');
            size_t n = eol != 0 ? (size_t)(eol - line) : strlen(line);
            char tmp[512];
            if (n >= sizeof(tmp))
                n = sizeof(tmp) - 1u;
            memcpy(tmp, line, n);
            tmp[n] = '\0';
            if (n >= 8u && strncmp(tmp, "#define ", 8) == 0 &&
                strncmp(tmp + 8, "LK_RADIAL_", 10) == 0 &&
                gate_line_has_number(tmp)) {
                gate_push(file, line, n);
            } else {
                /* `em > N` / `em = N`: the only bare-size stores left. */
                const char *p = tmp;
                while ((p = strstr(p, "em")) != 0) {
                    const char *q;
                    if ((p > tmp && gate_isalnum_(p[-1])) ||
                        gate_isalnum_(p[2])) {
                        p += 2;
                        continue;
                    }
                    q = p + 2;
                    while (*q == ' ' || *q == '\t')
                        q++;
                    if (*q == '>' || *q == '=') {
                        if (*q == '=' && q[1] == '=') {
                            p += 2;
                            continue;
                        }
                        q++;
                        while (*q == ' ' || *q == '\t')
                            q++;
                        if (*q >= '0' && *q <= '9') {
                            gate_push(file, line, n);
                            break;
                        }
                    }
                    p += 2;
                }
            }
            if (eol == 0)
                break;
            line = eol + 1;
        }
    }
}

typedef struct {
    char file[64];
    char *match;
    char *reason;
} gate_entry;

#define GATE_MAX_ENTRIES 256

static gate_entry g_entries[GATE_MAX_ENTRIES];
static int g_nentries = 0;

/* Minimal JSON string scan: handles \" \\ \/ \n \t and \u00XX. */
static char *gate_json_string(const char **pp) {
    const char *p = *pp;
    char *o;
    size_t w = 0;
    size_t cap = 256;
    if (*p != '\"')
        return 0;
    o = (char *)malloc(cap);
    if (o == 0)
        return 0;
    p++;
    while (*p != '\0' && *p != '\"') {
        char c = *p++;
        if (c == '\\' && *p != '\0') {
            char e = *p++;
            if (e == 'n')
                c = '\n';
            else if (e == 't')
                c = '\t';
            else if (e == 'u') {
                /* \u00XX: only the Latin-1 range the baseline needs. */
                unsigned v = 0;
                int i;
                for (i = 0; i < 4 && *p != '\0'; i++) {
                    char h = *p++;
                    v *= 16u;
                    if (h >= '0' && h <= '9')
                        v += (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f')
                        v += (unsigned)(h - 'a') + 10u;
                    else if (h >= 'A' && h <= 'F')
                        v += (unsigned)(h - 'A') + 10u;
                }
                c = (char)(v & 0xFFu);
            } else {
                c = e;
            }
        }
        if (w + 1u >= cap) {
            cap *= 2u;
            o = (char *)realloc(o, cap);
            if (o == 0)
                return 0;
        }
        o[w++] = c;
    }
    if (*p == '\"')
        p++;
    o[w] = '\0';
    *pp = p;
    return o;
}

static int gate_load_baseline(const char *path) {
    char *text = gate_read(path, 0);
    const char *p;
    if (text == 0) {
        printf("style-no-magic: FAIL: cannot read %s\n", path);
        return -1;
    }
    p = text;
    while ((p = strstr(p, "\"file\"")) != 0) {
        char *file = 0;
        char *match = 0;
        char *reason = 0;
        /* From each key, the first ':' is that pair's separator (no key
         * contains one); the value follows it after whitespace. */
        while (*p != '\0' && *p != ':')
            p++;
        if (*p == ':')
            p++;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            p++;
        file = gate_json_string(&p);
        if (file == 0)
            break;
        p = strstr(p, "\"match\"");
        if (p == 0) {
            free(file);
            break;
        }
        while (*p != '\0' && *p != ':')
            p++;
        if (*p == ':')
            p++;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            p++;
        match = gate_json_string(&p);
        if (match == 0) {
            free(file);
            break;
        }
        p = strstr(p, "\"reason\"");
        if (p == 0) {
            free(file);
            free(match);
            break;
        }
        while (*p != '\0' && *p != ':')
            p++;
        if (*p == ':')
            p++;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            p++;
        reason = gate_json_string(&p);
        if (reason == 0) {
            free(file);
            free(match);
            break;
        }
        if (g_nentries < GATE_MAX_ENTRIES) {
            char *norm;
            snprintf(g_entries[g_nentries].file,
                     sizeof(g_entries[g_nentries].file), "%s", file);
            norm = gate_normalise(match, strlen(match));
            g_entries[g_nentries].match = norm != 0 ? norm : match;
            if (norm != 0)
                free(match);
            g_entries[g_nentries].reason = reason;
            g_nentries++;
        } else {
            free(reason);
        }
        free(file);
    }
    free(text);
    return 0;
}

static char *gate_file_text(const char *srcdir, const char *file) {
    char path[512];
    char *text;
    snprintf(path, sizeof(path), "%s/%s", srcdir, file);
    text = gate_read(path, 0);
    if (text == 0)
        return 0;
    gate_strip_noise(text);
    gate_join_cont(text);
    return text;
}

static const char *const gate_files[] = {
    "src/radial.h", "include/leafos/leafos_core.h", "src/input.c",
    "src/layers.c", "src/radial.c", 0};

static int gate_collect(const char *srcdir) {
    int i;
    for (i = 0; gate_files[i] != 0; i++) {
        char *text = gate_file_text(srcdir, gate_files[i]);
        if (text == 0) {
            printf("style-no-magic: FAIL: cannot read %s/%s\n", srcdir,
                   gate_files[i]);
            return -1;
        }
        gate_scan_file(gate_files[i], text);
        free(text);
    }
    return 0;
}

static int gate_run(const char *srcdir, const char *allowlist, int dump) {
    int i;
    int fails = 0;
    if (dump != 0) {
        if (gate_collect(srcdir) != 0)
            return 1;
        for (i = 0; i < g_nfinds; i++)
            printf("%s || %s\n", g_finds[i].file, g_finds[i].snippet);
        return 0;
    }
    if (gate_load_baseline(allowlist) != 0)
        return 1;
    if (gate_collect(srcdir) != 0)
        return 1;
    /* NEW: every finding must be a baseline entry. */
    for (i = 0; i < g_nfinds; i++) {
        int j;
        int ok = 0;
        for (j = 0; j < g_nentries; j++) {
            if (strcmp(g_entries[j].file, g_finds[i].file) == 0 &&
                strcmp(g_entries[j].match, g_finds[i].snippet) == 0) {
                ok = 1;
                break;
            }
        }
        if (ok == 0) {
            printf("style-no-magic: FAIL: NEW bare literal in %s: '%s' "
                   "(no baseline entry)\n",
                   g_finds[i].file, g_finds[i].snippet);
            fails++;
        }
    }
    /* STALE: every baseline entry must still occur. */
    for (i = 0; i < g_nentries; i++) {
        char *text = gate_file_text(srcdir, g_entries[i].file);
        char *norm = 0;
        int j;
        int seen = 0;
        /* Prefer the finding set when it covers the file (exact text). */
        for (j = 0; j < g_nfinds; j++) {
            if (strcmp(g_entries[i].file, g_finds[j].file) == 0 &&
                strcmp(g_entries[i].match, g_finds[j].snippet) == 0) {
                seen = 1;
                break;
            }
        }
        if (seen == 0 && text != 0) {
            norm = gate_normalise(text, strlen(text));
            if (norm != 0 && strstr(norm, g_entries[i].match) != 0)
                seen = 1;
        }
        free(text);
        free(norm);
        if (seen == 0) {
            printf("style-no-magic: FAIL: STALE baseline entry for %s: '%s' "
                   "no longer present (delete it)\n",
                   g_entries[i].file, g_entries[i].match);
            fails++;
        }
    }
    if (fails == 0) {
        printf("style-no-magic: OK (%d baseline entries pinned, "
               "%d findings, 0 new)\n",
               g_nentries, g_nfinds);
        return 0;
    }
    return 1;
}

static int style_no_magic(void) {
    char allow[512];
    snprintf(allow, sizeof(allow), "%s/tests/style-allowlist.json",
             LEAFOS_SRCDIR);
    return gate_run(LEAFOS_SRCDIR, allow, 0);
}

static int style_dump_findings(void) {
    return gate_run(LEAFOS_SRCDIR, "", 1);
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--no-magic") == 0)
        return style_no_magic();
    if (argc > 1 && strcmp(argv[1], "--dump-findings") == 0)
        return style_dump_findings();
    printf("styles: slots=%d roles=6 steps=5 metrics=11 motion=7\n",
           LEAFOS_STYLE_SLOT_COUNT);
    printf("styles: medallion-r=%d band=[%d,%d] aperture=%d\n",
           LEAFOS_STYLE_MEDALLION_R, LEAFOS_STYLE_SLICE_BAND_IN,
           LEAFOS_STYLE_SLICE_BAND_OUT, LEAFOS_STYLE_APERTURE_R);
    return 0;
}
