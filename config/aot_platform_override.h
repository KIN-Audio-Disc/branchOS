/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Platform overrides for heliaAOT-generated modules.
 *
 * Force-preincluded into generated module builds via the
 * AUDIO_CMD_AOT_ATTRIBUTES_HEADER CMake hook (see
 * modules/audio_cmd_aot/CMakeLists.txt). Redefining AOT_PRINTF here wins
 * over the no-op default in the generated aot_platform.h because the
 * preinclude happens before any generated header is read.
 */
#ifndef AOT_PLATFORM_OVERRIDE_H
#define AOT_PLATFORM_OVERRIDE_H

#include <stdio.h>

#define AOT_PRINTF(...) printf(__VA_ARGS__)

#endif /* AOT_PLATFORM_OVERRIDE_H */
