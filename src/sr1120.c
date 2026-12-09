/* SPDX-License-Identifier: BSD-3-Clause */
#include "sr1120.h"

#include <string.h>

#include "miniuwb/miniuwb_modules.h"

static bool sr1120_ready(const sr1120_t *dev) {
    return dev != NULL && dev->initialized && dev->spi != NULL && dev->spi->transfer != NULL;
}

static sr1120_status_t sr1120_xfer(const sr1120_t *dev, const uint8_t *tx, uint8_t *rx,
                                   size_t len) {
    if (dev->spi->transfer(dev->spi->ctx, tx, rx, len) != 0) {
        return SR1120_ERR_SPI;
    }
    return SR1120_OK;
}

/* 16-bit register access: command byte + MSB + LSB, one CSN transaction. */
static sr1120_status_t sr1120_write_reg(const sr1120_t *dev, uint8_t addr, uint16_t value) {
    if (addr > SR1120_ADDR_MASK) {
        return SR1120_ERR_ARG;
    }
    const uint8_t tx[3] = {
        (uint8_t)(SR1120_CMD_WRITE | addr),
        (uint8_t)(value >> 8),
        (uint8_t)(value & 0xFFU),
    };
    return sr1120_xfer(dev, tx, NULL, sizeof(tx));
}

static sr1120_status_t sr1120_read_reg(const sr1120_t *dev, uint8_t addr, uint16_t *value) {
    if (value == NULL || addr > SR1120_ADDR_MASK) {
        return SR1120_ERR_ARG;
    }
    const uint8_t tx[3] = {(uint8_t)(SR1120_CMD_READ | addr), 0U, 0U};
    uint8_t rx[3] = {0U, 0U, 0U};
    const sr1120_status_t status = sr1120_xfer(dev, tx, rx, sizeof(tx));
    if (status != SR1120_OK) {
        return status;
    }
    *value = (uint16_t)(((uint16_t)rx[1] << 8) | (uint16_t)rx[2]);
    return SR1120_OK;
}

sr1120_status_t sr1120_init(sr1120_t *dev, const sr1120_spi_t *spi) {
    if (dev == NULL || spi == NULL || spi->transfer == NULL) {
        return SR1120_ERR_ARG;
    }
    memset(dev, 0, sizeof(*dev));
    dev->spi = spi;

    /* SPI mode 0 and the datasheet's active-high IRQ reset value; keep QSPI
     * disabled. Set SIZESRC (use TXPKTSIZE) with OPTRANGI left at its reserved
     * zero, then the default 16-byte payload size and a FIFO flush. */
    sr1120_status_t status = sr1120_write_reg(dev, SR1120_REG_CONFIG, SR1120_CFG_IRQ_ACTIVE_HIGH);
    if (status != SR1120_OK) {
        return status;
    }
    status = sr1120_write_reg(dev, SR1120_REG_PACKET_CFG, SR1120_PACKET_SIZESRC);
    if (status != SR1120_OK) {
        return status;
    }
    status = sr1120_write_reg(dev, SR1120_REG_PKT_SIZE,
                              (uint16_t)(SR1120_DEFAULT_PKT_SIZE | (SR1120_DEFAULT_PKT_SIZE << 8)));
    if (status != SR1120_OK) {
        return status;
    }
    status = sr1120_write_reg(dev, SR1120_REG_CTRL, SR1120_CTRL_FLUSH_FIFOS);
    if (status != SR1120_OK) {
        return status;
    }
    dev->initialized = true;
    return SR1120_OK;
}

sr1120_status_t sr1120_reg_write(sr1120_t *dev, uint8_t addr, uint16_t value) {
    if (!sr1120_ready(dev)) {
        return SR1120_ERR_ARG;
    }
    return sr1120_write_reg(dev, addr, value);
}

sr1120_status_t sr1120_reg_read(sr1120_t *dev, uint8_t addr, uint16_t *value) {
    if (!sr1120_ready(dev)) {
        return SR1120_ERR_ARG;
    }
    return sr1120_read_reg(dev, addr, value);
}

sr1120_status_t sr1120_tx_frame(sr1120_t *dev, const uint8_t *payload, size_t len) {
    if (!sr1120_ready(dev) || payload == NULL) {
        return SR1120_ERR_ARG;
    }
    if (len == 0U || len > SR1120_PAYLOAD_MAX) {
        return SR1120_ERR_TOO_LARGE;
    }

    uint16_t size_reg = 0U;
    sr1120_status_t status = sr1120_read_reg(dev, SR1120_REG_PKT_SIZE, &size_reg);
    if (status != SR1120_OK) {
        return status;
    }
    /* Preserve RXPKTSIZE; TXPKTSIZE is bits 15:8 of 0x37. */
    status =
        sr1120_write_reg(dev, SR1120_REG_PKT_SIZE, (uint16_t)((size_reg & 0x00FFU) | (len << 8)));
    if (status != SR1120_OK) {
        return status;
    }

    /* Burst transfers stay inside one CSN frame until the line is raised. */
    uint8_t tx[1U + SR1120_PAYLOAD_MAX];
    tx[0] = (uint8_t)(SR1120_CMD_BURST | SR1120_CMD_WRITE | SR1120_REG_DATA);
    memcpy(&tx[1], payload, len);
    status = sr1120_xfer(dev, tx, NULL, len + 1U);
    if (status != SR1120_OK) {
        return status;
    }

    uint16_t staged = 0U;
    status = sr1120_read_reg(dev, SR1120_REG_TXBUFLOAD, &staged);
    if (status != SR1120_OK) {
        return status;
    }
    if (staged != (uint16_t)len) {
        return SR1120_ERR_FIFO;
    }
    return sr1120_write_reg(dev, SR1120_REG_CTRL, SR1120_CTRL_STARTTX);
}

