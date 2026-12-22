/* ---- TLV records: the state channel -----------------------------------
 *
 * A record op's payload is repeated
 *
 *   id u8, width u8, value[width]
 *
 * little-endian, field by field, never a struct cast. The record's extent IS the
 * flagged extension walk's u8 payload length, so the payload carries no length
 * of its own and NO GLOBAL VERSION BYTE exists: an id plus its width identifies
 * a field, and a reader SKIPS an id it does not know by that width, which is
 * what makes a field appended later non-breaking. Nothing here allocates, and
 * there is no floating point on the path.
 */
typedef struct {
    uint8_t id;
    uint8_t width; /* declared value bytes; 0 = self-describing, i.e. the wire's
                    * own width byte is the value's length (str8) */
    const char *name;
} kdp_record_field;

enum {
    KDP_RECORD_OK = 0,
    KDP_RECORD_BAD_ARG,   /* an id the record does not declare, or a width that
                           * disagrees with the type the caller wrote */
    KDP_RECORD_FULL,      /* the caller's buffer cannot hold it: nothing written */
    KDP_RECORD_MALFORMED  /* not a well-formed (id, width, value) walk */
};

typedef struct {
    uint8_t *buf; /* caller-owned, >= cap bytes */
    size_t cap;
    size_t len; /* record bytes committed so far */
    const kdp_record_field *fields;
    size_t count;
} kdp_record_writer;

typedef struct {
    const uint8_t *buf;
    size_t len; /* the record's extent, never more */
    size_t at;  /* walk position; at == len at the record's end */
} kdp_record_reader;

/* A field row by id, or NULL when the table does not declare it. */
static inline const kdp_record_field *kdp_record_find(const kdp_record_field *fields,
                                                      size_t count, uint8_t id) {
    size_t i;

    if (fields == NULL) {
        return NULL;
    }
    for (i = 0U; i < count; ++i) {
        if (fields[i].id == id) {
            return &fields[i];
        }
    }
    return NULL;
}

static inline int kdp_record_init(kdp_record_writer *w, uint8_t *buf, size_t cap,
                                  const kdp_record_field *fields, size_t count) {
    if (w == NULL || buf == NULL || fields == NULL || count == 0U) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    w->buf = buf;
    w->cap = cap;
    w->len = 0U;
    w->fields = fields;
    w->count = count;
    return (int)KDP_RECORD_OK;
}

/* The record's byte count: the number the extension walk's u8 length byte must
 * carry, so no producer computes it by hand. */
static inline size_t kdp_record_len(const kdp_record_writer *w) {
    return (w == NULL) ? 0U : w->len;
}

/* One field's (id, width) header. An id the record does not declare, or a width
 * the table does not have for it, is refused with NOTHING written. */
static inline int kdp_record_head(kdp_record_writer *w, uint8_t id, uint8_t width) {
    const kdp_record_field *field;

    if (w == NULL || w->buf == NULL) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    field = kdp_record_find(w->fields, w->count, id);
    if (field == NULL || field->width != width) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    if (w->cap < w->len || w->cap - w->len < 2U + (size_t)width) {
        return (int)KDP_RECORD_FULL;
    }
    w->buf[w->len] = id;
    w->buf[w->len + 1U] = width;
    w->len += 2U;
    return (int)KDP_RECORD_OK;
}

