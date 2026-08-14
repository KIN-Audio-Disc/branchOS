/* SPDX-License-Identifier: BSD-3-Clause */
/* Raw RPMsg/vring transport to the CM4 BLE firmware, over the Ambiq IPC
 * mailbox. No OpenAMP/libmetal/rpmsg; the low-level power-up and mailbox
 * FIFO I/O use the Ambiq HAL (am_hal_pwrctrl / am_hal_ipc_mbox) — the same
 * path the proven am_devices_510L_radio.c transport uses. */
#include "radio_mini.h"

#include <stdio.h>
#include <string.h>

#include "am_mcu_apollo.h"
#include "am_hal_ipc_mbox.h"
#include "am_hal_pwrctrl.h"

/* Ambiq IPC system-packet framing (am_devices_510L_radio.h): the first byte
 * of every vring payload is the packet type; SYS requests start at 0xE0 and
 * carry [type][opcode][size:2 LE][payload]. */
#define IPC_PKT_SYS_REQ 0xE0
#define IPC_SYS_OP_SET_RSS_OPMODE 0x00
#define IPC_RSS_OPMODE_NP 1 /* AM_DEVICES_510L_RADIO_RSS_OPMODE_NP */

#define RPMSG_BUFFER_SIZE 704 /* matches OpenAMP rpmsg_config.h — the CM4 expects 704-byte packet buffers */
#define NUM_BUF 8
#define MEM_ALIGN 32

/* Vring descriptor (virtio spec 2.6) */
struct vring_desc {
    uint32_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
};

struct vring_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[];
};

struct vring_used_elem {
    uint32_t id;
    uint32_t len;
};

struct vring_used {
    uint16_t flags;
    uint16_t idx;
    struct vring_used_elem ring[];
};

#define VRING_DESC_SIZE(n) ((n) * sizeof(struct vring_desc))
#define VRING_AVAIL_SIZE(n) (sizeof(uint16_t) * 2 + (n) * sizeof(uint16_t))
#define VRING_USED_SIZE(n) (sizeof(uint16_t) * 2 + (n) * sizeof(struct vring_used_elem))
#define VRING_SIZE(n) (VRING_DESC_SIZE(n) + VRING_AVAIL_SIZE(n) + VRING_USED_SIZE(n))

#define VDEV_STATUS_SIZE 64

/* Round up */
static inline uint32_t round_up(uint32_t v, uint32_t a) {
    return (v + a - 1) & ~(a - 1);
}

/* Proper vring structures (virtio v1.0 spec) */
struct vring {
    uint16_t num;
    struct vring_desc *desc;
    struct {
        uint16_t flags;
        uint16_t idx;
        uint16_t ring[];
    } *avail;
    struct {
        uint16_t flags;
        uint16_t idx;
        struct vring_used_elem ring[];
    } *used;
};

/* Shared memory layout — packed to match virtio alignment. Placed in the
 * linker's `.shared` output section (SHARED_SRAM) exactly like the Cordio
 * transport's g_pui32IpcShm (docs/BLE_TRANSPORT_HOST_SPEC.md §A.1 — the
 * section is named `.shared`, not `SHARED_RW`; apollo510l_ble.ld collects
 * `*(.shared)` into SHARED_SRAM). */
static struct __attribute__((packed)) {
    uint8_t vdev_status[VDEV_STATUS_SIZE];

    uint8_t tx_bufs[NUM_BUF][RPMSG_BUFFER_SIZE];
    uint8_t rx_bufs[NUM_BUF][RPMSG_BUFFER_SIZE];

    struct vring_desc tx_desc[NUM_BUF];
    uint16_t tx_avail_flags;
    uint16_t tx_avail_idx;
    uint16_t tx_avail_ring[NUM_BUF];

    uint16_t tx_used_flags;
    uint16_t tx_used_idx;
    struct vring_used_elem tx_used_ring[NUM_BUF];

    struct vring_desc rx_desc[NUM_BUF];
    uint16_t rx_avail_flags;
    uint16_t rx_avail_idx;
    uint16_t rx_avail_ring[NUM_BUF];

