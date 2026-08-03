#ifndef AP510_NSX_BLE_COMPAT_H
#define AP510_NSX_BLE_COMPAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "am_mcu_apollo.h"

#define NSX_BLE_COMPAT_H
#define ns_lp_printf printf
#define ns_interrupt_master_enable() __enable_irq()
#define ns_interrupt_master_disable() __disable_irq()
#define ns_malloc malloc
#define ns_free free
#define NS_STATUS_SUCCESS 0
#define NS_STATUS_FAILURE 1
#define NS_TRY(function, message)                                                                  \
    do {                                                                                           \
        int _ns_rc = (function);                                                                   \
        if (_ns_rc != 0) {                                                                         \
            printf("%s: %d\n", message, _ns_rc);                                                   \
            for (;;)                                                                               \
                ;                                                                                  \
        }                                                                                          \
    } while (0)
#define NS_SAFE_MEMCPY memcpy

typedef struct {
    uint16_t major;
    uint16_t minor;
    uint16_t revision;
} nsx_semver_t;
typedef struct {
    uint32_t apiId;
    nsx_semver_t version;
} nsx_core_api_t;
typedef nsx_core_api_t ns_core_api_t;

int ap510_ble_tx_power_compat(int power);

#endif
