/* SPDX-License-Identifier: BSD-3-Clause */
#include "sr1120_spi_fake.h"

#include <string.h>

static void sr1120_fake_refresh_irq(sr1120_fake_t *fake) {
    fake->irq_line = (fake->irq_flags & fake->irq_enable) != 0U;
}

void sr1120_fake_init(sr1120_fake_t *fake) {
    memset(fake, 0, sizeof(*fake));
    fake->spi.ctx = fake;
    fake->spi.transfer = sr1120_fake_transfer;
    fake->spi.irq_level = sr1120_fake_irq_level;
}

void sr1120_fake_raise_irq(sr1120_fake_t *fake, uint16_t flags) {
    fake->irq_flags |= flags;
    sr1120_fake_refresh_irq(fake);
}

void sr1120_fake_load_rx(sr1120_fake_t *fake, const uint8_t *bytes, size_t len) {
    if (len > SR1120_FAKE_FIFO_CAP - fake->rx_len) {
        len = SR1120_FAKE_FIFO_CAP - fake->rx_len;
    }
    memcpy(&fake->rx_fifo[fake->rx_len], bytes, len);
    fake->rx_len += len;
    fake->regs[SR1120_REG_RXBUFLOAD] = (uint16_t)fake->rx_len;
}

bool sr1120_fake_irq_level(void *ctx) {
    const sr1120_fake_t *fake = (const sr1120_fake_t *)ctx;
    return fake->irq_line;
}

int sr1120_fake_transfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len) {
    sr1120_fake_t *fake = (sr1120_fake_t *)ctx;
    if (tx == NULL || len < 2U) {
        return -1;
    }
    fake->transactions++;
    if (fake->fail_at != 0U && fake->transactions == fake->fail_at) {
        return -1;
    }
    fake->last_cmd = tx[0];
    const size_t captured = len < sizeof(fake->last_tx) ? len : sizeof(fake->last_tx);
    memcpy(fake->last_tx, tx, captured);

    const uint8_t cmd = tx[0];
    const uint8_t addr = (uint8_t)(cmd & SR1120_ADDR_MASK);
    const bool burst = (cmd & SR1120_CMD_BURST) != 0U;
    const bool write = (cmd & SR1120_CMD_WRITE) != 0U;

    if (burst) {
        fake->last_burst_cmd = cmd;
        if (addr != SR1120_REG_DATA) {
            return -1; /* this fake only models the FIFO burst window */
        }
        const size_t count = len - 1U;
        if (write) {
            if (count > SR1120_FAKE_FIFO_CAP - fake->tx_len) {
                return -1;
            }
            memcpy(&fake->tx_fifo[fake->tx_len], &tx[1], count);
            fake->tx_len += count;
            fake->regs[SR1120_REG_TXBUFLOAD] = (uint16_t)fake->tx_len;
            fake->burst_writes++;
        } else {
            if (rx == NULL) {
                return -1;
            }
            for (size_t i = 0U; i < count; i++) {
                rx[i + 1U] = i < fake->rx_len ? fake->rx_fifo[i] : 0U;
            }
            const size_t popped = count < fake->rx_len ? count : fake->rx_len;
            memmove(fake->rx_fifo, &fake->rx_fifo[popped], fake->rx_len - popped);
            fake->rx_len -= popped;
            fake->regs[SR1120_REG_RXBUFLOAD] = (uint16_t)fake->rx_len;
            fake->burst_reads++;
        }
        if (rx != NULL) {
            rx[0] = 0U;
        }
        return 0;
    }

    if (len != 3U) {
        return -1; /* a normal register frame is cmd + MSB + LSB */
    }
    if (write) {
        const uint16_t value = (uint16_t)(((uint16_t)tx[1] << 8) | tx[2]);
        fake->regs[addr] = value;
        fake->writes[addr]++;
        if (addr == SR1120_REG_IRQ) {
            fake->irq_enable = value;
            sr1120_fake_refresh_irq(fake);
        }
        if (addr == SR1120_REG_CTRL) {
            if ((value & 0x04U) != 0U) { /* FLUSHRX */
                fake->rx_len = 0U;
                fake->regs[SR1120_REG_RXBUFLOAD] = 0U;
            }
            if ((value & 0x08U) != 0U) { /* FLUSHTX */
                fake->tx_len = 0U;
                fake->regs[SR1120_REG_TXBUFLOAD] = 0U;
            }
        }
    } else {
        uint16_t value = fake->regs[addr];
        if (addr == SR1120_REG_IRQ) {
            value = fake->irq_flags;
            fake->irq_flags = 0U; /* datasheet table 6.23: cleared by read */
            sr1120_fake_refresh_irq(fake);
        }
        rx[0] = 0U;
        rx[1] = (uint8_t)(value >> 8);
        rx[2] = (uint8_t)(value & 0xFFU);
    }
    return 0;
}