    uint16_t rx_used_flags;
    uint16_t rx_used_idx;
    struct vring_used_elem rx_used_ring[NUM_BUF];
} s_shm __attribute__((aligned(MEM_ALIGN), section(".shared"), used));

static radio_mini_rx_cb_t s_hci_cb;
static radio_mini_rx_cb_t s_sys_cb;
static volatile bool s_ready;

/* RPMsg header prepended to every vring message */
struct __attribute__((packed)) rpmsg_hdr {
    uint32_t src;
    uint32_t dst;
    uint32_t len;
    uint16_t reserved;
    uint16_t flags;
};

/* Kick the CM4 by writing an IPC signal word to the mailbox FIFO. The HAL
 * data_write handles the FIFO-full gate internally. */
static inline void kick_cm4(void) {
    uint32_t signal = AM_HAL_IPC_MBOX_SIGNAL_MSG_M2D;
    (void)am_hal_ipc_mbox_data_write(&signal, 1);
}

static void send_rpmsg(const uint8_t *data, uint16_t len) {
    if (!s_ready || len > RPMSG_BUFFER_SIZE - sizeof(struct rpmsg_hdr))
        return;

    /* Wait for a used (returned) TX descriptor */
    uint16_t used_idx = s_shm.tx_used_idx;
    uint16_t avail_idx = s_shm.tx_avail_idx;
    uint16_t desc_idx = avail_idx & (NUM_BUF - 1);
    if (avail_idx - used_idx >= NUM_BUF)
        return;

    struct rpmsg_hdr hdr;
    hdr.src = 0;
    hdr.dst = 0;
    hdr.len = len + sizeof(struct rpmsg_hdr);
    hdr.reserved = 0;
    hdr.flags = 0;

    memcpy(s_shm.tx_bufs[desc_idx], &hdr, sizeof(hdr));
    memcpy(s_shm.tx_bufs[desc_idx] + sizeof(hdr), data, len);

    s_shm.tx_desc[desc_idx].addr = (uint32_t)(uintptr_t)s_shm.tx_bufs[desc_idx];
    s_shm.tx_desc[desc_idx].len = len + sizeof(struct rpmsg_hdr);
    s_shm.tx_desc[desc_idx].flags = 0;

    s_shm.tx_avail_ring[avail_idx & (NUM_BUF - 1)] = desc_idx;
    __asm volatile("dmb sy");
    s_shm.tx_avail_idx = avail_idx + 1;
    __asm volatile("dsb sy");

    kick_cm4();
}

static int poll_rx(void) {
    if (!s_ready)
        return 0;

    __asm volatile("dmb sy");
    uint16_t used_idx = s_shm.rx_used_idx;
    uint16_t avail_idx = s_shm.rx_avail_idx;

    while (avail_idx != used_idx) {
        uint16_t desc_idx = avail_idx & (NUM_BUF - 1);
        uint32_t buf_len = s_shm.rx_used_ring[desc_idx].len;

        uint8_t *buf = (uint8_t *)(uintptr_t)s_shm.rx_desc[desc_idx].addr;
        if (buf_len > sizeof(struct rpmsg_hdr)) {
            uint32_t payload_len = buf_len - sizeof(struct rpmsg_hdr);
            if (payload_len > RPMSG_BUFFER_SIZE - sizeof(struct rpmsg_hdr)) {
                payload_len = RPMSG_BUFFER_SIZE - sizeof(struct rpmsg_hdr);
            }
            if (s_hci_cb && payload_len > 0) {
                s_hci_cb(buf + sizeof(struct rpmsg_hdr), (uint16_t)payload_len);
            }
        }
        s_shm.rx_avail_ring[avail_idx & (NUM_BUF - 1)] = desc_idx;
        __asm volatile("dmb sy");
        s_shm.rx_avail_idx = avail_idx + 1;
        avail_idx++;
    }
    return 1;
}

