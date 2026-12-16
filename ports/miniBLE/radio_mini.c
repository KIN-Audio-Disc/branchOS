/* SPDX-License-Identifier: BSD-3-Clause */
/* miniBLE transport adapter over the Ambiq radio device driver + OpenAMP
 * static-vring backend (2026-08-14 decision: reuse the proven transport, drop
 * the hand-rolled raw RPMsg/vring reimplementation).
 *
 * The Ambiq driver (am_devices_510L_radio.c) owns the full init — RSS power-on
 * (am_hal_pwrctrl_rss_bootup -> CM4 wakeup), the SHM-config mailbox handshake,
 * the IPCINIT wait, and the OpenAMP static vrings — and exposes a raw
 * write + RX-callback data path. This file adapts miniBLE's radio_mini.h
 * interface onto it. */
#include "radio_mini.h"

#include <stdio.h>
#include <string.h>

#include "am_mcu_apollo.h"

#include "am_devices_510L_radio.h"
#include "am_hal_cachectrl.h"
#include "am_hal_mpu.h"

/* Boot diagnostics: ble_mini_host.c owns these SRAM fields; the radio
 * transport publishes the real driver return values here so a failed boot
 * is readable with `arachnid diag` without halting the core. */
extern volatile uint32_t g_ble_mini_diag_radio_status;
extern volatile uint32_t g_ble_mini_diag_opmode_status;
/* The driver only exports this when the Ambiq radio transport is linked in. */
extern volatile uint32_t g_ui32RssOpmodeReqStatus __attribute__((weak));

static radio_mini_rx_cb_t s_hci_cb;
static radio_mini_rx_cb_t s_sys_cb;

/* The OpenAMP SHM buffer the transport's static vrings live in. Placed in the
 * .shared section (SHARED_SRAM) exactly like the Cordio path's g_pui32IpcShm
 * (ns_ble.c). Without this, g_sIpcBackend.shm_addr stays 0 and the transport
 * writes to address 0 -> imprecise bus fault. */
AM_SHARED_RW uint32_t
    g_radio_mini_shm[AM_DEVICES_510L_RADIO_IPC_SHM_DEFAULT_SIZE / sizeof(uint32_t)]
    __attribute__((aligned(32)));
static am_devices_510L_radio_ipc_shm_t s_ipc_shm = {
    .ui32IpcShmAddr = (uint32_t)g_radio_mini_shm,
    .ui32IpcShmSize = sizeof(g_radio_mini_shm),
};

/* MPU region mapping the shared-memory window (parity with ns_ble.c). Without
 * this the vrings stay cacheable and the CM4 reads stale HCI command bytes —
 * the advertising-data/scan-response commands then fail with 0x12. */
static am_hal_mpu_region_config_t s_ipc_mpu_cfg = {
    .ui32RegionNumber = 6,
    .ui32BaseAddress = (uint32_t)g_radio_mini_shm,
    .eShareable = NON_SHARE,
    .eAccessPermission = RW_NONPRIV,
    .bExecuteNever = true,
    .ui32LimitAddress = (uint32_t)g_radio_mini_shm + sizeof(g_radio_mini_shm) - 1,
    .ui32AttrIndex = 0,
    .bEnable = true,
};
static am_hal_mpu_attr_t s_ipc_mpu_attr = {
    .ui8AttrIndex = 0,
    .bNormalMem = true,
    .sOuterAttr =
        {
            .bNonTransient = false,
            .bWriteBack = true,
            .bReadAllocate = false,
            .bWriteAllocate = false,
        },
    .sInnerAttr =
        {
            .bNonTransient = false,
            .bWriteBack = true,
            .bReadAllocate = false,
            .bWriteAllocate = false,
        },
    .eDeviceAttr = 0,
};

/* RX from the controller arrives H4-framed ([type][payload]) on the RADIO
 * module. miniBLE's hci_mini_radio_rx parses data[0] as the H4 type, so pass
 * the buffer through and release it immediately (miniBLE consumes it inline). */
