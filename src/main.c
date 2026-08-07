/* SPDX-License-Identifier: BSD-3-Clause */
#include <stdint.h>
#include <stdio.h>

#include "am_bsp.h"
#include "am_mcu_apollo.h"
#include "am_util_delay.h"
#include "app_runtime.h"
#include "arm_nn_types.h"
#include "audio_cmd_aot_smoke.h"
#include "cmsis_dsp_smoke.h"
#include "cmsis_nn_smoke.h"
#include "swo_debug.h"

#if !defined(NS_CMSIS_NN)
#error "This template requires AmbiqAI/ns-cmsis-nn (heliaCORE)"
#endif

#if NS_CMSIS_NN_VERSION < 7026000
#error "This template requires ns-cmsis-nn 7.26.0 or newer"
#endif

int main(void) {
    am_bsp_low_power_init();

    /* Enable SWO/ITM debug output so printf() reaches the J-Link SWO
     * harness.  Boot proceeds even if SWO is unavailable. */
    (void)swo_debug_enable();

    printf("\r\n[INFO] Apollo510D Lite creative firmware platform\r\n");
    printf("[INFO] heliaCORE/ns-cmsis-nn %u.%u.%u\r\n", (unsigned int)NS_CMSIS_NN_VERSION_MAJOR,
           (unsigned int)NS_CMSIS_NN_VERSION_MINOR, (unsigned int)NS_CMSIS_NN_VERSION_PATCH);

    if (!cmsis_nn_smoke_test()) {
        printf("[ERROR] CMSIS-NN smoke test: FAIL\r\n");
        while (1) {
            am_util_delay_us(1000000);
        }
    }

    printf("[INFO] CMSIS-NN smoke test: PASS\r\n");

    if (!cmsis_dsp_smoke_test()) {
        printf("[ERROR] CMSIS-DSP smoke test: FAIL\r\n");
        while (1) {
            am_util_delay_us(1000000);
        }
    }

    printf("[INFO] CMSIS-DSP smoke test: PASS\r\n");

    if (!audio_cmd_aot_smoke_test()) {
        printf("[ERROR] heliaAOT audio_cmd smoke test: FAIL\r\n");
        while (1) {
            am_util_delay_us(1000000);
        }
    }

    printf("[INFO] heliaAOT audio_cmd smoke test: PASS\r\n");

    if (!app_runtime_start()) {
        printf("[FATAL] application runtime stopped\r\n");
        while (1) {
        }
    }
}