int radio_mini_init(radio_mini_rx_cb_t hci_cb, radio_mini_rx_cb_t sys_cb) {
    s_hci_cb = hci_cb;
    s_sys_cb = sys_cb;
    s_ready = false;

    /* Power on the radio subsystem (RSS). The mailbox (CM55IPC) sits in the
     * RSS/network power domain, so it must be booted up before the FIFO
     * registers are readable — a bare periph_enable(NETAOL) is not enough and
     * leaves the FIFO reading garbage. The proven am_devices_510L_radio.c
     * path calls am_hal_pwrctrl_rss_bootup() here. */
    uint32_t rss_status = am_hal_pwrctrl_rss_bootup();
    if (rss_status != AM_HAL_STATUS_SUCCESS) {
        /* Retry once, mirroring the vendor path. */
        (void)am_hal_pwrctrl_rss_pwroff();
        rss_status = am_hal_pwrctrl_rss_bootup();
    }
    if (rss_status != AM_HAL_STATUS_SUCCESS) {
        printf("[radio_mini] RSS bootup failed (0x%lx)\n", (unsigned long)rss_status);
        return -1;
    }

    memset(&s_shm, 0, sizeof(s_shm));

    /* Initialize TX vring */
    for (int i = 0; i < NUM_BUF; i++) {
        s_shm.tx_desc[i].addr = (uint32_t)(uintptr_t)&s_shm.tx_bufs[i];
        s_shm.tx_desc[i].len = RPMSG_BUFFER_SIZE;
        s_shm.tx_desc[i].flags = 0;
        s_shm.tx_desc[i].next = (i + 1) & (NUM_BUF - 1);
    }
    s_shm.tx_avail_flags = 0;
    s_shm.tx_avail_idx = 0;
    s_shm.tx_used_flags = 0;
    s_shm.tx_used_idx = 0;

    /* Initialize RX vring: post all buffers for CM4 to fill */
    for (int i = 0; i < NUM_BUF; i++) {
        s_shm.rx_desc[i].addr = (uint32_t)(uintptr_t)&s_shm.rx_bufs[i];
        s_shm.rx_desc[i].len = RPMSG_BUFFER_SIZE;
        s_shm.rx_desc[i].flags = 0x02;
        s_shm.rx_desc[i].next = (i + 1) & (NUM_BUF - 1);
        s_shm.rx_avail_ring[i] = i;
    }
    s_shm.rx_avail_flags = 0;
    s_shm.rx_avail_idx = NUM_BUF;
    s_shm.rx_used_flags = 0;
    s_shm.rx_used_idx = 0;

    /* Prepare the mailbox data path: clear any pending errors (incl. the
     * CM4's IPCINIT signal after RSS boot) and set the D2M threshold so the
     * data FIFO is ready. am_hal_ipc_mbox_init() does this too, but it also
     * enables interrupts — the polling transport does not want those. */
    (void)am_hal_ipc_mbox_error_clear(0xFFFFFFFF);
    (void)am_hal_ipc_mbox_threshold_set(1);

    /* Send SHM config to CM4 via mailbox. Format (am_devices_510L_radio.c
     * ipc_shm_config_req): [signal][len][shm_addr][shm_size][buffer_size],
     * where len=3 (WITH_BUF_SIZE) for the BTDM controller — it accepts the
     * configurable buffer size. */
    uint32_t shm_addr = (uint32_t)(uintptr_t)&s_shm;
    uint32_t shm_size = sizeof(s_shm);
    uint32_t shm_cfg[5] = {
        AM_HAL_IPC_MBOX_SIGNAL_MSG_IPC_SHM_CONFIG_REQ,
        3,
        shm_addr,
        shm_size,
        RPMSG_BUFFER_SIZE,
    };
    if (am_hal_ipc_mbox_data_write(shm_cfg, 5) != AM_HAL_STATUS_SUCCESS) {
        printf("[radio_mini] shm config write failed\n");
        return -2;
    }

    /* Wait for the SHM config response (IPC_SHM_CONFIG_RSP = 0xA871). The
     * CM4 needs time to boot after RSS power-on; the vendor path waits ~500 ms
     * (50000 x 10us). Poll the FIFO on a 10us cadence for the same budget. */
    uint32_t response = 0;
    bool got_rsp = false;
    for (uint32_t timeout_us = 500000; timeout_us > 0; timeout_us -= 10) {
        if (am_hal_ipc_mbox_data_read(&response, 1) == AM_HAL_STATUS_SUCCESS) {
            if (response == AM_HAL_IPC_MBOX_SIGNAL_MSG_IPC_SHM_CONFIG_RSP) {
                got_rsp = true;
                break;
            }
        }
        am_hal_delay_us(10);
    }
    if (!got_rsp) {
        printf("[radio_mini] shm config response timeout\n");
        return -3;
    }

    s_ready = true;

    /* Fail-closed SET_RSS_OPMODE(NP) system request (docs/
     * BLE_BRINGUP_INVESTIGATION.md Fix 2): the controller must leave
     * co-processor mode before it registers its HCI handler, otherwise every
     * HCI command goes unanswered (hci_tx>0, hci_rx=0). The 0xE1 SYS_RSP
     * acknowledgement is not surfaced yet — TODO(radio_mini): route SYS_RSP
     * (0xE1) payloads to s_sys_cb and gate readiness on the opmode ack. */
    radio_mini_sys_send(NULL, 0);
    return 0;
}