static bool radio_mini_rx_wrapper(uint8_t *data, uint16_t size) {
    if (s_hci_cb != NULL) {
        s_hci_cb(data, size);
    }
    return true;
}

int radio_mini_init(radio_mini_rx_cb_t hci_cb, radio_mini_rx_cb_t sys_cb) {
    s_hci_cb = hci_cb;
    s_sys_cb = sys_cb;

    g_ble_mini_diag_radio_status = 0xFFFFFFFFU;
    g_ble_mini_diag_opmode_status = 0xFFFFFFFFU;

    /* Tell the driver where the shared vring memory lives before init — the
     * Cordio path does this in ns_ble.c (am_devices_510L_radio_ipc_shm_init)
     * ahead of am_devices_510L_radio_init(). */
    const uint32_t shm_status = am_devices_510L_radio_ipc_shm_init(&s_ipc_shm);
    printf("[DIAG] radio_mini: ipc_shm_init ret=0x%08lx\r\n", (unsigned long)shm_status);

    /* Map the shared-memory window + invalidate the D-cache (parity with
     * ns_ble.c). The MPU must be disabled/cleared first: Apollo510L can enter
     * the app with the MPU already active, and Ambiq's config calls reject
     * the update while it is. */
    const uint32_t mpu_attr_status = am_hal_mpu_attr_configure(&s_ipc_mpu_attr, 1);
    printf("[DIAG] radio_mini: mpu_attr_configure ret=0x%08lx\r\n", (unsigned long)mpu_attr_status);
    const uint32_t mpu_clear_status = am_hal_mpu_region_clear();
    printf("[DIAG] radio_mini: mpu_region_clear ret=0x%08lx\r\n", (unsigned long)mpu_clear_status);
    const uint32_t mpu_region_status = am_hal_mpu_region_configure(&s_ipc_mpu_cfg, 1);
    printf("[DIAG] radio_mini: mpu_region_configure ret=0x%08lx\r\n",
           (unsigned long)mpu_region_status);
    const uint32_t dcache_status = am_hal_cachectrl_dcache_invalidate(NULL, true);
    printf("[DIAG] radio_mini: dcache_invalidate ret=0x%08lx\r\n", (unsigned long)dcache_status);
    const uint32_t mpu_enable_status = am_hal_mpu_enable(true, true);
    printf("[DIAG] radio_mini: mpu_enable ret=0x%08lx\r\n", (unsigned long)mpu_enable_status);

    const uint32_t radio_status = am_devices_510L_radio_init();
    g_ble_mini_diag_radio_status = radio_status;
    printf("[DIAG] radio_mini: radio_init ret=0x%08lx\r\n", (unsigned long)radio_status);
    if (radio_status != AM_DEVICES_510L_RADIO_STATUS_SUCCESS) {
        return -1;
    }

    const uint32_t rx_cb_status = am_devices_510_radio_ipc_register_rx_cback(
        radio_mini_rx_wrapper, AM_DEVICES_510L_RADIO_IPC_PACKET_MODULE_RADIO);
    printf("[DIAG] radio_mini: ipc_register_rx_cback ret=0x%08lx\r\n", (unsigned long)rx_cb_status);

    /* Fail-closed: leave co-processor mode before advertising, otherwise every
     * HCI command goes unanswered (docs/BLE_BRINGUP_INVESTIGATION.md Fix 2). */
    const uint32_t opmode_status =
        am_devices_510L_radio_set_rss_opmode(AM_DEVICES_510L_RADIO_RSS_OPMODE_NP);
    printf("[DIAG] radio_mini: set_rss_opmode ret=0x%08lx\r\n", (unsigned long)opmode_status);
    if (&g_ui32RssOpmodeReqStatus != NULL) {
        g_ble_mini_diag_opmode_status = g_ui32RssOpmodeReqStatus;
        printf("[DIAG] radio_mini: rss_opmode_req_status=0x%08lx\r\n",
               (unsigned long)g_ui32RssOpmodeReqStatus);
    } else {
        printf("[DIAG] radio_mini: rss_opmode_req_status=symbol-absent\r\n");
    }

    return 0;
}

