#include "miniuwb/miniuwb_modules.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); return 1; } \
} while (0)

#ifndef MINIUWB_FIXTURE_DIR
#error "MINIUWB_FIXTURE_DIR must name the generated fixture directory"
#endif

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') { return c - '0'; }
    if (c >= 'a' && c <= 'f') { return c - 'a' + 10; }
    return -1;
}

static void from_hex(const char *hex, uint8_t *out, size_t count)
{
    size_t i;
    for (i = 0u; i < count; ++i) {
        int high = hex_nibble(hex[i * 2u]);
        int low = hex_nibble(hex[i * 2u + 1u]);
        out[i] = (uint8_t)((high << 4) | low);
    }
}

static int run_fixture(const char *name)
{
    char path[512];
    char line[512];
    char type[32], role[32], status_name[32], event_name[32], hex[64];
    unsigned index, flags, session_id, peer_id, event_session;
    unsigned long now_ms, value;
    FILE *file;
    mu_engine_t engine;
    mu_action_t action;
    mu_event_t event;
    mu_status_t expected_status;
    mu_event_type_t expected_event;
    mu_action_type_t parsed_action;
    mu_state_t parsed_role;
    int steps = 0;

    snprintf(path, sizeof path, "%s/%s.golden.txt", MINIUWB_FIXTURE_DIR, name);
    file = fopen(path, "r");
    if (file == 0) {
        printf("FAIL cannot open %s\n", path);
        return 1;
    }
    mu_engine_zero(&engine);
    while (fgets(line, sizeof line, file) != 0) {
        uint8_t expected[MU_FRAME_MIN_BYTES];
        uint8_t frame[MU_FRAME_MAX];
        size_t length;
        size_t i;
        mu_status_t parsed;
        mu_health_t health;

        if (line[0] == '#' || line[0] == '\n') {
            continue;
        }
        if (strncmp(line, "schema ", 7) == 0) {
            CHECK(strncmp(line + 7, "1\n", 2) == 0);
            continue;
        }
        if (strncmp(line, "abi ", 4) == 0) {
            CHECK(strncmp(line + 4, "0.1.0\n", 6) == 0);
            continue;
        }
        if (strncmp(line, "frame ", 6) == 0) {
            CHECK(strstr(line, "min=21 max=255 checksum=xor") != 0);
            continue;
        }
        if (strncmp(line, "step ", 5) != 0) {
            printf("FAIL unexpected fixture line: %s", line);
            return 1;
        }
        {
            int fields = sscanf(line,
                "step %u type=%31s role=%31s flags=%u session_id=%u peer_id=%u "
                "now_ms=%lu value=%lu bytes=%63s status=%31s event=%31s "
                "event_session=%u",
                &index, type, role, &flags, &session_id, &peer_id,
                &now_ms, &value, hex, status_name, event_name, &event_session);
            CHECK(fields == 12);
            CHECK(index == (unsigned)steps + 1u);
        }
        CHECK(strlen(hex) == MU_FRAME_MIN_BYTES * 2u);
        from_hex(hex, expected, sizeof expected);

        CHECK(mu_action_from_name(type, &parsed_action) == MU_STATUS_OK);
        CHECK(mu_state_from_name(role, &parsed_role) == MU_STATUS_OK);
        action.type = (uint8_t)parsed_action;
        action.role = (uint8_t)parsed_role;
        CHECK(mu_status_from_name(status_name, &expected_status) == MU_STATUS_OK);
        CHECK(mu_event_from_name(event_name, &expected_event) == MU_STATUS_OK);
        action.flags = (uint8_t)flags;
        action.reserved0 = 0u;
        action.session_id = (uint16_t)session_id;
        action.peer_id = (uint16_t)peer_id;
        action.now_ms = (uint32_t)now_ms;
        action.value = (uint32_t)value;

        length = mu_frame_encode(frame, sizeof frame, &action);
        CHECK(length == MU_FRAME_MIN_BYTES);
        for (i = 0u; i < length; ++i) {
            CHECK(frame[i] == expected[i]);
        }

        parsed = mu_dispatch(&engine, &action, &event);
        CHECK(parsed == expected_status);
        CHECK(event.type == (uint8_t)expected_event);
        CHECK(event.session_id == (uint16_t)event_session);
        CHECK(mu_health(&engine, &health) == MU_STATUS_OK);
        if (event.type != (uint8_t)MU_EVT_NONE) {
            CHECK(event.state == health.state);
        }
        ++steps;
    }
    fclose(file);
    CHECK(steps > 0);
    printf("test_golden: %s OK (%d steps replayed)\n", name, steps);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        return run_fixture(argv[1]);
    }
    if (argc != 1) {
        printf("usage: test_golden [regression-name]\n");
        return 1;
    }
    return run_fixture("init_reset")
        | run_fixture("anchor_tag_switch")
        | run_fixture("session_start_stop")
        | run_fixture("integer_tick_convergence")
        | run_fixture("stale_timeout_refusal")
        | run_fixture("command_framing");
}
