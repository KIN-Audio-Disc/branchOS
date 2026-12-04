/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * SR1120 fake-SPI framing tests (docs/SR1120.md).
 *
 * These tests pin the host-side framing contract only: CSN transaction shape,
 * register command encoding, FIFO staging/popping and IRQ flag semantics as
 * modelled by the fake. They do NOT prove RF behaviour, FIFO depth, range,
 * throughput, ranging, timing or any other hardware property.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sr1120.h"
#include "sr1120_spi_fake.h"

static void test_init_framing(void) {
    sr1120_fake_t fake;
    sr1120_fake_init(&fake);
    sr1120_t dev;

    assert(sr1120_init(&dev, &fake.spi) == SR1120_OK);
    assert(dev.initialized);
    /* Four normal 16-bit register frames: config, packet config, packet
     * sizes, control flush. Commands are 0x40|addr (write, non-burst). */
    assert(fake.transactions == 4U);
    assert(fake.writes[SR1120_REG_CONFIG] == 1U);
    assert(fake.regs[SR1120_REG_CONFIG] == SR1120_CFG_IRQ_ACTIVE_HIGH);
    assert(fake.writes[SR1120_REG_PACKET_CFG] == 1U);
    assert(fake.regs[SR1120_REG_PACKET_CFG] == SR1120_PACKET_SIZESRC);
    assert(fake.writes[SR1120_REG_PKT_SIZE] == 1U);
    assert(fake.regs[SR1120_REG_PKT_SIZE] == 0x1010U);
    assert(fake.writes[SR1120_REG_CTRL] == 1U);
    assert(fake.regs[SR1120_REG_CTRL] == SR1120_CTRL_FLUSH_FIFOS);
    assert(fake.last_cmd == (uint8_t)(SR1120_CMD_WRITE | SR1120_REG_CTRL));
}

static void test_register_framing(void) {
    sr1120_fake_t fake;
    sr1120_fake_init(&fake);
    sr1120_t dev;
    assert(sr1120_init(&dev, &fake.spi) == SR1120_OK);

    assert(sr1120_reg_write(&dev, 0x2FU, 0x1234U) == SR1120_OK);
    assert(fake.last_cmd == 0x6FU);
    assert(fake.last_tx[0] == 0x6FU);
    assert(fake.last_tx[1] == 0x12U && fake.last_tx[2] == 0x34U);
    assert(fake.writes[0x2FU] == 1U && fake.regs[0x2FU] == 0x1234U);

    uint16_t value = 0U;
    assert(sr1120_reg_read(&dev, 0x2FU, &value) == SR1120_OK);
    assert(value == 0x1234U);
    assert(fake.last_cmd == 0x2FU);
    assert(fake.last_tx[0] == 0x2FU);
    /* Read frames send two dummy data bytes; the value comes back on MISO. */
    assert(fake.last_tx[1] == 0U && fake.last_tx[2] == 0U);

    assert(sr1120_reg_read(&dev, 0x40U, &value) == SR1120_ERR_ARG);
    assert(sr1120_reg_write(&dev, 0x40U, 0U) == SR1120_ERR_ARG);
}

static void test_packet_tx_frame(void) {
    sr1120_fake_t fake;
    sr1120_fake_init(&fake);
    sr1120_t dev;
    assert(sr1120_init(&dev, &fake.spi) == SR1120_OK);

    const uint8_t payload[4] = {0xDEU, 0xADU, 0xBEU, 0xEFU};
    assert(sr1120_tx_frame(&dev, payload, sizeof(payload)) == SR1120_OK);

    /* One burst write frame: 0x80|0x40|0x38, then the payload bytes, then
     * CSN high. TXPKTSIZE is the high half of 0x37; STARTTX is bit4 of 0x3B. */
    assert(fake.burst_writes == 1U);
    assert(fake.last_burst_cmd == 0xF8U);
    assert(fake.last_tx[0] == 0x7BU);                  /* last frame is STARTTX, not the burst */
    assert(fake.regs[SR1120_REG_PKT_SIZE] == 0x0410U); /* RX=16, TX=4 */
    assert(fake.regs[SR1120_REG_CTRL] == SR1120_CTRL_STARTTX);
    assert(fake.tx_len == sizeof(payload));
    assert(memcmp(fake.tx_fifo, payload, sizeof(payload)) == 0);
}

static void test_packet_rx_frame(void) {
    sr1120_fake_t fake;
    sr1120_fake_init(&fake);
    sr1120_t dev;
    assert(sr1120_init(&dev, &fake.spi) == SR1120_OK);

    const uint8_t incoming[5] = {0x01U, 0x02U, 0x03U, 0x04U, 0x05U};
    sr1120_fake_load_rx(&fake, incoming, sizeof(incoming));
    assert(fake.regs[SR1120_REG_RXBUFLOAD] == sizeof(incoming));

    uint8_t out[8] = {0U};
    size_t length = 0U;
    assert(sr1120_rx_frame(&dev, out, sizeof(out), &length) == SR1120_OK);
    assert(length == sizeof(incoming));
    assert(memcmp(out, incoming, sizeof(incoming)) == 0);
    assert(fake.burst_reads == 1U);
    assert(fake.last_burst_cmd == 0xB8U); /* burst read of 0x38 */
    assert(fake.rx_len == 0U);
    assert(fake.regs[SR1120_REG_RXBUFLOAD] == 0U);
}

