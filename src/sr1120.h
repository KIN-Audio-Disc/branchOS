/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * SR1120 LE-UWB radio: host-neutral CSN-framed SPI register/packet driver.
 *
 * Scope (docs/SR1120.md): this module defines the *wire framing* the firmware
 * driver uses. It has no pin map, no HAL dependency and no claims about RF
 * behaviour, FIFO depth, throughput, range or ranging. A board binding injects
 * an SPI implementation; the host test injects a fake instead.
 *
 * Datasheet: DSP-AS-UN-001_Ext_Datasheet_SR1120_2026-10-27.pdf,
 *   1.7 SPI/QSPI interface (command byte, CSN framing),
 *   2.4 Packet Structure (1..255 byte payload size field),
 *   6.10/6.18-6.24 (IRQ, packet config, FIFO registers).
 */
#ifndef SR1120_H
#define SR1120_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "miniuwb/miniuwb_abi.h"

/* Register addresses from datasheet §6. All registers are 16-bit and carry a
 * 6-bit address in the command byte. */
enum {
    SR1120_REG_CONFIG = 0x01U,     /* SPI mode, IRQ polarity (§6.1) */
    SR1120_REG_IRQ = 0x10U,        /* IRQ enables (write) / flags (read) (§6.10) */
    SR1120_REG_PACKET_CFG = 0x34U, /* packet field enables (§6.19) */
    SR1120_REG_PKT_SIZE = 0x37U,   /* RXPKTSIZE low, TXPKTSIZE high (§6.21) */
    SR1120_REG_DATA = 0x38U,       /* TX push / RX pop (§6.22) */
    SR1120_REG_RXBUFLOAD = 0x39U,  /* RX FIFO byte count (§6.23) */
    SR1120_REG_TXBUFLOAD = 0x3AU,  /* TX FIFO byte count (§6.23) */
    SR1120_REG_CTRL = 0x3BU        /* flush/start commands (§6.24) */
};

/* Command byte: bit7 burst, bit6 write, bits5:0 address (datasheet table 1.7). */
#define SR1120_CMD_READ 0x00U
#define SR1120_CMD_WRITE 0x40U
#define SR1120_CMD_BURST 0x80U
#define SR1120_ADDR_MASK 0x3FU

/* Datasheet §2.4 allows a packet-size field of 1..255 bytes. We refuse 256,
 * without asserting anything about physical FIFO capacity (overview says
 * 256 bytes, §1.2 says 2 kbit and Figure 2.3 says up to 2040 bits). */
#define SR1120_PAYLOAD_MAX 255U
#define SR1120_DEFAULT_PKT_SIZE 16U

/* Register bits used by this driver. SIZESRC=1 selects TXPKTSIZE, OPTRANGI=0
 * is the datasheet's reserved value (§6.19); no ranging claim is made. */
#define SR1120_CFG_IRQ_ACTIVE_HIGH 0x2000U
#define SR1120_PACKET_SIZESRC 0x0200U
#define SR1120_CTRL_FLUSH_FIFOS 0x0CU
#define SR1120_CTRL_STARTTX 0x10U

#define SR1120_IRQ_RXEND 0x0010U

typedef enum {
    SR1120_OK = 0,
    SR1120_ERR_ARG,          /* null argument, bad address, no IRQ line */
    SR1120_ERR_SPI,          /* injected transfer failed */
    SR1120_ERR_TOO_LARGE,    /* payload exceeds the packet-size field */
    SR1120_ERR_NO_DATA,      /* RX FIFO empty */
    SR1120_ERR_SHORT_BUFFER, /* caller buffer smaller than RX FIFO load */
    SR1120_ERR_FIFO          /* staged TX count disagrees with TXBUFLOAD */
} sr1120_status_t;

/*
 * One transfer call is exactly one CSN-low / CSN-high transaction. tx[0] is
 * the command byte, tx[1..] the data; rx may be NULL for write frames.
 * irq_level is optional: it lets a caller sample the device IRQ line without
 * an SPI read (which would clear the flags).
 */
typedef int (*sr1120_spi_transfer_fn)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
typedef bool (*sr1120_irq_level_fn)(void *ctx);

typedef struct {
    void *ctx;
    sr1120_spi_transfer_fn transfer;
    sr1120_irq_level_fn irq_level;
} sr1120_spi_t;

typedef struct {
    const sr1120_spi_t *spi;
    uint16_t last_irq_flags;
    bool initialized;
} sr1120_t;

sr1120_status_t sr1120_init(sr1120_t *dev, const sr1120_spi_t *spi);
sr1120_status_t sr1120_reg_write(sr1120_t *dev, uint8_t addr, uint16_t value);
sr1120_status_t sr1120_reg_read(sr1120_t *dev, uint8_t addr, uint16_t *value);

/* Packet TX stages a burst write to 0x38, verifies TXBUFLOAD, then issues
 * STARTTX. Packet RX reads RXBUFLOAD first and refuses rather than truncating. */
sr1120_status_t sr1120_tx_frame(sr1120_t *dev, const uint8_t *payload, size_t len);
sr1120_status_t sr1120_rx_frame(sr1120_t *dev, uint8_t *payload, size_t cap, size_t *out_len);

/* Flags are cleared by a register read (datasheet table 6.23), not by a
 * write-one-to-clear. irq_status consumes the flags; irq_clear explicitly
 * repeats the read for callers that only want to acknowledge. */
sr1120_status_t sr1120_irq_asserted(const sr1120_t *dev, bool *asserted);
sr1120_status_t sr1120_irq_status(sr1120_t *dev, uint16_t *flags);
sr1120_status_t sr1120_irq_clear(sr1120_t *dev);

/* Radio-event -> engine-action translation. This is a POD conversion only:
 * session/ranging/state decisions stay in the pinned miniUWB engine. The
 * action carries the event's now_ms unchanged (the engine never reads a
 * clock). */
sr1120_status_t sr1120_mu_action(const mu_event_t *event, mu_action_t *action);

/* Encode an engine action with the engine's pure frame writer and push it
 * through the same single-CSN burst path as any other SR1120 packet. */
sr1120_status_t sr1120_mu_tx_frame(sr1120_t *dev, const mu_action_t *action, uint8_t *frame,
                                   size_t cap, size_t *frame_len);

#endif /* SR1120_H */
