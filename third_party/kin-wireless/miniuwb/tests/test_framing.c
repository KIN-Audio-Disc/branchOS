#include "miniuwb/miniuwb_modules.h"

#include <stdio.h>

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); return 1; } \
} while (0)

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

static uint8_t xor_bytes(const uint8_t *buf, size_t count)
{
    uint8_t value = 0u;
    size_t i;
    for (i = 0u; i < count; ++i) { value ^= buf[i]; }
    return value;
}

int main(void)
{
    /* Command vector from abi.json's command_framing regression. */
    const char *vector = "4d55010403a5000000341204060201785634120094";
    uint8_t expected[MU_FRAME_MIN_BYTES];
    uint8_t buf[MU_FRAME_MAX];
    mu_action_t action;
    mu_action_t decoded;
    size_t length;
    uint8_t checksum;

    from_hex(vector, expected, sizeof expected);
    action.type = (uint8_t)MU_ACT_SESSION_START;
    action.role = (uint8_t)MU_STATE_TAG;
    action.flags = 0xA5u;
    action.reserved0 = 0u;
    action.session_id = 0u;
    action.peer_id = 0x1234u;
    action.now_ms = 0x01020604u;
    action.value = 0x12345678u;

    length = mu_frame_encode(buf, sizeof buf, &action);
    CHECK(length == MU_FRAME_MIN_BYTES);
    {
        size_t i;
        for (i = 0u; i < length; ++i) {
            CHECK(buf[i] == expected[i]);
        }
    }
    CHECK(buf[19] == 0u);
    CHECK(buf[20] == xor_bytes(buf, 20u));
    CHECK(mu_frame_decode(buf, length, &decoded) == MU_STATUS_OK);
    CHECK(decoded.type == action.type && decoded.role == action.role);
    CHECK(decoded.flags == action.flags && decoded.reserved0 == 0u);
    CHECK(decoded.session_id == action.session_id && decoded.peer_id == action.peer_id);
    CHECK(decoded.now_ms == action.now_ms && decoded.value == action.value);

    checksum = buf[20];
    buf[20] ^= 0x01u;
    CHECK(mu_frame_decode(buf, length, &decoded) == MU_STATUS_BAD_ARG);
    buf[20] = checksum;
    buf[0] = 0u;
    CHECK(mu_frame_decode(buf, length, &decoded) == MU_STATUS_BAD_ARG);
    buf[0] = expected[0];
    CHECK(mu_frame_decode(buf, length - 1u, &decoded) == MU_STATUS_BAD_ARG);
    CHECK(mu_frame_decode(buf, MU_FRAME_MAX + 1u, &decoded) == MU_STATUS_BAD_ARG);
    CHECK(mu_frame_decode(0, length, &decoded) == MU_STATUS_BAD_ARG);
    CHECK(mu_frame_decode(buf, length, 0) == MU_STATUS_BAD_ARG);
    CHECK(mu_frame_encode(buf, length - 1u, &action) == 0u);
    CHECK(mu_frame_encode(0, sizeof buf, &action) == 0u);
    CHECK(mu_frame_encode(buf, sizeof buf, 0) == 0u);

    buf[3] = 99u;
    buf[20] = xor_bytes(buf, 20u);
    CHECK(mu_frame_decode(buf, length, &decoded) == MU_STATUS_UNSUPPORTED);
    buf[3] = expected[3];
    buf[4] = 99u;
    buf[20] = xor_bytes(buf, 20u);
    CHECK(mu_frame_decode(buf, length, &decoded) == MU_STATUS_UNSUPPORTED);

    puts("test_framing: command bytes, XOR checksum and decode refusals OK");
    return 0;
}
