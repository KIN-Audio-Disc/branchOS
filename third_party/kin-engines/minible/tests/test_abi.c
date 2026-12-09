/* SPDX-License-Identifier: BSD-3-Clause */
/* ABI shape: generated enum values and struct widths, status names and the
 * init/shutdown boundary. */
#include "minible/minible_abi.h"
#include "minible_version.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            return 1;                                                                  \
        }                                                                              \
    } while (0)

_Static_assert(sizeof(mb_event_t) == MB_ABI_BYTES_MB_EVENT_T, "mb_event_t width drift");
_Static_assert(sizeof(mb_action_t) == MB_ABI_BYTES_MB_ACTION_T, "mb_action_t width drift");
_Static_assert(sizeof(mb_hci_frame_t) == MB_ABI_BYTES_MB_HCI_FRAME_T,
               "mb_hci_frame_t width drift");
_Static_assert(sizeof(mb_health_t) == MB_ABI_BYTES_MB_HEALTH_T, "mb_health_t width drift");

static const struct {
    int32_t value;
    const char *name;
} kNames[] = {
#include "abi/generated/minible_events.inc"
};

static const struct {
    int32_t value;
    const char *name;
} kStatuses[] = {
#include "abi/generated/minible_status.inc"
};

static const char *name_of(int32_t value, const char *prefix) {
    const size_t prefix_len = strlen(prefix);
    for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
        if (kNames[i].value == value && strncmp(kNames[i].name, prefix, prefix_len) == 0) {
            return kNames[i].name;
        }
    }
    return "UNKNOWN";
}

int main(void) {
    CHECK(MB_LIMIT_SLOT_COUNT == 4 && MB_LIMIT_ADDR_LEN == 6 && MB_LIMIT_LTK_LEN == 16);
    CHECK(MB_EVT_CONNECT_IND == 3 && MB_ACT_ADV_RESTART == 1);
    CHECK(MB_STATE_CONNECTED == 3 && MB_SLOT_FREE == 0);
    CHECK(strcmp(name_of(MB_EVT_CONNECT_IND, "MB_EVT_"), "MB_EVT_CONNECT_IND") == 0);
    CHECK(strcmp(name_of(MB_ACT_ADV_RESTART, "MB_ACT_"), "MB_ACT_ADV_RESTART") == 0);
    CHECK(strcmp(name_of(999, "MB_EVT_"), "UNKNOWN") == 0);

    int32_t status_named = 0;
    for (size_t i = 0; i < sizeof(kStatuses) / sizeof(kStatuses[0]); ++i) {
        if (kStatuses[i].value == MB_ERR_FULL &&
            strcmp(kStatuses[i].name, "MB_ERR_FULL") == 0) {
            status_named = 1;
        }
    }
    CHECK(status_named == 1);

    CHECK(MINIBLE_VERSION_MAJOR == MB_ABI_VERSION_MAJOR);
    CHECK(MINIBLE_VERSION_MINOR == MB_ABI_VERSION_MINOR);
    CHECK(MINIBLE_VERSION_PATCH == MB_ABI_VERSION_PATCH);
    const int32_t expected_version = (MB_ABI_VERSION_MAJOR << 16) |
                                     (MB_ABI_VERSION_MINOR << 8) | MB_ABI_VERSION_PATCH;
    CHECK(mb_abi_version() == expected_version);

    mb_engine_t engine;
    CHECK(mb_init(NULL) == MB_ERR_BAD_ARG);
    CHECK(mb_init(&engine) == MB_OK);
    CHECK(engine.ready == 1 && engine.lifecycle.state == MB_STATE_IDLE);
    CHECK(engine.att.mtu == MB_LIMIT_DEFAULT_MTU);
    CHECK(mb_shutdown(&engine) == MB_OK);
    CHECK(engine.ready == 0 && engine.lifecycle.state == MB_STATE_SHUTDOWN);
    mb_event_t event;
    memset(&event, 0, sizeof(event));
    event.type = MB_EVT_CONNECT_IND;
    event.handle = 1;
    CHECK(mb_lifecycle_step(&engine, &event, NULL, 0) == MB_ERR_STATE);
    mb_health_t health;
    CHECK(mb_health_get(&engine, &health) == MB_OK);
    CHECK(health.init_calls == 1 && health.shutdown_calls == 1);
    printf("abi: widths, enums, status names and lifecycle boundary OK\n");
    return 0;
}
