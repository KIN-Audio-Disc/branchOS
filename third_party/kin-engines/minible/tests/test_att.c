/* SPDX-License-Identifier: BSD-3-Clause */
/* ATT numeric core: bounded appends, prep echo, global handle-slot indexing
 * and MTU/CCCD POD callbacks. */
#include "minible/minible_abi.h"
#include "minible/minible_modules.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            return 1;                                                                  \
        }                                                                              \
    } while (0)

static int bounded_prep_echo(void) {
    mb_engine_t engine;
    CHECK(mb_init(&engine) == MB_OK);
    const uint8_t value[3] = {0x01, 0x02, 0x03};
    CHECK(mb_att_register(&engine, 1, value, 3) == MB_OK);
    CHECK(mb_att_register(&engine, 2, NULL, 0) == MB_OK); /* CCCD declaration */

    uint8_t pdu[] = {0x16, 0x02, 0x00, 0x00, 0x00, 0xAA, 0xBB, 0xCC};
    uint8_t rsp[16];
    mb_event_t events[2];
    int32_t rsp_len = 0;
    int32_t event_count = 0;
    /* A short cap must produce no partial echo at all. */
    CHECK(mb_att_process(&engine, 2, pdu, sizeof(pdu), rsp, 7, &rsp_len,
                         events, 2, &event_count) == MB_ERR_FULL);
    CHECK(rsp_len == 0);

    CHECK(mb_att_process(&engine, 2, pdu, sizeof(pdu), rsp, sizeof(rsp), &rsp_len,
                         events, 2, &event_count) == MB_OK);
    CHECK(rsp_len == 8 && memcmp(rsp, pdu, 8) == 0);

    const uint8_t exec[] = {0x18, 0x01};
    CHECK(mb_att_process(&engine, 2, exec, sizeof(exec), rsp, sizeof(rsp), &rsp_len,
                         events, 2, &event_count) == MB_OK);
    CHECK(rsp_len == 1 && rsp[0] == 0x19);
    return 0;
}

static int global_handle_slot_indexing(void) {
    mb_engine_t engine;
    CHECK(mb_init(&engine) == MB_OK);
    const uint8_t low[2] = {0x11, 0x22};
    const uint8_t high[2] = {0xEE, 0xFF};
    CHECK(mb_att_register(&engine, 1, low, 2) == MB_OK);
    CHECK(mb_att_register(&engine, MB_LIMIT_ATTR_COUNT, high, 2) == MB_OK);
    CHECK(mb_att_slot(1) == 0 && mb_att_slot(MB_LIMIT_ATTR_COUNT) == MB_LIMIT_ATTR_COUNT - 1);
    CHECK(mb_att_slot(0) == -1 && mb_att_slot(MB_LIMIT_ATTR_COUNT + 1) == -1);

    const uint8_t write[5] = {0x12, 0x30, 0x00, 0x01, 0x02};
    uint8_t rsp[16];
    mb_event_t events[2];
    int32_t rsp_len = 0;
    int32_t event_count = 0;
    CHECK(mb_att_process(&engine, MB_LIMIT_ATTR_COUNT, write, sizeof(write),
                         rsp, sizeof(rsp), &rsp_len, events, 2, &event_count) == MB_OK);
    CHECK(rsp_len == 1 && rsp[0] == 0x13);
    const uint8_t read[3] = {0x0A, 0x01, 0x00};
    CHECK(mb_att_process(&engine, 1, read, sizeof(read), rsp, sizeof(rsp), &rsp_len,
                         events, 2, &event_count) == MB_OK);
    CHECK(rsp_len == 3 && rsp[1] == 0x11 && rsp[2] == 0x22);
    /* An unregistered handle in between must not alias either slot. */
    const uint8_t read_unregistered[3] = {0x0A, 47, 0x00};
    CHECK(mb_att_process(&engine, 47, read_unregistered, sizeof(read_unregistered),
                         rsp, sizeof(rsp), &rsp_len,
                         events, 2, &event_count) == MB_OK);
    CHECK(rsp_len == 5 && rsp[0] == 0x01 && rsp[4] == MB_LIMIT_ATT_ERR_INVALID_PDU);
    return 0;
}

static int mtu_and_cccd_callbacks(void) {
    mb_engine_t engine;
    CHECK(mb_init(&engine) == MB_OK);
    CHECK(mb_att_register(&engine, 3, NULL, 0) == MB_OK);
    uint8_t rsp[16];
    mb_event_t events[2];
    int32_t rsp_len = 0;
    int32_t event_count = 0;

    const uint8_t mtu_req[3] = {0x02, 0xF7, 0x00};
    CHECK(mb_att_process(&engine, 3, mtu_req, sizeof(mtu_req), rsp, sizeof(rsp), &rsp_len,
                         events, 2, &event_count) == MB_OK);
    CHECK(event_count == 1 && events[0].type == MB_EVT_MTU_UPDATED);
    CHECK(events[0].value == MB_LIMIT_MAX_MTU);
    CHECK(rsp_len == 3 && rsp[0] == 0x03 && rsp[1] == 0xF7 && rsp[2] == 0x00);

    const uint8_t cccd_write[5] = {0x12, 0x03, 0x00, 0x01, 0x00};
    CHECK(mb_att_process(&engine, 3, cccd_write, sizeof(cccd_write), rsp, sizeof(rsp),
                         &rsp_len, events, 2, &event_count) == MB_OK);
    CHECK(event_count == 1 && events[0].type == MB_EVT_CCCD_CHANGED);
    CHECK(events[0].value == MB_LIMIT_CCCD_NOTIFY);
    CHECK(mb_att_cccd_enabled(&engine, 3, MB_LIMIT_CCCD_NOTIFY) == 1);
    CHECK(mb_att_cccd_enabled(&engine, 3, MB_LIMIT_CCCD_INDICATE) == 0);
    return 0;
}

int main(void) {
    if (bounded_prep_echo() != 0 || global_handle_slot_indexing() != 0 ||
        mtu_and_cccd_callbacks() != 0) {
        return 1;
    }
    printf("att: 3 cases OK (bounded append, global slots, MTU/CCCD events)\n");
    return 0;
}