sr1120_status_t sr1120_rx_frame(sr1120_t *dev, uint8_t *payload, size_t cap, size_t *out_len) {
    if (!sr1120_ready(dev) || payload == NULL || out_len == NULL) {
        return SR1120_ERR_ARG;
    }
    uint16_t load = 0U;
    const sr1120_status_t status = sr1120_read_reg(dev, SR1120_REG_RXBUFLOAD, &load);
    if (status != SR1120_OK) {
        return status;
    }
    if (load == 0U) {
        return SR1120_ERR_NO_DATA;
    }
    if ((size_t)load > cap) {
        return SR1120_ERR_SHORT_BUFFER;
    }

    uint8_t tx[1U + SR1120_PAYLOAD_MAX] = {0U};
    uint8_t rx[1U + SR1120_PAYLOAD_MAX] = {0U};
    tx[0] = (uint8_t)(SR1120_CMD_BURST | SR1120_CMD_READ | SR1120_REG_DATA);
    const sr1120_status_t burst = sr1120_xfer(dev, tx, rx, (size_t)load + 1U);
    if (burst != SR1120_OK) {
        return burst;
    }
    memcpy(payload, &rx[1], load);
    *out_len = (size_t)load;
    return SR1120_OK;
}

sr1120_status_t sr1120_irq_asserted(const sr1120_t *dev, bool *asserted) {
    if (dev == NULL || asserted == NULL || dev->spi == NULL || dev->spi->irq_level == NULL) {
        return SR1120_ERR_ARG;
    }
    *asserted = dev->spi->irq_level(dev->spi->ctx);
    return SR1120_OK;
}

sr1120_status_t sr1120_irq_status(sr1120_t *dev, uint16_t *flags) {
    if (!sr1120_ready(dev) || flags == NULL) {
        return SR1120_ERR_ARG;
    }
    const sr1120_status_t status = sr1120_read_reg(dev, SR1120_REG_IRQ, flags);
    if (status == SR1120_OK) {
        dev->last_irq_flags = *flags;
    }
    return status;
}

sr1120_status_t sr1120_irq_clear(sr1120_t *dev) {
    if (!sr1120_ready(dev)) {
        return SR1120_ERR_ARG;
    }
    /* Datasheet table 6.23: flags are cleared by a register read. */
    uint16_t ignored = 0U;
    const sr1120_status_t status = sr1120_read_reg(dev, SR1120_REG_IRQ, &ignored);
    if (status == SR1120_OK) {
        dev->last_irq_flags = 0U;
    }
    return status;
}

sr1120_status_t sr1120_mu_action(const mu_event_t *event, mu_action_t *action) {
    if (event == NULL || action == NULL) {
        return SR1120_ERR_ARG;
    }
    memset(action, 0, sizeof(*action));
    action->now_ms = event->now_ms;
    action->session_id = event->session_id;
    action->peer_id = event->peer_id;

    switch ((mu_event_type_t)event->type) {
    case MU_EVT_INIT:
        action->type = MU_ACT_INIT;
        break;
    case MU_EVT_RESET_DONE:
        action->type = MU_ACT_RESET;
        break;
    case MU_EVT_ROLE_CHANGED:
        action->type = MU_ACT_SET_ROLE;
        action->role = event->state;
        break;
    case MU_EVT_SESSION_STARTED:
        action->type = MU_ACT_SESSION_START;
        break;
    case MU_EVT_SESSION_STOPPED:
        action->type = MU_ACT_SESSION_STOP;
        break;
    case MU_EVT_RANGING_DONE:
        /* A range sample is an observation; convergence and distance are
         * engine decisions, never made in this driver. */
        action->type = MU_ACT_OBSERVE;
        action->value = event->ticks;
        break;
    case MU_EVT_STALE:
    case MU_EVT_TIMEOUT:
        action->type = MU_ACT_TICK;
        break;
    case MU_EVT_NONE:
    default:
        action->type = MU_ACT_NONE;
        break;
    }
    return SR1120_OK;
}

sr1120_status_t sr1120_mu_tx_frame(sr1120_t *dev, const mu_action_t *action, uint8_t *frame,
                                   size_t cap, size_t *frame_len) {
    if (!sr1120_ready(dev) || action == NULL || frame == NULL || frame_len == NULL) {
        return SR1120_ERR_ARG;
    }
    const size_t encoded = mu_frame_encode(frame, cap, action);
    if (encoded == 0U || encoded > SR1120_PAYLOAD_MAX) {
        return SR1120_ERR_TOO_LARGE;
    }
    *frame_len = encoded;
    return sr1120_tx_frame(dev, frame, encoded);
}
