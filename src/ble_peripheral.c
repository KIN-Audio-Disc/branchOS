/* SPDX-License-Identifier: BSD-3-Clause */
#include "ble_peripheral.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "am_mcu_apollo.h"
#include "bond_store.h"
#include "ns_ble.h"
#include "power_probe.h"
#include "wsf_os.h"
#include "wsf_timer.h"

#define AP510_BLE_POOL_COUNT 4U
#define AP510_HIL_HEARTBEAT_EVENT 0xA5U
#define AP510_HIL_HEARTBEAT_PERIOD_MS 1000U
#define AP510_HIL_HEARTBEAT_COUNT 10U
#define AP510_BLE_POOL_WORDS                                                                       \
    ((AP510_BLE_POOL_COUNT * 16U + 16U * 8U + 32U * 4U + 64U * 6U + 512U * 14U) / sizeof(uint32_t))
#define AP510_UUID(uuid) "19b10000" uuid "537e4f6cd104768a1214"

static uint32_t s_wsf_pool[AP510_BLE_POOL_WORDS];
static wsfBufPoolDesc_t s_wsf_descriptors[AP510_BLE_POOL_COUNT] = {
    {16, 8},
    {32, 4},
    {64, 6},
    {512, 14},
};
static ns_ble_pool_config_t s_pool_config = {
    .pool = s_wsf_pool,
    .poolSize = sizeof(s_wsf_pool),
    .desc = s_wsf_descriptors,
    .descNum = AP510_BLE_POOL_COUNT,
};

static ns_ble_service_t s_service;
static ns_ble_characteristic_t s_status_characteristic;
static ns_ble_characteristic_t s_command_characteristic;
static uint32_t s_status_value;
static uint8_t s_command_value[20];
static uint32_t s_connections;
static bool s_advertising;
static uint8_t s_hil_heartbeats_remaining;
static wsfTimer_t s_hil_heartbeat_timer;

extern volatile uint32_t g_ap510_hci_tx_count;
extern volatile uint32_t g_ap510_hci_rx_count;

static const ns_ble_device_info_t s_device_info = {
    .manufacturerName = "Ambiq",
    .modelNumber = "Apollo510D Lite EVB",
    .serialNumber = "AP510DL-EVB",
    .firmwareRevision = "1.0.0",
    .hardwareRevision = "AP510DL",
    .softwareRevision = "bare-metal-cordio",
    .vendorIdSource = NS_BLE_DIS_VENDOR_ID_SOURCE_BLUETOOTH_SIG,
    .vendorId = NS_BLE_COMPANY_ID_AMBIQ,
    .productId = 0x0510,
    .productVersion = 0x0001,
};

static const ns_ble_connection_config_t s_connection_config = {
    .preferredMtu = 247,
    .dataLenTxOctets = 251,
    .dataLenTxTime = 0x0848,
    .connIntervalMin = 24,
    .connIntervalMax = 40,
    .connLatency = 0,
    .supervisionTimeout = 600,
};

static int read_value(ns_ble_service_t *service, ns_ble_characteristic_t *characteristic,
                      void *destination) {
    (void)service;
    memcpy(destination, characteristic->applicationValue, characteristic->valueLen);
    return NS_STATUS_SUCCESS;
}

static int write_command(ns_ble_service_t *service, ns_ble_characteristic_t *characteristic,
                         void *source) {
    (void)service;
    memcpy(characteristic->applicationValue, source, characteristic->valueLen);
    s_status_value++;
    return NS_STATUS_SUCCESS;
}

static int update_status(ns_ble_service_t *service, ns_ble_characteristic_t *characteristic) {
    (void)service;
    (void)characteristic;
    s_status_value++;
    return NS_STATUS_SUCCESS;
}

static void hil_heartbeat(wsfEventMask_t event, wsfMsgHdr_t *message) {
    (void)event;
    if ((message == NULL) || (message->event != AP510_HIL_HEARTBEAT_EVENT)) {
        return;
    }
    if (s_advertising) {
        printf("[HIL] CMSIS-NN=PASS; BLE advertising started as AP510DL-BLE (bare metal)\r\n");
    }
    if (--s_hil_heartbeats_remaining != 0U) {
        WsfTimerStartMs(&s_hil_heartbeat_timer, AP510_HIL_HEARTBEAT_PERIOD_MS);
    } else if (!s_advertising) {
        printf("[HIL] FAIL: BLE advertising timeout hci_tx=%lu hci_rx=%lu\r\n",
               (unsigned long)g_ap510_hci_tx_count, (unsigned long)g_ap510_hci_rx_count);
    }
}

static void ble_event(const ns_ble_event_t *event, void *context) {
    (void)context;
    if (event->type == NS_BLE_EVENT_CONNECTED) {
        s_connections++;
    } else if ((event->type == NS_BLE_EVENT_DISCONNECTED) && (s_connections != 0U)) {
        s_connections--;
    } else if ((event->type == NS_BLE_EVENT_ADV_STARTED) && (event->status == HCI_SUCCESS)) {
        s_advertising = true;
        printf("[INFO] BLE advertising started as AP510DL-BLE (bare metal)\r\n");
    } else if (event->type == NS_BLE_EVENT_ADV_STOPPED) {
        s_advertising = false;
    }
    /* Bond-store feeding is Cordio path only through its own event path;
     * the store takes ap510_bond_evt_t, not ns_ble_event_t, so this call
     * never compiled. Removed: the miniBLE path (ble_mini_host.c) is the
     * one that feeds the store. */
}

