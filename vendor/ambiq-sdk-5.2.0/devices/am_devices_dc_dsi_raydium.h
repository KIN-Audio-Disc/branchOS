//*****************************************************************************
//
//! @file am_devices_dc_dsi_raydium.h
//!
//! @brief Driver for Raydium display panels with DSI interface (RM67162, RM69330, RM69090).
//!
//! @addtogroup devices_dc_dsi_raydium Raydium DC DSI Driver
//! @ingroup devices
//! @{
//
//*****************************************************************************

//*****************************************************************************
//
// Copyright (c) 2026, Ambiq Micro, Inc.
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice,
// this list of conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright
// notice, this list of conditions and the following disclaimer in the
// documentation and/or other materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its
// contributors may be used to endorse or promote products derived from this
// software without specific prior written permission.
//
// Third party software included in this distribution is subject to the
// additional license terms as defined in the /docs/licenses directory.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
// This is part of revision release_sdk5p2p0-66487dd10 of the AmbiqSuite Development Package.
//
//*****************************************************************************

#ifndef AM_DEVICES_DC_DSI_RAYDIUM_H
#define AM_DEVICES_DC_DSI_RAYDIUM_H

#include "stdint.h"
#include "nema_dc.h"
#include "nema_dc_hal.h"
#include "nema_dc_mipi.h"
#include "nema_dc_regs.h"
#include "nema_dc_intern.h"
#include "nema_dc_dsi.h"
#include "nema_sys_defs.h"
#include "am_devices_display_types.h"

#ifdef __cplusplus
extern "C"
{
#endif

//*****************************************************************************
//
//! Global type definitions.
//
//*****************************************************************************

typedef am_devices_dc_config_t am_devices_dc_dsi_raydium_config_t;

//*****************************************************************************
//
//! External function definitions.
//
//*****************************************************************************

//*****************************************************************************
//
//! @brief Reset the display panel
//!
//! This function resets the display panel by toggling reset pin.
//
//*****************************************************************************
extern void am_devices_dc_dsi_raydium_hardware_reset(void);

//*****************************************************************************
//
//! @brief Set the flip along with the x/y-axis or both the x and y-axis.
//!
//! @param ui8FlipXY            - how to flip the display
//!
//! @note Register bits function for Driver IC RM69330 or CO5300.
//!       Bitfield 0 - Reserved                 (please don't set this bit)
//!       Bitfield 1 - Flip along with y-axis   (reserved for CO5300)
//!       Bitfield 2 - Reserved
//!       Bitfield 3 - RGB or BGR order
//!       Bitfield 4 - Flip along with x-axis   (reserved for CO5300)
//!       Bitfield 5 - Flip along y = x         (reserved for CO5300)
//!       Bitfield 6 - Flip along with y-axis
//!       Bitfield 7 - Flip along with x-axis
//! The x-axis will keep no flip when setting bitfields 4 and 7 same time. In the
//! same way, the same is true for the y-axis. Please be careful some of the flips
//! could cause the tear effect.
//!
//! @return None.
//
//*****************************************************************************
extern void am_devices_dc_dsi_raydium_flip(uint8_t ui8FlipXY);

//*****************************************************************************
//
//! @brief Initialize Raydium panels (RM67162, RM69090, RM69330) using DSI.
//!
//! Configures the display controller and panel according to `psDisplayPanelConfig`.
//! Call after NemaDC and the DSI interface are initialized.
//!
//! @param psDisplayPanelConfig - Pointer to an `am_devices_dc_dsi_raydium_config_t`
//!                             containing desired panel/DC configuration.
//!
//! @return 32-bit status: `AM_DEVICES_DISPLAY_STATUS_SUCCESS` on success,
//!         `AM_DEVICES_DISPLAY_STATUS_ERROR` on failure.
//
//*****************************************************************************
extern uint32_t am_devices_dc_dsi_raydium_init(am_devices_dc_dsi_raydium_config_t *psDisplayPanelConfig);

//*****************************************************************************
//
//! @brief Set the display scanline index.
//!
//! Updates the current scanline index used for frame timing.
//!
//! @param ui16ScanLine - Scanline index to set.
//! @param ui16ResY     - Vertical resolution (height) of the display in pixels.
//!
//! @note Returns an error if `ui16ScanLine` is greater than or equal to
//!       the display's vertical resolution (`ui16ResY`).
//!
//! @return 32-bit status: `AM_DEVICES_DISPLAY_STATUS_SUCCESS` on success,
//!         `AM_DEVICES_DISPLAY_STATUS_OUT_OF_RANGE` if `ui16ScanLine` invalid,
//!         otherwise `AM_DEVICES_DISPLAY_STATUS_ERROR`.
//
//*****************************************************************************
extern uint32_t am_devices_dc_dsi_set_scanline(uint16_t ui16ScanLine, uint16_t ui16ResY);

//*****************************************************************************
//
//! @brief Set scanline using recommended TE timing parameters.
//!
//! Calculates and sets an appropriate scanline value based on the number of
//! TE (Tearing Effect) interrupts per frame.
//!
//! @param TETimesPerFrame - Number of TE interrupts per frame (typically 1 or 2).
//! @param ui16ResY         - Vertical resolution (height) of the display in pixels.
//!
//! @note Valid when `TETimesPerFrame` is 1 or 2; other values may return an error.
//!
//! @return 32-bit status: `AM_DEVICES_DISPLAY_STATUS_SUCCESS` on success,
//!         `AM_DEVICES_DISPLAY_STATUS_INVALID_ARG` for invalid parameters,
//!         otherwise `AM_DEVICES_DISPLAY_STATUS_ERROR`.
//
//*****************************************************************************
extern uint32_t am_devices_dc_dsi_set_scanline_with_recommended_parameter(uint8_t TETimesPerFrame,
                                                                          uint16_t ui16ResY);

//*****************************************************************************
//
//! @brief Set the region of the panel to be updated.
//!
//! Configures the panel's column/row window for subsequent frame transfers.
//!
//! @param ui16ResX  - Width of the region in pixels.
//! @param ui16ResY  - Height of the region in pixels.
//! @param ui16MinX  - X coordinate of the region origin (left).
//! @param ui16MinY  - Y coordinate of the region origin (top).
//!
//! @return 32-bit status: `AM_DEVICES_DISPLAY_STATUS_SUCCESS` on success,
//!         `AM_DEVICES_DISPLAY_STATUS_ERROR` on failure.
//
//*****************************************************************************
extern uint32_t am_devices_dc_dsi_raydium_set_region(uint16_t ui16ResX,
                                                     uint16_t ui16ResY,
                                                     uint16_t ui16MinX,
                                                     uint16_t ui16MinY);

#ifdef __cplusplus
}
#endif

#endif // AM_DEVICES_DC_DSI_RAYDIUM_H

//*****************************************************************************
//
// End Doxygen group.
//! @}
//
//*****************************************************************************
