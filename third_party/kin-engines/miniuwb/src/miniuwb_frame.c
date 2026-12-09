#include "miniuwb/miniuwb_modules.h"

/* Wire order is field-by-field, never a struct cast. Little-endian multibyte
 * fields and one XOR checksum byte make a frame a pure function of the action. */
#define MU_FRAME_SYNC0 0x4Du
#define MU_FRAME_SYNC1 0x55u
#define MU_FRAME_VERSION 1u
#define MU_FRAME_RESERVED_OFFSET 6u
#define MU_FRAME_LENGTH_OFFSET 19u
#define MU_FRAME_CHECKSUM_OFFSET 20u

static void mu_put_u16(uint8_t *buf, uint16_t value)
{
    buf[0] = (uint8_t)(value & 0xFFu);
    buf[1] = (uint8_t)(value >> 8);
}

static void mu_put_u32(uint8_t *buf, uint32_t value)
{
    buf[0] = (uint8_t)(value & 0xFFu);
    buf[1] = (uint8_t)((value >> 8) & 0xFFu);
    buf[2] = (uint8_t)((value >> 16) & 0xFFu);
    buf[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static uint16_t mu_get_u16(const uint8_t *buf)
{
    return (uint16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
}

static uint32_t mu_get_u32(const uint8_t *buf)
{
    return (uint32_t)buf[0]
         | ((uint32_t)buf[1] << 8)
         | ((uint32_t)buf[2] << 16)
         | ((uint32_t)buf[3] << 24);
}

static uint8_t mu_checksum(const uint8_t *buf, size_t count)
{
    uint8_t value = 0;
    size_t i;
    for (i = 0; i < count; ++i) {
        value ^= buf[i];
    }
    return value;
}

size_t mu_frame_encode(uint8_t *buf, size_t capacity, const mu_action_t *action)
{
    if (buf == 0 || action == 0 || capacity < MU_FRAME_MIN_BYTES) {
        return 0u;
    }
    buf[0] = MU_FRAME_SYNC0;
    buf[1] = MU_FRAME_SYNC1;
    buf[2] = MU_FRAME_VERSION;
    buf[3] = action->type;
    buf[4] = action->role;
    buf[5] = action->flags;
    buf[MU_FRAME_RESERVED_OFFSET] = 0u;
    mu_put_u16(&buf[7], action->session_id);
    mu_put_u16(&buf[9], action->peer_id);
    mu_put_u32(&buf[11], action->now_ms);
    mu_put_u32(&buf[15], action->value);
    buf[MU_FRAME_LENGTH_OFFSET] = 0u;
    buf[MU_FRAME_CHECKSUM_OFFSET] = 0u;
    buf[MU_FRAME_CHECKSUM_OFFSET] = mu_checksum(buf, MU_FRAME_CHECKSUM_OFFSET);
    return MU_FRAME_MIN_BYTES;
}

mu_status_t mu_frame_decode(const uint8_t *buf, size_t length, mu_action_t *action)
{
    if (buf == 0 || action == 0) {
        return MU_STATUS_BAD_ARG;
    }
    if (length < MU_FRAME_MIN_BYTES || length > MU_FRAME_MAX) {
        return MU_STATUS_BAD_ARG;
    }
    if (buf[0] != MU_FRAME_SYNC0 || buf[1] != MU_FRAME_SYNC1
        || buf[2] != MU_FRAME_VERSION
        || buf[MU_FRAME_RESERVED_OFFSET] != 0u
        || buf[MU_FRAME_LENGTH_OFFSET] != 0u
        || length != MU_FRAME_MIN_BYTES) {
        return MU_STATUS_BAD_ARG;
    }
    if (buf[MU_FRAME_CHECKSUM_OFFSET] != mu_checksum(buf, MU_FRAME_CHECKSUM_OFFSET)) {
        return MU_STATUS_BAD_ARG;
    }
    if (buf[3] > (uint8_t)MU_ACT_SHUTDOWN
        || buf[4] > (uint8_t)MU_STATE_SHUTDOWN) {
        return MU_STATUS_UNSUPPORTED;
    }
    action->type = buf[3];
    action->role = buf[4];
    action->flags = buf[5];
    action->reserved0 = 0u;
    action->session_id = mu_get_u16(&buf[7]);
    action->peer_id = mu_get_u16(&buf[9]);
    action->now_ms = mu_get_u32(&buf[11]);
    action->value = mu_get_u32(&buf[15]);
    return MU_STATUS_OK;
}
