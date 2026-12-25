/* SPDX-License-Identifier: BSD-3-Clause */
#include "arachnid_speak.h"

#include <stdio.h>
#include <string.h>

static const char *const s_keys[ARACHNID_SPEAK_KEY_COUNT] = {
    "ble", "status", "radio", "opmode", "adv", "ipc", "sync", "ui", "kdp",
};

static const char *const s_verbs[ARACHNID_SPEAK_VERB_COUNT] = {
    "boot", "set", "try", "ok", "fail", "start", "stop", "reset", "fault", "trip", "send", "drop",
};

arachnid_speak_t *arachnid_speak_default;

const char *arachnid_speak_key_name(uint8_t key) {
    return key < (uint8_t)ARACHNID_SPEAK_KEY_COUNT ? s_keys[key] : "?";
}

const char *arachnid_speak_verb_name(uint8_t verb) {
    return verb < (uint8_t)ARACHNID_SPEAK_VERB_COUNT ? s_verbs[verb] : "?";
}

static void speak_write(arachnid_speak_t *speak, const char *text, size_t len) {
    if (speak == NULL || speak->write == NULL || text == NULL || len == 0u) {
        return;
    }
    (void)speak->write(speak->ctx, text, len);
}

static size_t build_state_line(const arachnid_speak_t *speak, const char *prefix, char *out,
                               size_t cap) {
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    int n = snprintf(out, cap, "%s", prefix);
    if (n < 0 || (size_t)n >= cap) {
        return 0u;
    }
    size_t pos = (size_t)n;
    for (uint8_t key = 0u; key < (uint8_t)ARACHNID_SPEAK_KEY_COUNT; ++key) {
        n = snprintf(out + pos, cap - pos, " %s=%ld", s_keys[key], (long)speak->state[key]);
        if (n < 0 || (size_t)n >= cap - pos) {
            return 0u;
        }
        pos += (size_t)n;
    }
    n = snprintf(out + pos, cap - pos, "\r\n");
    if (n < 0 || (size_t)n >= cap - pos) {
        return 0u;
    }
    return pos + (size_t)n;
}

static size_t build_fact_line(const arachnid_speak_fact_t *fact, uint32_t delta, int absolute,
                              char *out, size_t cap) {
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    char tick_token[24];
    if (absolute) {
        (void)snprintf(tick_token, sizeof(tick_token), "@%lu", (unsigned long)fact->tick);
    } else {
        (void)snprintf(tick_token, sizeof(tick_token), "+%lu", (unsigned long)delta);
    }
    int n;
    if (fact->cause != 0u) {
        n = snprintf(out, cap, "#%lu%s %s %s=%ld ~%lu\r\n", (unsigned long)fact->seq, tick_token,
                     s_verbs[fact->verb], s_keys[fact->key], (long)fact->value,
                     (unsigned long)fact->cause);
    } else {
        n = snprintf(out, cap, "#%lu%s %s %s=%ld\r\n", (unsigned long)fact->seq, tick_token,
                     s_verbs[fact->verb], s_keys[fact->key], (long)fact->value);
    }
    if (n < 0 || (size_t)n >= cap) {
        return 0u;
    }
    return (size_t)n;
}

void arachnid_speak_init(arachnid_speak_t *speak, arachnid_speak_write_fn write, void *ctx) {
    if (speak == NULL) {
        return;
    }
    memset(speak, 0, sizeof(*speak));
    speak->write = write;
    speak->ctx = ctx;
}

void arachnid_speak_boot(arachnid_speak_t *speak, uint32_t tick) {
    if (speak == NULL) {
        return;
    }
    char line[ARACHNID_SPEAK_LINE_CAP];
    const int n = snprintf(line, sizeof(line), "A0 %s %s\r\n", ARACHNID_SPEAK_DEVICE,
                           ARACHNID_SPEAK_WORDS_VERSION);
    if (n > 0 && (size_t)n < sizeof(line)) {
        speak_write(speak, line, (size_t)n);
    }
    const size_t state_len = build_state_line(speak, "S", line, sizeof(line));
    if (state_len != 0u) {
        speak_write(speak, line, state_len);
    }
    speak->tick = tick;
    speak->has_tick = 1u;
}

static arachnid_speak_fact_t *find_fact(arachnid_speak_t *speak, uint32_t seq) {
    for (uint32_t i = 0u; i < ARACHNID_SPEAK_HISTORY; ++i) {
        if (speak->facts[i].seq == seq) {
            return &speak->facts[i];
        }
    }
    return NULL;
}

