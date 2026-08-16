/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * WASM resource-LOD descriptor ABI parity (host-side struct vs the guest
 * header the sketches compile against). The two used to be comment-paired
 * copies; a drift here mis-reads every streamed resource descriptor on the
 * wire (width/height swapped with offset bytes -> memory-corrupting copies).
 * Both layouts are compiled into this TU under distinct names and compared
 * with _Static_asserts, so a hand-edit on either side fails the build.
 */
#include <stddef.h>
#include <stdint.h>

/* Guest-side definition, renamed so it coexists with the engine copy below.
 * The import/export attributes are wasm-only; the host toolchain would
 * -Wattribute them, so disable that diagnostic for this include only. */
#define player_resource_lod_t guest_resource_lod_t
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wattributes"
#include "wasm/player_api.h"
#pragma clang diagnostic pop
#undef player_resource_lod_t

/* Host-side definition (the typedef src/wasm_engine.c uses). */
#include "wasm_engine_abi.h"

/* Size + alignment must agree between guest and host. */
_Static_assert(sizeof(guest_resource_lod_t) == sizeof(player_resource_lod_t),
               "LOD descriptor size differs between player_api.h and wasm_engine_abi.h");
_Static_assert(_Alignof(guest_resource_lod_t) == _Alignof(player_resource_lod_t),
               "LOD descriptor alignment differs");
_Static_assert(sizeof(player_resource_lod_t) == 16U, "LOD descriptor must stay 16 bytes");
_Static_assert(_Alignof(player_resource_lod_t) == 4U, "LOD descriptor is 4-byte aligned");

/* Field order + offsets must agree. */
#define ABI_SAME(field)                                                                            \
    _Static_assert(offsetof(guest_resource_lod_t, field) ==                                        \
                       offsetof(player_resource_lod_t, field),                                     \
                   #field " offset differs")
ABI_SAME(width);
ABI_SAME(height);
ABI_SAME(offset);
ABI_SAME(length);
#undef ABI_SAME

/* And the byte-wise reader in wasm_engine.c must keep reading the same
 * offsets (wasm_resource_lod_read copies 4-byte chunks at 0/4/8/12). */
_Static_assert(offsetof(player_resource_lod_t, width) == 0U, "width at offset 0");
_Static_assert(offsetof(player_resource_lod_t, height) == 4U, "height at offset 4");
_Static_assert(offsetof(player_resource_lod_t, offset) == 8U, "offset at offset 8");
_Static_assert(offsetof(player_resource_lod_t, length) == 12U, "length at offset 12");

int main(void) {
    return 0;
}
