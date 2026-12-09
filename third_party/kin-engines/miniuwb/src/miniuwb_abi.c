#include "miniuwb/miniuwb_modules.h"

typedef struct mu_name_pair {
    uint8_t value;
    const char *name;
} mu_name_pair_t;

#define MU_EVENT_X(name, value, text) { (uint8_t)(value), text },
static const mu_name_pair_t mu_event_names[] = { MU_EVENT_TABLE };
#undef MU_EVENT_X

#define MU_STATUS_X(name, value, text) { (uint8_t)(value), text },
static const mu_name_pair_t mu_status_names[] = { MU_STATUS_TABLE };
#undef MU_STATUS_X

static const char *const mu_state_names[] = {
    "MU_STATE_UNINIT", "MU_STATE_IDLE", "MU_STATE_ANCHOR",
    "MU_STATE_TAG", "MU_STATE_SHUTDOWN"
};

static const char *const mu_action_names[] = {
    "MU_ACT_NONE", "MU_ACT_INIT", "MU_ACT_RESET", "MU_ACT_SET_ROLE",
    "MU_ACT_SESSION_START", "MU_ACT_SESSION_STOP", "MU_ACT_OBSERVE",
    "MU_ACT_TICK", "MU_ACT_SHUTDOWN"
};

static int mu_streq(const char *a, const char *b)
{
    size_t i = 0;
    if (a == 0 || b == 0) {
        return 0;
    }
    while (a[i] != 0 && b[i] != 0) {
        if (a[i] != b[i]) {
            return 0;
        }
        ++i;
    }
    return a[i] == 0 && b[i] == 0;
}

static const char *mu_lookup(const mu_name_pair_t *table, size_t count,
                             uint8_t value, const char *fallback)
{
    size_t i;
    for (i = 0; i < count; ++i) {
        if (table[i].value == value) {
            return table[i].name;
        }
    }
    return fallback;
}

const char *mu_event_name(mu_event_type_t event)
{
    return mu_lookup(mu_event_names, sizeof mu_event_names / sizeof mu_event_names[0],
                     (uint8_t)event, "MU_EVT_UNKNOWN");
}

const char *mu_status_name(mu_status_t status)
{
    return mu_lookup(mu_status_names, sizeof mu_status_names / sizeof mu_status_names[0],
                     (uint8_t)status, "MU_STATUS_UNKNOWN");
}

const char *mu_state_name(mu_state_t state)
{
    if ((uint8_t)state >= sizeof mu_state_names / sizeof mu_state_names[0]) {
        return "MU_STATE_UNKNOWN";
    }
    return mu_state_names[(uint8_t)state];
}

const char *mu_action_name(mu_action_type_t action)
{
    if ((uint8_t)action >= sizeof mu_action_names / sizeof mu_action_names[0]) {
        return "MU_ACT_UNKNOWN";
    }
    return mu_action_names[(uint8_t)action];
}

const char *mu_version_string(void)
{
    return MINIUWB_VERSION_STRING;
}

static mu_status_t mu_parse_table(const mu_name_pair_t *table, size_t count,
                                  const char *name, uint8_t *out)
{
    size_t i;
    if (name == 0 || out == 0) {
        return MU_STATUS_BAD_ARG;
    }
    for (i = 0; i < count; ++i) {
        if (mu_streq(name, table[i].name)) {
            *out = table[i].value;
            return MU_STATUS_OK;
        }
    }
    return MU_STATUS_BAD_ARG;
}

mu_status_t mu_event_from_name(const char *name, mu_event_type_t *out)
{
    uint8_t value = 0;
    mu_status_t status = mu_parse_table(
        mu_event_names, sizeof mu_event_names / sizeof mu_event_names[0], name, &value);
    if (status == MU_STATUS_OK) {
        *out = (mu_event_type_t)value;
    }
    return status;
}

mu_status_t mu_status_from_name(const char *name, mu_status_t *out)
{
    uint8_t value = 0;
    mu_status_t status = mu_parse_table(
        mu_status_names, sizeof mu_status_names / sizeof mu_status_names[0], name, &value);
    if (status == MU_STATUS_OK) {
        *out = (mu_status_t)value;
    }
    return status;
}

mu_status_t mu_state_from_name(const char *name, mu_state_t *out)
{
    size_t i;
    if (name == 0 || out == 0) {
        return MU_STATUS_BAD_ARG;
    }
    for (i = 0; i < sizeof mu_state_names / sizeof mu_state_names[0]; ++i) {
        if (mu_streq(name, mu_state_names[i])) {
            *out = (mu_state_t)i;
            return MU_STATUS_OK;
        }
    }
    return MU_STATUS_BAD_ARG;
}

mu_status_t mu_action_from_name(const char *name, mu_action_type_t *out)
{
    size_t i;
    if (name == 0 || out == 0) {
        return MU_STATUS_BAD_ARG;
    }
    for (i = 0; i < sizeof mu_action_names / sizeof mu_action_names[0]; ++i) {
        if (mu_streq(name, mu_action_names[i])) {
            *out = (mu_action_type_t)i;
            return MU_STATUS_OK;
        }
    }
    return MU_STATUS_BAD_ARG;
}