/* One u8 field: 1 wire byte. */
static inline int kdp_record_put_u8(kdp_record_writer *w, uint8_t id, uint8_t value) {
    int rc = kdp_record_head(w, id, 1U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(value & 0xFFU);
    w->len += 1U;
    return (int)KDP_RECORD_OK;
}

/* One i16 field: 2 wire bytes, little-endian, byte by byte. */
static inline int kdp_record_put_i16(kdp_record_writer *w, uint8_t id, int16_t value) {
    uint16_t bits = (uint16_t)value;
    int rc = kdp_record_head(w, id, 2U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(bits & 0xFFU);
    w->buf[w->len + 1U] = (uint8_t)((bits >> 8) & 0xFFU);
    w->len += 2U;
    return (int)KDP_RECORD_OK;
}

/* One u16 field: 2 wire bytes. */
static inline int kdp_record_put_u16(kdp_record_writer *w, uint8_t id, uint16_t value) {
    int rc = kdp_record_head(w, id, 2U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(value & 0xFFU);
    w->buf[w->len + 1U] = (uint8_t)((value >> 8) & 0xFFU);
    w->len += 2U;
    return (int)KDP_RECORD_OK;
}

/* One u32 field: 4 wire bytes. */
static inline int kdp_record_put_u32(kdp_record_writer *w, uint8_t id, uint32_t value) {
    int rc = kdp_record_head(w, id, 4U);

    if (rc != (int)KDP_RECORD_OK) {
        return rc;
    }
    w->buf[w->len] = (uint8_t)(value & 0xFFU);
    w->buf[w->len + 1U] = (uint8_t)((value >> 8) & 0xFFU);
    w->buf[w->len + 2U] = (uint8_t)((value >> 16) & 0xFFU);
    w->buf[w->len + 3U] = (uint8_t)((value >> 24) & 0xFFU);
    w->len += 4U;
    return (int)KDP_RECORD_OK;
}

/* One i32 field: 4 wire bytes. */
static inline int kdp_record_put_i32(kdp_record_writer *w, uint8_t id, int32_t value) {
    return kdp_record_put_u32(w, id, (uint32_t)value);
}

/* One str8 field: the wire's width byte IS the byte count, so the value is
 * exactly those bytes (UTF-8 for a label, no NUL needed). A length the u8 cannot
 * express, or one the buffer cannot hold, is refused whole with nothing
 * written. */
static inline int kdp_record_put_str8(kdp_record_writer *w, uint8_t id,
                                      const char *bytes, size_t count) {
    const kdp_record_field *field;
    size_t i;

    if (w == NULL || w->buf == NULL || (bytes == NULL && count != 0U)) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    field = kdp_record_find(w->fields, w->count, id);
    if (field == NULL || field->width != 0U) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    if (count > 255U) {
        return (int)KDP_RECORD_FULL;
    }
    if (w->cap < w->len || w->cap - w->len < 2U + count) {
        return (int)KDP_RECORD_FULL;
    }
    w->buf[w->len] = id;
    w->buf[w->len + 1U] = (uint8_t)count;
    w->len += 2U;
    for (i = 0U; i < count; ++i) {
        w->buf[w->len + i] = (uint8_t)bytes[i];
    }
    w->len += count;
    return (int)KDP_RECORD_OK;
}

/* Walk one field. Returns 1 when a field was consumed (an id the table does not
 * declare is STILL consumed, skipped by the wire's own declared width), 0 when
 * the record ended exactly here, and -1 when the bytes are not a well-formed
 * (id, width, value[width]) walk. A known id whose declared width disagrees with
 * the table is malformed; a declared width of 0 is self-describing, so any width
 * is accepted for it. */
static inline int kdp_record_next(kdp_record_reader *r, const kdp_record_field *fields,
                                  size_t count, uint8_t *id, uint8_t *width,
                                  const uint8_t **value) {
    size_t left;
    uint8_t declared;
    const kdp_record_field *field;

    if (id != NULL) {
        *id = 0U;
    }
    if (width != NULL) {
        *width = 0U;
    }
    if (value != NULL) {
        *value = NULL;
    }
    if (r == NULL || r->at > r->len) {
        return -1;
    }
    left = r->len - r->at;
    if (left == 0U) {
        return 0;
    }
    if (r->buf == NULL || left < 2U) {
        return -1;
    }
    declared = r->buf[r->at + 1U];
    if (left - 2U < (size_t)declared) {
        return -1;
    }
    field = kdp_record_find(fields, count, r->buf[r->at]);
    if (field != NULL && field->width != 0U && field->width != declared) {
        return -1;
    }
    if (id != NULL) {
        *id = r->buf[r->at];
    }
    if (width != NULL) {
        *width = declared;
    }
    if (value != NULL) {
        *value = r->buf + r->at + 2U;
    }
    r->at += 2U + (size_t)declared;
    return 1;
}

/* Validate a whole record and report ITS END: the extent the walk consumed,
 * which must equal the extent the caller declared. A partial triple, or a width
 * that overruns the record, is MALFORMED - never a guessed length. */
static inline int kdp_record_span(const uint8_t *buf, size_t len,
                                  const kdp_record_field *fields, size_t count,
                                  size_t *end) {
    kdp_record_reader r;
    int rc;

    if (buf == NULL && len != 0U) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    r.buf = buf;
    r.len = len;
    r.at = 0U;
    do {
        rc = kdp_record_next(&r, fields, count, NULL, NULL, NULL);
    } while (rc == 1);
    if (rc != 0) {
        return (int)KDP_RECORD_MALFORMED;
    }
    if (end != NULL) {
        *end = r.at;
    }
    return (int)KDP_RECORD_OK;
}

/* Open a record for reading: OK only when the WHOLE span is a well-formed walk,
 * so a caller cannot read past a truncated record. */
static inline int kdp_record_open(kdp_record_reader *r, const uint8_t *buf, size_t len,
                                  const kdp_record_field *fields, size_t count) {
    int rc;

    if (r == NULL) {
        return (int)KDP_RECORD_BAD_ARG;
    }
    r->buf = buf;
    r->len = len;
    r->at = 0U;
    rc = kdp_record_span(buf, len, fields, count, NULL);
    return rc;
}

/* A field's value as an integer: little-endian, 1..4 bytes, byte by byte and
 * never a cast of a wider object at the buffer. `width` is the record's own
 * width byte, so an unknown id can be read without any table. */
static inline uint32_t kdp_record_get_u(const uint8_t *value, uint8_t width) {
    uint32_t out = 0U;
    uint8_t i;

    if (value == NULL || width == 0U || width > 4U) {
        return 0U;
    }
    for (i = 0U; i < width; ++i) {
        out |= (uint32_t)value[i] << (8U * i);
    }
    return out;
}

/* The same bytes as a SIGNED value of that width: the top bit of the last byte
 * is sign-extended, so a 2-byte 0xFFFF reads as -1 and not as 65535. */
static inline int32_t kdp_record_get_i(const uint8_t *value, uint8_t width) {
    uint32_t raw;

    if (value == NULL || width == 0U || width > 4U) {
        return 0;
    }
    raw = kdp_record_get_u(value, width);
    if (width < 4U && (raw & ((uint32_t)1U << (8U * width - 1U))) != 0U) {
        raw |= ~((((uint32_t)1U) << (8U * width)) - 1U);
    }
    return (int32_t)raw;
}
