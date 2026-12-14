/* SPDX-License-Identifier: BSD-3-Clause */
/* audio_board_bindings.h — the Apollo510L board binding for the live
 * AIC3204/I2S0 output path.
 *
 * One owned TU supplies both hardware vtables that src/audio_service.c needs:
 * `i2s_out_hal_t` from the public Ambiq I2S/DMA HAL and `aic3204_i2c_hal_t`
 * from the public Ambiq IOM/I2C HAL. The service itself stays hardware-free;
 * host tests inject recording fakes through the same install helper the boot
 * path uses, so the binding decision is reviewable without a board.
 */
#ifndef AP510_AUDIO_BOARD_BINDINGS_H
#define AP510_AUDIO_BOARD_BINDINGS_H

#include "aic3204_i2c.h"
#include "audio_service.h"
#include "i2s_out.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The hardware-free half of the boot path: initialise the caller-owned ring
 * with its I2S HAL vtable, then attach the codec I2C vtable to the service.
 * Every pointer is checked before anything is installed; a refusal leaves
 * `service` without an output backend. */
audio_service_status_t audio_board_bindings_install(audio_service_t *service, i2s_out_t *ring,
                                                    const i2s_out_hal_t *i2s_hal,
                                                    const aic3204_i2c_hal_t *codec_i2c);

/* Normal boot call. In the firmware image this opens IOM/I2C and I2S0 through
 * the public HAL and runs install() plus audio_service_start_output(). A host
 * build has no board and returns false without touching `service`. */
bool audio_board_bindings_boot(audio_service_t *service);

/* The ring installed by boot (NULL in a host build), for ISR-side access. */
i2s_out_t *audio_board_bindings_ring(void);

/* True only after boot installed both vtables and the output started. */
bool audio_board_bindings_ready(const audio_service_t *service);

/* Fill `out` with the codec backend the player binds (integration 3). It is a
 * typed view over the installed aic3204_output_backend_t, not a cast: the two
 * structs differ at `write`/`set_volume_db_q8`. Every field forwards to the
 * service's one output function; `write` is the bounded, non-blocking ring
 * write. Refuses before boot has installed and started the output. */
bool audio_board_bindings_player_codec(audio_service_t *service, aic3204_backend_t *out);

#ifdef __cplusplus
}
#endif

#endif /* AP510_AUDIO_BOARD_BINDINGS_H */
