/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Fake SR1120 SPI target for host tests. It is a transaction-level model of
 * the datasheet's CSN framing and register semantics (§1.7, §6.10, §6.22-6.24).
 * It deliberately models NO radio behaviour: no air packet, no CRC, no timing.
 */
#ifndef SR1120_SPI_FAKE_H
#define SR1120_SPI_FAKE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sr1120.h"

#define SR1120_FAKE_FIFO_CAP 512U

typedef struct {
    uint16_t regs[64];
    unsigned writes[64];
    uint16_t irq_enable; /* written via 0x10 */
    uint16_t irq_flags;  /* latched flags, read via 0x10 clears them */
    bool irq_line;
    uint8_t tx_fifo[SR1120_FAKE_FIFO_CAP];
    size_t tx_len;
    uint8_t rx_fifo[SR1120_FAKE_FIFO_CAP];
    size_t rx_len;
    unsigned transactions;
    unsigned burst_writes;
    unsigned burst_reads;
    uint8_t last_cmd;
    uint8_t last_burst_cmd;
    uint8_t last_tx[8]; /* first bytes of the most recent transaction */
    unsigned fail_at;   /* 1-based transaction number to fail, 0 = none */
    sr1120_spi_t spi;
} sr1120_fake_t;

void sr1120_fake_init(sr1120_fake_t *fake);
int sr1120_fake_transfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
bool sr1120_fake_irq_level(void *ctx);
void sr1120_fake_raise_irq(sr1120_fake_t *fake, uint16_t flags);
void sr1120_fake_load_rx(sr1120_fake_t *fake, const uint8_t *bytes, size_t len);

#endif /* SR1120_SPI_FAKE_H */