void radio_mini_poll(void) {
    poll_rx();
}

bool radio_mini_work_pending(void) {
    /* Same empty/non-empty condition the poll loop uses (poll_rx compares
     * the ring *indices*); the old check compared ring *elements* at a fixed
     * slot and never reflected real queue depth. */
    return s_shm.rx_used_idx != s_shm.rx_avail_idx;
}

int radio_mini_hci_send(const uint8_t *data, uint16_t len) {
    send_rpmsg(data, len);
    return 0;
}

int radio_mini_acl_send(uint16_t conn_handle, const uint8_t *data, uint16_t len) {
    uint8_t buf[5 + len];
    buf[0] = 0x02;
    buf[1] = conn_handle & 0xFF;
    buf[2] = ((conn_handle >> 8) & 0x0F) | 0x30;
    buf[3] = len & 0xFF;
    buf[4] = (len >> 8) & 0xFF;
    memcpy(buf + 5, data, len);
    send_rpmsg(buf, sizeof(buf));
    return 0;
}

int radio_mini_sys_send(const uint8_t *data, uint16_t len) {
    /* System requests ride the same RPMsg vring as HCI; the first payload
     * byte discriminates (0xE0 = SYS_REQ, am_devices_510L_radio.h). With no
     * caller-built frame, send the SET_RSS_OPMODE(NP) request whose framing
     * the vendor uses (am_devices_510L_radio_set_rss_opmode):
     *   [type=0xE0][opcode=0x00][size=1 LE][mode=NP(1)] = e0 00 01 00 01 */
    uint8_t frame[5];
    const uint8_t *payload;
    uint16_t frame_len;
    if (data != NULL && len > 0) {
        payload = data;
        frame_len = len;
    } else {
        frame[0] = IPC_PKT_SYS_REQ;
        frame[1] = IPC_SYS_OP_SET_RSS_OPMODE;
        frame[2] = 1; /* payload length, LE */
        frame[3] = 0;
        frame[4] = IPC_RSS_OPMODE_NP;
        payload = frame;
        frame_len = sizeof(frame);
    }
    send_rpmsg(payload, frame_len);
    return 0;
}

void radio_mini_set_tx_power(int8_t dbm) {
    /* Ambiq vendor HCI: HCI_VSC_SET_TX_POWER_LEVEL_CFG_CMD_OPCODE 0xFC83,
     * one parameter byte = the txPowerLevel_t encoding (the 510L radio
     * encodes dBm directly: 0xFB = -5 dBm .. 0x07 = +7 dBm) — same command
     * HciVscUpdateTxpwrLevel() sends (hci_drv_510L_radio.c) and what the
     * Cordio image sets to +4 dBm (ble_peripheral.c). */
    uint8_t frame[5];
    frame[0] = 0x01; /* H4 HCI command */
    frame[1] = 0x83; /* opcode 0xFC83, LE */
    frame[2] = 0xFC;
    frame[3] = 0x01;         /* parameter total length */
    frame[4] = (uint8_t)dbm; /* txPowerLevel_t / dBm */
    send_rpmsg(frame, sizeof(frame));
}