uint32_t arachnid_speak_event(arachnid_speak_t *speak, uint8_t verb, uint8_t key, int32_t value,
                              uint32_t tick, uint32_t cause) {
    if (speak == NULL || verb >= (uint8_t)ARACHNID_SPEAK_VERB_COUNT ||
        key >= (uint8_t)ARACHNID_SPEAK_KEY_COUNT) {
        return 0u;
    }
    speak->seq += 1u;
    arachnid_speak_fact_t *slot = &speak->facts[(speak->seq - 1u) % ARACHNID_SPEAK_HISTORY];
    slot->seq = speak->seq;
    slot->tick = tick;
    slot->cause = cause;
    slot->verb = verb;
    slot->key = key;
    slot->value = value;
    speak->state[key] = value;

    uint32_t delta = 0u;
    if (!speak->has_tick || tick >= speak->tick) {
        delta = speak->has_tick ? tick - speak->tick : tick;
    } else {
        delta = tick;
    }
    char line[ARACHNID_SPEAK_LINE_CAP];
    const int absolute = speak->has_tick && tick < speak->tick;
    const size_t len = build_fact_line(slot, delta, absolute, line, sizeof(line));
    if (len != 0u) {
        speak_write(speak, line, len);
    }
    speak->tick = tick;
    speak->has_tick = 1u;
    return speak->seq;
}

uint32_t arachnid_speak_emit(uint8_t verb, uint8_t key, int32_t value, uint32_t tick,
                             uint32_t cause) {
    if (arachnid_speak_default == NULL) {
        return 0u;
    }
    return arachnid_speak_event(arachnid_speak_default, verb, key, value, tick, cause);
}

static int parse_uint(const char **cursor, uint32_t *out) {
    const char *p = *cursor;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p == '#') {
        ++p;
    }
    uint32_t value = 0u;
    uint32_t digits = 0u;
    while (*p >= '0' && *p <= '9') {
        if (value > (UINT32_MAX - (uint32_t)(*p - '0')) / 10u) {
            return 0;
        }
        value = value * 10u + (uint32_t)(*p - '0');
        ++p;
        ++digits;
    }
    if (digits == 0u) {
        return 0;
    }
    *cursor = p;
    *out = value;
    return 1;
}

static int read_token(const char **cursor, char *out, size_t cap) {
    const char *p = *cursor;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    size_t len = 0u;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        if (len + 1u < cap) {
            out[len] = *p;
        }
        ++len;
        ++p;
    }
    if (len == 0u) {
        return 0;
    }
    out[len < cap ? len : cap - 1u] = '\0';
    *cursor = p;
    return 1;
}

static void write_reply_line(arachnid_speak_t *speak, const char *line, size_t len) {
    speak_write(speak, line, len);
}

static void write_reply_end(arachnid_speak_t *speak) {
    speak_write(speak, "=.\r\n", 4u);
}

static void reply_error(arachnid_speak_t *speak, const char *message) {
    char line[ARACHNID_SPEAK_LINE_CAP];
    const int n = snprintf(line, sizeof(line), "! %s\r\n", message);
    if (n > 0 && (size_t)n < sizeof(line)) {
        write_reply_line(speak, line, (size_t)n);
    }
    write_reply_end(speak);
}

static void reply_fact(arachnid_speak_t *speak, const arachnid_speak_fact_t *fact) {
    char body[ARACHNID_SPEAK_LINE_CAP];
    const size_t len = build_fact_line(fact, 0u, 1, body, sizeof(body));
    if (len == 0u) {
        return;
    }
    char line[ARACHNID_SPEAK_LINE_CAP];
    const int n = snprintf(line, sizeof(line), "=%s", body);
    if (n > 0 && (size_t)n < sizeof(line)) {
        write_reply_line(speak, line, (size_t)n);
    }
}

static uint32_t first_history_seq(const arachnid_speak_t *speak) {
    return speak->seq > ARACHNID_SPEAK_HISTORY ? speak->seq - ARACHNID_SPEAK_HISTORY + 1u : 1u;
}

static void query_state(arachnid_speak_t *speak) {
    char line[ARACHNID_SPEAK_LINE_CAP];
    const size_t len = build_state_line(speak, "=S", line, sizeof(line));
    if (len != 0u) {
        write_reply_line(speak, line, len);
    }
    write_reply_end(speak);
}

static void query_around(arachnid_speak_t *speak, const char *cursor) {
    uint32_t seq = 0u;
    if (!parse_uint(&cursor, &seq)) {
        reply_error(speak, "usage: ?a <seq> <n>");
        return;
    }
    uint32_t around = 2u;
    (void)parse_uint(&cursor, &around);
    if (around > ARACHNID_SPEAK_MAX_RANGE) {
        around = ARACHNID_SPEAK_MAX_RANGE;
    }
    const uint32_t first = first_history_seq(speak);
    const uint32_t last = speak->seq;
    const uint32_t from = seq > around ? (seq - around < first ? first : seq - around) : first;
    const uint32_t to = seq + around > last ? last : seq + around;
    uint32_t matches = 0u;
    if (seq >= first && seq <= last) {
        for (uint32_t at = from; at <= to; ++at) {
            const arachnid_speak_fact_t *fact = find_fact(speak, at);
            if (fact != NULL) {
                reply_fact(speak, fact);
                ++matches;
            }
        }
    }
    if (matches == 0u) {
        char message[64];
        (void)snprintf(message, sizeof(message), "no facts around #%lu", (unsigned long)seq);
        reply_error(speak, message);
        return;
    }
    write_reply_end(speak);
}