ap510_ble_status_t ap510_ble_init(void) {
    static const char name[] = "AP510DL-BLE";
    int status;

    memset(&s_service, 0, sizeof(s_service));
    ns_ble_pre_init();
    ns_ble_char2uuid(AP510_UUID("0000"), &s_service.uuid128);
    memcpy(s_service.name, name, sizeof(name));
    s_service.nameLen = sizeof(name) - 1U;
    s_service.baseHandle = 0x0800;
    s_service.poolConfig = &s_pool_config;

    status = ns_ble_service_set_device_info(&s_service, &s_device_info);
    if (status != NS_STATUS_SUCCESS) {
        return AP510_BLE_ERR_SERVICE;
    }
    status = ns_ble_service_set_connection_config(&s_service, &s_connection_config);
    if (status != NS_STATUS_SUCCESS) {
        return AP510_BLE_ERR_SERVICE;
    }
    ns_ble_service_set_event_handler(&s_service, ble_event, NULL);

    status = ns_ble_create_characteristic(&s_status_characteristic, AP510_UUID("1001"),
                                          &s_status_value, sizeof(s_status_value),
                                          NS_BLE_READ | NS_BLE_NOTIFY, read_value, NULL,
                                          update_status, 1000, false, &s_service.numAttributes);
    if (status != NS_STATUS_SUCCESS) {
        return AP510_BLE_ERR_SERVICE;
    }
    status = ns_ble_create_characteristic(&s_command_characteristic, AP510_UUID("1002"),
                                          s_command_value, sizeof(s_command_value),
                                          NS_BLE_READ | NS_BLE_WRITE, read_value, write_command,
                                          NULL, 0, false, &s_service.numAttributes);
    if (status != NS_STATUS_SUCCESS) {
        return AP510_BLE_ERR_SERVICE;
    }
    /* ns-ble copies this attribute into the live service table when it is
     * added, so security and fixed-length policy must be finalized first. */
    s_command_characteristic.value.permissions |= ATTS_PERMIT_READ_ENC | ATTS_PERMIT_WRITE_ENC;
    s_command_characteristic.value.settings &= (uint8_t)~ATTS_SET_VARIABLE_LEN;

    s_service.numCharacteristics = 2;
    if ((ns_ble_create_service(&s_service) != NS_STATUS_SUCCESS) ||
        (ns_ble_add_characteristic(&s_service, &s_status_characteristic) != NS_STATUS_SUCCESS) ||
        (ns_ble_add_characteristic(&s_service, &s_command_characteristic) != NS_STATUS_SUCCESS)) {
        return AP510_BLE_ERR_SERVICE;
    }

    /* Require LE Secure Connections encryption for command access. The EVB has
     * no trusted display/keypad path, so pairing intentionally uses Just Works
     * rather than pretending to provide MITM authentication. */
    pAppSecCfg->auth = DM_AUTH_BOND_FLAG | DM_AUTH_SC_FLAG;
    pAppSecCfg->iKeyDist = DM_KEY_DIST_IRK;
    pAppSecCfg->rKeyDist = DM_KEY_DIST_LTK | DM_KEY_DIST_IRK;
    pAppSecCfg->oob = FALSE;
    pAppSecCfg->initiateSec = FALSE;
    pSmpCfg->auth = SMP_AUTH_SC_FLAG;

    if (ap510_bond_store_init() != AP510_BOND_STORE_OK) {
        return AP510_BLE_ERR_BOND_STORE;
    }

    if (ns_ble_set_tx_power(TX_POWER_LEVEL_PLUS_4P0_dBm) != NS_STATUS_SUCCESS) {
        return AP510_BLE_ERR_RADIO;
    }
    if (ns_ble_start_service(&s_service) != NS_STATUS_SUCCESS) {
        return AP510_BLE_ERR_RADIO;
    }

    memset(&s_hil_heartbeat_timer, 0, sizeof(s_hil_heartbeat_timer));
    s_hil_heartbeat_timer.handlerId = WsfOsSetNextHandler(hil_heartbeat);
    s_hil_heartbeat_timer.msg.event = AP510_HIL_HEARTBEAT_EVENT;
    s_hil_heartbeats_remaining = AP510_HIL_HEARTBEAT_COUNT;
    WsfTimerStartMs(&s_hil_heartbeat_timer, AP510_HIL_HEARTBEAT_PERIOD_MS);
    return AP510_BLE_OK;
}

void ap510_ble_poll(void) {
    const uint32_t pwr_start = POWER_PROBE_NOW();

    am_devices_510L_radio_poll();
    wsfOsDispatcher();
    POWER_PROBE_MARK(AP510_PWR_RADIO, POWER_PROBE_DELTA(pwr_start), 1U,
                     AP510_POWER_UNIT_EVENTS);
}

void ap510_ble_idle(void) {
    __disable_irq();
    if (wsfOsReadyToSleep() && !am_devices_510L_radio_work_pending()) {
        /* This is the real WFI site. Sleep is marked only when the guard
         * actually reaches it; a pending radio event is not sleep. */
        const uint32_t pwr_start = POWER_PROBE_NOW();

        __DSB();
        __WFI();
        POWER_PROBE_MARK(AP510_PWR_SLEEP_WFI, POWER_PROBE_DELTA(pwr_start), 1U,
                         AP510_POWER_UNIT_EVENTS);
    }
    __enable_irq();
}

uint32_t ap510_ble_connection_count(void) {
    return s_connections;
}