static void test_irq_assert_and_clear(void) {
    sr1120_fake_t fake;
    sr1120_fake_init(&fake);
    sr1120_t dev;
    assert(sr1120_init(&dev, &fake.spi) == SR1120_OK);

    /* RXEND enable written to 0x10 (the low half is write-only enables). */
    assert(sr1120_reg_write(&dev, SR1120_REG_IRQ, SR1120_IRQ_RXEND) == SR1120_OK);
    assert(!fake.irq_line);

    sr1120_fake_raise_irq(&fake, SR1120_IRQ_RXEND);
    bool asserted = false;
    assert(sr1120_irq_asserted(&dev, &asserted) == SR1120_OK);
    assert(asserted && fake.irq_line);

    /* Reading 0x10 reports flags and clears them; the fake deasserts IRQ. */
    uint16_t flags = 0U;
    assert(sr1120_irq_status(&dev, &flags) == SR1120_OK);
    assert(flags == SR1120_IRQ_RXEND);
    assert(!fake.irq_line);
    assert(fake.last_cmd == SR1120_REG_IRQ);

    /* A second latch is acknowledged by a read, not by a register write. */
    sr1120_fake_raise_irq(&fake, SR1120_IRQ_RXEND);
    assert(fake.irq_line);
    const unsigned writes_before = fake.writes[SR1120_REG_IRQ];
    assert(sr1120_irq_clear(&dev) == SR1120_OK);
    assert(!fake.irq_line);
    assert(fake.writes[SR1120_REG_IRQ] == writes_before);
}

static void test_refusal_paths(void) {
    sr1120_fake_t fake;
    sr1120_fake_init(&fake);
    sr1120_t dev;

    unsigned before = fake.transactions;
    assert(sr1120_init(NULL, &fake.spi) == SR1120_ERR_ARG);
    assert(sr1120_init(&dev, NULL) == SR1120_ERR_ARG);
    sr1120_t uninitialized;
    memset(&uninitialized, 0, sizeof(uninitialized));
    uint16_t value = 0U;
    assert(sr1120_reg_read(&uninitialized, SR1120_REG_CONFIG, &value) == SR1120_ERR_ARG);
    assert(fake.transactions == before);

    assert(sr1120_init(&dev, &fake.spi) == SR1120_OK);
    before = fake.transactions;

    uint8_t oversized[SR1120_PAYLOAD_MAX + 1U] = {0U};
    assert(sr1120_tx_frame(&dev, NULL, 1U) == SR1120_ERR_ARG);
    assert(sr1120_tx_frame(&dev, oversized, 0U) == SR1120_ERR_TOO_LARGE);
    assert(sr1120_tx_frame(&dev, oversized, sizeof(oversized)) == SR1120_ERR_TOO_LARGE);
    assert(fake.transactions == before); /* refused before any SPI traffic */

    uint8_t out[8] = {0U};
    size_t length = 0U;
    assert(sr1120_rx_frame(&dev, out, sizeof(out), &length) == SR1120_ERR_NO_DATA);
    assert(fake.transactions == before + 1U); /* only the RXBUFLOAD read */

    const uint8_t incoming[4] = {0xAAU, 0xBBU, 0xCCU, 0xDDU};
    sr1120_fake_load_rx(&fake, incoming, sizeof(incoming));
    assert(sr1120_rx_frame(&dev, out, 3U, &length) == SR1120_ERR_SHORT_BUFFER);
    assert(fake.rx_len == sizeof(incoming)); /* refused without popping */
    assert(fake.burst_reads == 0U);

    /* No IRQ line callback: assertion sampling is unavailable, not silently
     * reported as "not asserted". */
    sr1120_spi_t no_irq_line = fake.spi;
    no_irq_line.irq_level = NULL;
    sr1120_t no_irq_dev;
    assert(sr1120_init(&no_irq_dev, &no_irq_line) == SR1120_OK);
    bool asserted = true;
    assert(sr1120_irq_asserted(&no_irq_dev, &asserted) == SR1120_ERR_ARG);

    /* An injected transfer failure must propagate, and a failed init must
     * leave the device uninitialized. */
    fake.fail_at = fake.transactions + 1U;
    assert(sr1120_reg_read(&dev, SR1120_REG_CONFIG, &value) == SR1120_ERR_SPI);
    fake.fail_at = 0U;

    sr1120_fake_t failed;
    sr1120_fake_init(&failed);
    sr1120_t failed_dev;
    failed.fail_at = 1U;
    assert(sr1120_init(&failed_dev, &failed.spi) == SR1120_ERR_SPI);
    assert(!failed_dev.initialized);
}

int main(void) {
    test_init_framing();
    test_register_framing();
    test_packet_tx_frame();
    test_packet_rx_frame();
    test_irq_assert_and_clear();
    test_refusal_paths();
    puts("sr1120 fake-SPI framing: init, registers, TX, RX, IRQ, refusals OK");
    return 0;
}
