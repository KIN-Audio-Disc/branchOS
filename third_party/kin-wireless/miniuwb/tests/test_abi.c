#include "miniuwb/miniuwb_modules.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); return 1; } \
} while (0)

_Static_assert(MINIUWB_ABI_SCHEMA == 1u, "ABI schema drift");
_Static_assert(MU_EVENT_T_WIDTH == 16u, "mu_event_t width drift");
_Static_assert(MU_ACTION_T_WIDTH == 16u, "mu_action_t width drift");
_Static_assert(MU_RANGE_T_WIDTH == 20u, "mu_range_t width drift");
_Static_assert(MU_HEALTH_T_WIDTH == 12u, "mu_health_t width drift");

int main(void)
{
    mu_event_type_t event = MU_EVT_NONE;
    mu_action_type_t action = MU_ACT_NONE;
    mu_state_t state = MU_STATE_UNINIT;
    mu_status_t status = MU_STATUS_OK;

    CHECK(MINIUWB_ABI_VERSION_MAJOR == 0u);
    CHECK(MINIUWB_ABI_VERSION_MINOR == 1u);
    CHECK(MINIUWB_ABI_VERSION_PATCH == 0u);
    CHECK(strcmp(mu_version_string(), "0.1.0") == 0);
    CHECK(strcmp(MINIUWB_ABI_VERSION_STRING, "0.1.0") == 0);

    CHECK(sizeof(mu_event_t) == 16u && sizeof(mu_action_t) == 16u);
    CHECK(sizeof(mu_range_t) == 20u && sizeof(mu_health_t) == 12u);

    CHECK(strcmp(mu_event_name(MU_EVT_NONE), "MU_EVT_NONE") == 0);
    CHECK(strcmp(mu_event_name(MU_EVT_INIT), "MU_EVT_INIT") == 0);
    CHECK(strcmp(mu_event_name(MU_EVT_RESET_DONE), "MU_EVT_RESET_DONE") == 0);
    CHECK(strcmp(mu_event_name(MU_EVT_ROLE_CHANGED), "MU_EVT_ROLE_CHANGED") == 0);
    CHECK(strcmp(mu_event_name(MU_EVT_SESSION_STARTED), "MU_EVT_SESSION_STARTED") == 0);
    CHECK(strcmp(mu_event_name(MU_EVT_SESSION_STOPPED), "MU_EVT_SESSION_STOPPED") == 0);
    CHECK(strcmp(mu_event_name(MU_EVT_RANGING_DONE), "MU_EVT_RANGING_DONE") == 0);
    CHECK(strcmp(mu_event_name(MU_EVT_STALE), "MU_EVT_STALE") == 0);
    CHECK(strcmp(mu_event_name(MU_EVT_TIMEOUT), "MU_EVT_TIMEOUT") == 0);
    CHECK(strcmp(mu_event_name((mu_event_type_t)99), "MU_EVT_UNKNOWN") == 0);

    CHECK(strcmp(mu_status_name(MU_STATUS_OK), "MU_STATUS_OK") == 0);
    CHECK(strcmp(mu_status_name(MU_STATUS_BAD_ARG), "MU_STATUS_BAD_ARG") == 0);
    CHECK(strcmp(mu_status_name(MU_STATUS_STATE), "MU_STATUS_STATE") == 0);
    CHECK(strcmp(mu_status_name(MU_STATUS_FULL), "MU_STATUS_FULL") == 0);
    CHECK(strcmp(mu_status_name(MU_STATUS_BUSY), "MU_STATUS_BUSY") == 0);
    CHECK(strcmp(mu_status_name(MU_STATUS_STALE), "MU_STATUS_STALE") == 0);
    CHECK(strcmp(mu_status_name(MU_STATUS_TIMEOUT), "MU_STATUS_TIMEOUT") == 0);
    CHECK(strcmp(mu_status_name(MU_STATUS_UNSUPPORTED), "MU_STATUS_UNSUPPORTED") == 0);

    CHECK(mu_event_from_name("MU_EVT_RANGING_DONE", &event) == MU_STATUS_OK);
    CHECK(event == MU_EVT_RANGING_DONE);
    CHECK(mu_event_from_name("UNKNOWN_EVENT", &event) == MU_STATUS_BAD_ARG);
    CHECK(mu_status_from_name("MU_STATUS_TIMEOUT", &status) == MU_STATUS_OK);
    CHECK(status == MU_STATUS_TIMEOUT);
    CHECK(mu_action_from_name("MU_ACT_SESSION_STOP", &action) == MU_STATUS_OK);
    CHECK(action == MU_ACT_SESSION_STOP);
    CHECK(mu_state_from_name("MU_STATE_SHUTDOWN", &state) == MU_STATUS_OK);
    CHECK(state == MU_STATE_SHUTDOWN);
    CHECK(mu_action_from_name("UNKNOWN_ACTION", &action) == MU_STATUS_BAD_ARG);
    CHECK(mu_event_from_name(0, &event) == MU_STATUS_BAD_ARG);

    CHECK(MU_FRAME_MAX == 255u && MU_FRAME_MIN_BYTES == 21u);
    CHECK(MU_MAX_SESSIONS == 4u && MU_MAX_PEERS == 8u);
    CHECK(MU_EVENT_QUEUE_DEPTH == 8u && MU_CONVERGENCE_SAMPLES == 4u);
    CHECK(MU_CONVERGENCE_TOLERANCE_TICKS == 12u);
    CHECK(MU_DEFAULT_TIMEOUT_MS == 1000u && MU_DEFAULT_STALE_WINDOW_MS == 250u);
    CHECK(MU_DEFAULT_TICK_MM_Q16 == 262144u && MU_DEADLINE_WRAP_MS == 0xFFFFFFFFu);

    puts("test_abi: ABI widths, generated name tables and version OK");
    return 0;
}