void radio_mini_poll(void) {
    /* Bare metal: the D2M mailbox ISR only marks work pending. The driver's
     * cooperative poll drains the mailbox and its RX queue here, calling the
     * registered callback above. hci_send_cmd_sync() calls this between its
     * bounded nsx_delay_us() waits so command-complete events are delivered. */
    am_devices_510L_radio_poll();
}

bool radio_mini_work_pending(void) {
    /* Ask the driver, not a phantom RTOS task: the main loop must not enter
     * WFI while mailbox or RX-queue work is outstanding. */
    return am_devices_510L_radio_work_pending();
}

int radio_mini_hci_send(const uint8_t *data, uint16_t len) {
    /* miniBLE emits [opcode:2][params]; the transport expects an H4 command
     * frame [type=0x01][opcode:2][param_len:1][params]. */
    if (len < 2) {
        return -1;
    }
    uint8_t frame[256];
    const uint16_t param_len = (uint16_t)(len - 2);
    if (param_len > sizeof(frame) - 4) {
        return -1;
    }
    frame[0] = 0x01;               /* HCI command */
    frame[1] = data[0];            /* opcode lo */
    frame[2] = data[1];            /* opcode hi */
    frame[3] = (uint8_t)param_len; /* parameter total length */
    memcpy(frame + 4, data + 2, param_len);
    int ret =
        (am_devices_510L_radio_write(frame, 4 + param_len) == AM_DEVICES_510L_RADIO_STATUS_SUCCESS)
            ? 0
            : -1;

    return ret;
}

int radio_mini_acl_send(uint16_t conn_handle, const uint8_t *data, uint16_t len) {
    /* H4 ACL frame: [type=0x02][handle:2][len:2][data]. PB=0b10 (first
     * fragment, auto-flush) in the handle's upper bits. */
    uint8_t frame[5 + 256];
    if (len > sizeof(frame) - 5) {
        return -1;
    }
    frame[0] = 0x02;
    frame[1] = conn_handle & 0xFF;
    frame[2] = (uint8_t)(((conn_handle >> 8) & 0x0F) | 0x20);
    frame[3] = len & 0xFF;
    frame[4] = (len >> 8) & 0xFF;
    memcpy(frame + 5, data, len);
    return (am_devices_510L_radio_write(frame, 5 + len) == AM_DEVICES_510L_RADIO_STATUS_SUCCESS)
               ? 0
               : -1;
}

int radio_mini_sys_send(const uint8_t *data, uint16_t len) {
    (void)data;
    (void)len;
    /* System requests go through the Ambiq driver's typed APIs; the only one
     * the miniBLE host needs is the RSS opmode (fail-closed), re-affirmed here. */
    return (am_devices_510L_radio_set_rss_opmode(AM_DEVICES_510L_RADIO_RSS_OPMODE_NP) ==
            AM_DEVICES_510L_RADIO_STATUS_SUCCESS)
               ? 0
               : -1;
}

void radio_mini_set_tx_power(int8_t dbm) {
    /* Ambiq vendor HCI: HCI_VSC_SET_TX_POWER_LEVEL_CFG_CMD_OPCODE 0xFC83,
     * one parameter byte = txPowerLevel_t (dBm). */
    uint8_t frame[5];
    frame[0] = 0x01; /* HCI command */
    frame[1] = 0x83; /* opcode 0xFC83, LE */
    frame[2] = 0xFC;
    frame[3] = 0x01;         /* parameter total length */
    frame[4] = (uint8_t)dbm; /* txPowerLevel_t / dBm */
    (void)am_devices_510L_radio_write(frame, sizeof(frame));
}