static void query_chain(arachnid_speak_t *speak, const char *cursor) {
    uint32_t seq = 0u;
    if (!parse_uint(&cursor, &seq)) {
        reply_error(speak, "usage: ?c <seq> <depth>");
        return;
    }
    uint32_t depth = 3u;
    (void)parse_uint(&cursor, &depth);
    if (depth > 16u) {
        depth = 16u;
    }
    const uint32_t first = first_history_seq(speak);
    if (seq < first || seq > speak->seq) {
        reply_error(speak, "no fact");
        return;
    }
    const arachnid_speak_fact_t *chain[17];
    uint32_t count = 0u;
    const arachnid_speak_fact_t *fact = find_fact(speak, seq);
    if (fact == NULL) {
        reply_error(speak, "no fact");
        return;
    }
    chain[count++] = fact;
    for (uint32_t links = 0u; links < depth && fact->cause != 0u; ++links) {
        const arachnid_speak_fact_t *parent = find_fact(speak, fact->cause);
        if (parent == NULL) {
            break;
        }
        chain[count++] = parent;
        fact = parent;
    }
    for (uint32_t i = count; i > 0u; --i) {
        reply_fact(speak, chain[i - 1u]);
    }
    write_reply_end(speak);
}

static void query_range(arachnid_speak_t *speak, const char *cursor) {
    char key_token[16];
    if (!read_token(&cursor, key_token, sizeof(key_token))) {
        reply_error(speak, "usage: ?r <key|*> <from> <to>");
        return;
    }
    int key = -1;
    if (strcmp(key_token, "*") != 0) {
        key = -2;
        for (uint8_t i = 0u; i < (uint8_t)ARACHNID_SPEAK_KEY_COUNT; ++i) {
            if (strcmp(key_token, s_keys[i]) == 0) {
                key = (int)i;
                break;
            }
        }
        if (key == -2) {
            reply_error(speak, "usage: ?r <key|*> <from> <to>");
            return;
        }
    }
    uint32_t from = 1u;
    uint32_t to = speak->seq;
    (void)parse_uint(&cursor, &from);
    if (!parse_uint(&cursor, &to)) {
        if (to == 0u) {
            to = speak->seq;
        }
    }
    const uint32_t first = first_history_seq(speak);
    const uint32_t last = speak->seq;
    const uint32_t start = from < first ? first : from;
    const uint32_t end = to > last ? last : to;
    if (start > end) {
        reply_error(speak, "no matching facts");
        return;
    }
    uint32_t matches = 0u;
    uint32_t checked = 0u;
    int truncated = 0;
    for (uint32_t at = start; at <= end; ++at) {
        if (checked >= ARACHNID_SPEAK_MAX_RANGE) {
            truncated = 1;
            break;
        }
        ++checked;
        const arachnid_speak_fact_t *fact = find_fact(speak, at);
        if (fact == NULL) {
            continue;
        }
        if (key >= 0 && fact->key != (uint8_t)key) {
            continue;
        }
        reply_fact(speak, fact);
        ++matches;
    }
    if (matches == 0u) {
        reply_error(speak, "no matching facts");
        return;
    }
    if (truncated) {
        char line[ARACHNID_SPEAK_LINE_CAP];
        const int n = snprintf(
            line, sizeof(line), "! range truncated: %lu of %lu facts; narrow the range\r\n",
            (unsigned long)matches, (unsigned long)end - (unsigned long)start + 1UL);
        if (n > 0 && (size_t)n < sizeof(line)) {
            write_reply_line(speak, line, (size_t)n);
        }
    }
    write_reply_end(speak);
}

int arachnid_speak_handle_query(arachnid_speak_t *speak, const char *line) {
    if (line == NULL || line[0] != '?') {
        return 0;
    }
    if (speak == NULL) {
        return 1;
    }
    const char *cursor = line + 1;
    while (*cursor == ' ' || *cursor == '\t') {
        ++cursor;
    }
    char op[8];
    if (!read_token(&cursor, op, sizeof(op))) {
        reply_error(speak, "usage: ?s ?a ?c ?r ?h");
        return 1;
    }
    if (strcmp(op, "s") == 0) {
        query_state(speak);
    } else if (strcmp(op, "h") == 0) {
        static const char help[] = "=?s ?a<seq><n> ?c<seq><depth> ?r<key|*><from><to> ?h\r\n";
        speak_write(speak, help, sizeof(help) - 1u);
        write_reply_end(speak);
    } else if (strcmp(op, "a") == 0) {
        query_around(speak, cursor);
    } else if (strcmp(op, "c") == 0) {
        query_chain(speak, cursor);
    } else if (strcmp(op, "r") == 0) {
        query_range(speak, cursor);
    } else {
        char message[64];
        (void)snprintf(message, sizeof(message), "unknown query ?%s; try ?h", op);
        reply_error(speak, message);
    }
    return 1;
}

int arachnid_speak_console_line(const char *line) {
    if (arachnid_speak_default == NULL || line == NULL || line[0] != '?') {
        return 0;
    }
    return arachnid_speak_handle_query(arachnid_speak_default, line);
}
