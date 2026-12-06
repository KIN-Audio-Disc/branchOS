/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * power_probe.c — implementation adopted by power_probe.h in firmware builds.
 *
 * Do not compile this as a standalone translation unit: the header includes it
 * once under AP510_POWER_PROBE_FIRMWARE. That adoption is deliberate — the
 * image source list is owner-gated and outside this lane's contract, while the
 * hook sites must emit without a link change.
 *
 * No printf, no floats, no allocation, no blocking RTT mode. The only shared
 * state read is the RTT up-ring write offset, which already advances on every
 * non-blocking write and gives a monotonic <seq> without a new global symbol.
 */
#ifndef POWER_PROBE_C_ADOPTED
#define POWER_PROBE_C_ADOPTED

#include <stddef.h>

#if defined(AP510_POWER_PROBE_FIRMWARE)

#define POWER_PROBE_LINE_MAX 80U

static inline size_t power_probe_put_bytes(char *line, size_t at, const char *token, size_t limit) {
    size_t i = 0U;

    while (token[i] != '\0' && i < limit && at < POWER_PROBE_LINE_MAX - 1U) {
        line[at++] = token[i++];
    }
    return at;
}

static inline size_t power_probe_put_u32(char *line, size_t at, uint32_t value) {
    char digits[10U];
    size_t count = 0U;

    do {
        digits[count++] = (char)('0' + (value % 10U));
        value /= 10U;
    } while (value != 0U && count < sizeof(digits));

    while (count > 0U && at < POWER_PROBE_LINE_MAX - 1U) {
        line[at++] = digits[--count];
    }
    return at;
}

/* Scenario labels are tokens: no spaces, no quotes, no control characters. */
static inline size_t power_probe_put_scenario(char *line, size_t at, const char *id) {
    size_t i = 0U;

    if (id == NULL) {
        return power_probe_put_bytes(line, at, "UNKNOWN", 7U);
    }
    while (id[i] != '\0' && i < 16U && at < POWER_PROBE_LINE_MAX - 1U) {
        const char c = id[i];

        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-') {
            line[at++] = c;
        }
        ++i;
    }
    if (at == 0U) {
        return power_probe_put_bytes(line, at, "UNKNOWN", 7U);
    }
    return at;
}

static inline void power_probe_emit(char *line, size_t at) {
    if (at >= POWER_PROBE_LINE_MAX - 2U) {
        at = POWER_PROBE_LINE_MAX - 3U;
    }
    line[at++] = '\r';
    line[at++] = '\n';
    (void)SEGGER_RTT_Write(0U, line, (uint32_t)at);
}

static inline uint32_t power_probe_cycles_now(void) {
    return ap510_as_timing_now_cycles();
}

static inline uint32_t power_probe_cycles_delta(uint32_t start, uint32_t end) {
    return ap510_as_timing_elapsed_cycles(start, end);
}

/* DWT-derived microseconds. A zero clock means zero; nothing is guessed. */
static inline uint32_t power_probe_stimer_us(void) {
    const uint32_t hz = ap510_as_timing_freq_hz();
    const uint32_t cycles = power_probe_cycles_now();

    return (hz != 0U) ? (uint32_t)(((uint64_t)cycles * 1000000ULL) / (uint64_t)hz) : 0U;
}

static inline uint32_t power_probe_sequence(void) {
    return s_rtt_cb.aUp[0].WrOff;
}

static inline void power_probe_mark(uint8_t state, uint32_t dwt_delta, uint32_t count,
                                    const char *unit) {
    char line[POWER_PROBE_LINE_MAX];
    size_t at = 0U;

    if (state >= (uint8_t)AP510_POWER_STATE_COUNT) {
        state = (uint8_t)AP510_PWR_UNKNOWN;
    }
    if (unit == NULL) {
        unit = AP510_POWER_UNIT_NONE;
    }
    at = power_probe_put_bytes(line, at, AP510_POWER_MARKER, 4U);
    line[at++] = ' ';
    at = power_probe_put_u32(line, at, power_probe_sequence());
    line[at++] = ' ';
    at = power_probe_put_u32(line, at, power_probe_stimer_us());
    line[at++] = ' ';
    at = power_probe_put_u32(line, at, (uint32_t)state);
    line[at++] = ' ';
    at = power_probe_put_u32(line, at, dwt_delta);
    line[at++] = ' ';
    at = power_probe_put_u32(line, at, count);
    line[at++] = ' ';
    at = power_probe_put_bytes(line, at, unit, 8U);
    power_probe_emit(line, at);

#if defined(AP510_POWER_PROBE_GPIO)
    power_probe_gpio_strobe((uint8_t)(state & 0x0FU), 1U);
    power_probe_gpio_strobe((uint8_t)(state & 0x0FU), 0U);
#endif
}

static inline void power_probe_begin(const char *scenario_id) {
    char line[POWER_PROBE_LINE_MAX];
    size_t at = power_probe_put_bytes(line, 0U, AP510_POWER_BEGIN, 8U);

    line[at++] = ' ';
    at = power_probe_put_scenario(line, at, scenario_id);
    power_probe_emit(line, at);
}

static inline void power_probe_end(const char *scenario_id) {
    char line[POWER_PROBE_LINE_MAX];
    size_t at = power_probe_put_bytes(line, 0U, AP510_POWER_END, 7U);

    line[at++] = ' ';
    at = power_probe_put_scenario(line, at, scenario_id);
    power_probe_emit(line, at);
}

#if defined(AP510_POWER_PROBE_GPIO)
/* Weak, inert default. A board provides the real 4-state + strobe write. */
#if defined(__GNUC__)
__attribute__((weak))
#endif
void power_probe_gpio_strobe(uint8_t state_bits, uint8_t asserted) {
    (void)state_bits;
    (void)asserted;
}
#endif

#endif /* AP510_POWER_PROBE_FIRMWARE */
#endif /* POWER_PROBE_C_ADOPTED */
