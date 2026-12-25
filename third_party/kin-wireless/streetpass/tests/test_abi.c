/* SPDX-License-Identifier: BSD-3-Clause */
/* Pins the generated ABI enum values, fixed struct widths (portable C11, no
 * size_t/pointers in engine structs) and the exact ADR 0010 refusal
 * vocabulary. */
#include "streetpass/streetpass_abi.h"

#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(sp_avatar_profile_t) == SP_ABI_BYTES_SP_AVATAR_PROFILE_T, "profile width");
_Static_assert(sizeof(sp_encounter_t) == SP_ABI_BYTES_SP_ENCOUNTER_T, "encounter width");
_Static_assert(sizeof(sp_chunk_t) == SP_ABI_BYTES_SP_CHUNK_T, "chunk width");
_Static_assert(sizeof(sp_event_t) == SP_ABI_BYTES_SP_EVENT_T, "event width");
_Static_assert(sizeof(sp_reassembler_t) == SP_ABI_BYTES_SP_REASSEMBLER_T, "reassembler width");
_Static_assert(sizeof(sp_engine_t) == SP_ABI_BYTES_SP_ENGINE_T, "engine width");
_Static_assert(sizeof(sp_peer_store_t) == SP_ABI_BYTES_SP_PEER_STORE_T, "store width");

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            return 1;                                                                  \
        }                                                                              \
    } while (0)

int main(void) {
    CHECK(SP_ABI_VERSION_MAJOR == 0 && SP_ABI_VERSION_MINOR == 1);
    CHECK(sp_abi_version() == 0x000100);
    CHECK(SP_REFUSAL_NONE == 0);
    CHECK(SP_REFUSAL_NO_AUTHORITY == 1);
    CHECK(SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED == 2);
    CHECK(SP_REFUSAL_CONSENT_REQUIRED == 3);
    CHECK(SP_REFUSAL_MALFORMED_PACKET == 4);
    CHECK(SP_REFUSAL_STORE_FULL == 5);
    CHECK(SP_REFUSAL_PARTIAL_PROFILE == 6);
    CHECK(SP_REFUSAL_REPLAY_REJECTED == 7);
    CHECK(SP_REFUSAL_BAD_ARGUMENT == 8);

    static const char *const kLabels[9] = {
        "NONE", "NO_AUTHORITY", "PAWR_TRANSPORT_UNSUPPORTED", "CONSENT_REQUIRED",
        "MALFORMED_PACKET", "STORE_FULL", "PARTIAL_PROFILE", "REPLAY_REJECTED",
        "BAD_ARGUMENT",
    };
    for (int i = 0; i < 9; ++i) {
        CHECK(strcmp(sp_refusal_name((sp_refusal_t)i), kLabels[i]) == 0);
    }
    CHECK(strcmp(sp_refusal_name((sp_refusal_t)99), "UNKNOWN") == 0);
    CHECK(strcmp(sp_state_name(SP_STATE_REFUSED), "SP_STATE_REFUSED") == 0);
    CHECK(strcmp(sp_event_name(SP_EVT_OFFLINE_BUNDLE_RX), "SP_EVT_OFFLINE_BUNDLE_RX") == 0);
    CHECK(strcmp(sp_transport_name(SP_TRANSPORT_OFFLINE_FILE),
                 "SP_TRANSPORT_OFFLINE_FILE") == 0);
    CHECK(SP_LIMIT_CONSENT_DEFAULT == 0);
    CHECK((SP_LIMIT_CONSENT_BIRTHDAY & SP_LIMIT_CONSENT_DEFAULT) == 0);
    CHECK((SP_LIMIT_CONSENT_REGION & SP_LIMIT_CONSENT_DEFAULT) == 0);
    CHECK(SP_LIMIT_SUBEVENT_MAX == 31);
    CHECK(SP_LIMIT_CHUNK_HEADER + SP_LIMIT_CHUNK_PAYLOAD == 31);
    CHECK(SP_LIMIT_USERNAME_MAX == 24);
    printf("abi: %d struct widths, %d refusal labels, consent defaults pinned\n", 7, 9);
    return 0;
}
