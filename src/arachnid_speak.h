/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Arachnid Speak — words for logical state, on the device side.
 *
 * The device keeps one small state vector (nine integer keys) and emits a
 * verb plus one state change per fact. It never formats prose and never
 * chooses a verbosity level: words are attached to state on the reading side
 * (KIN-AGENTS/extensions/arachnid/words.mjs).
 *
 * Wire lines on RTT channel 0:
 *   A0 branchos/apollo510d w1
 *   S ble=0 status=0 radio=0 opmode=0 adv=0 ipc=0 sync=0 ui=0 kdp=0
 *   #<seq>+<tickDelta> <verb> <key>=<value>[ ~<causeSeq>]
 *   =S ... / =#... / =.               query replies (terminator =.)
 *   ! error / =.                      query errors
 *
 * Queries accepted on the RTT down channel:
 *   ?s  ?a <seq> <n>  ?c <seq> <depth>  ?r <key|*> <from> <to>  ?h
 *
 * No heap, no float, fixed 32-fact history ring (512 B). The write callback is
 * injected so host tests prove the wire syntax without a probe or RTT.
 */
#ifndef ARACHNID_SPEAK_H
#define ARACHNID_SPEAK_H

#include <stddef.h>
#include <stdint.h>

#define ARACHNID_SPEAK_DEVICE "branchos/apollo510d"
#define ARACHNID_SPEAK_WORDS_VERSION "w1"
#define ARACHNID_SPEAK_HISTORY 32u
#define ARACHNID_SPEAK_LINE_CAP 160u
#define ARACHNID_SPEAK_MAX_RANGE 120u

typedef enum {
    ARACHNID_SPEAK_BLE = 0,
    ARACHNID_SPEAK_STATUS,
    ARACHNID_SPEAK_RADIO,
    ARACHNID_SPEAK_OPMODE,
    ARACHNID_SPEAK_ADV,
    ARACHNID_SPEAK_IPC,
    ARACHNID_SPEAK_SYNC,
    ARACHNID_SPEAK_UI,
    ARACHNID_SPEAK_KDP,
    ARACHNID_SPEAK_KEY_COUNT
} arachnid_speak_key_t;

typedef enum {
    ARACHNID_SPEAK_BOOT = 0,
    ARACHNID_SPEAK_SET,
    ARACHNID_SPEAK_TRY,
    ARACHNID_SPEAK_OK,
    ARACHNID_SPEAK_FAIL,
    ARACHNID_SPEAK_START,
    ARACHNID_SPEAK_STOP,
    ARACHNID_SPEAK_RESET,
    ARACHNID_SPEAK_FAULT,
    ARACHNID_SPEAK_TRIP,
    ARACHNID_SPEAK_SEND,
    ARACHNID_SPEAK_DROP,
    ARACHNID_SPEAK_VERB_COUNT
} arachnid_speak_verb_t;

typedef int (*arachnid_speak_write_fn)(void *ctx, const void *bytes, size_t len);

typedef struct {
    uint32_t seq;
    uint32_t tick;
    uint32_t cause;
    uint8_t verb;
    uint8_t key;
    int32_t value;
} arachnid_speak_fact_t;

typedef struct {
    arachnid_speak_write_fn write;
    void *ctx;
    uint32_t seq;
    uint32_t tick;
    uint8_t has_tick;
    int32_t state[ARACHNID_SPEAK_KEY_COUNT];
    arachnid_speak_fact_t facts[ARACHNID_SPEAK_HISTORY];
} arachnid_speak_t;

/* The image owns one global instance; modules without the pointer can use the
 * emit helper below, which is a no-op until main binds the pointer. */
extern arachnid_speak_t *arachnid_speak_default;

/* Reset state/history and bind the writer. `write` must not be NULL. */
void arachnid_speak_init(arachnid_speak_t *speak, arachnid_speak_write_fn write, void *ctx);

/* Bind the same instance to SEGGER_RTT_Write on channel 0 (firmware only). */
void arachnid_speak_init_rtt(arachnid_speak_t *speak);

/* Emit header + current state snapshot at boot. Returns bytes written (or 0). */
void arachnid_speak_boot(arachnid_speak_t *speak, uint32_t tick);

/* Apply one state change, record it in the history ring and emit one line.
 * Returns the new seq (0 when the input is out of range). */
uint32_t arachnid_speak_event(arachnid_speak_t *speak, uint8_t verb, uint8_t key, int32_t value,
                              uint32_t tick, uint32_t cause);

/* Same as arachnid_speak_event on arachnid_speak_default; returns 0 when unbound. */
uint32_t arachnid_speak_emit(uint8_t verb, uint8_t key, int32_t value, uint32_t tick,
                             uint32_t cause);

/* True when `line` is a Speak query; always writes a reply batch ending =. */
int arachnid_speak_handle_query(arachnid_speak_t *speak, const char *line);

/* Strong override of the RTT console hook (src/segger_rtt.c owns the weak
 * default). Handles only lines starting with '?'. */
int arachnid_speak_console_line(const char *line);

/* Key/verb names, exposed for tests and host tools. */
const char *arachnid_speak_key_name(uint8_t key);
const char *arachnid_speak_verb_name(uint8_t verb);

#endif /* ARACHNID_SPEAK_H */
