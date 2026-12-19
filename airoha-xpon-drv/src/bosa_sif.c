// SPDX-License-Identifier: GPL-2.0-only
/*
 * Airoha SIF I2C master for the optical BOSA bus (0x1fbf8000).
 *
 * The programming model is re-derived from the read-only SDK
 * linux/drivers/i2c/busses/i2c-airoha.c:
 *   - SIFMCTL0 0x40: clock divider [27:16], enable bit 1, SCL stretch bit 0
 *   - SIFMCTL1 0x44: ACK bits [23:16], page length [10:8], mode [6:4], TRI bit 0
 *   - SIFMD0 0x50 / SIFMD1 0x54: up to 8 data bytes per page
 *   - a command is issued by writing mode | TRI | PGLEN, then polling TRI to 0
 *   - the 7-bit address byte (addr << 1 | read) is sent with a WRITE command
 *   - reads use READ for all but the final byte and READ_LAST for the last byte
 * This driver issues one-byte pages, so every transfer is a plain byte stream.
 */
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/mutex.h>
#include <linux/math64.h>
#include <linux/errno.h>
#include <linux/string.h>

#include "airoha_bosa.h"

static int airoha_sif_wait_idle(struct airoha_sif_i2c *i2c)
{
	u32 val;

	/* All callers hold i2c->lock (mutex); sleep instead of 1 s busy-wait. */
	return readl_relaxed_poll_timeout(i2c->base + AIROHA_SIF_REG_SIFMCTL1,
					  val, !(val & AIROHA_SIF_SM0CTL1_TRI),
					  20, 50000);
}

static void airoha_sif_reset_hw(struct airoha_sif_i2c *i2c)
{
	/*
	 * Do not set SM0CTL0_ODRAIN: its meaning is inverted and open-drain
	 * mode is selected by clearing it (SDK comment at i2c-airoha.c:81).
	 */
	writel(((i2c->clk_div << 16) & AIROHA_SIF_SM0CTL0_CLK_DIV_MASK) |
	       AIROHA_SIF_SM0CTL0_EN | AIROHA_SIF_SM0CTL0_SCL_STRETCH,
	       i2c->base + AIROHA_SIF_REG_SIFMCTL0);
}

static int airoha_sif_cmd(struct airoha_sif_i2c *i2c, u32 cmd, u32 page_len)
{
	writel(cmd | AIROHA_SIF_SM0CTL1_TRI | AIROHA_SIF_SM0CTL1_PGLEN(page_len),
	       i2c->base + AIROHA_SIF_REG_SIFMCTL1);
	return airoha_sif_wait_idle(i2c);
}

static int airoha_sif_start(struct airoha_sif_i2c *i2c)
{
	writel(AIROHA_SIF_SM0CTL1_START | AIROHA_SIF_SM0CTL1_TRI,
	       i2c->base + AIROHA_SIF_REG_SIFMCTL1);
	return airoha_sif_wait_idle(i2c);
}

static int airoha_sif_stop(struct airoha_sif_i2c *i2c)
{
	writel(AIROHA_SIF_SM0CTL1_STOP | AIROHA_SIF_SM0CTL1_TRI,
	       i2c->base + AIROHA_SIF_REG_SIFMCTL1);
	return airoha_sif_wait_idle(i2c);
}

static int airoha_sif_send_addr(struct airoha_sif_i2c *i2c, u8 addr7, bool rd)
{
	u8 addr_byte = (u8)((addr7 << 1) | (rd ? 1 : 0));
	u32 ack;
	int ret;

	writel(addr_byte, i2c->base + AIROHA_SIF_REG_SIFMD0);
	ret = airoha_sif_cmd(i2c, AIROHA_SIF_SM0CTL1_WRITE, 1);
	if (ret)
		return ret;

	ack = readl(i2c->base + AIROHA_SIF_REG_SIFMCTL1);
	ack = (ack & AIROHA_SIF_SM0CTL1_ACK_MASK) >> 16;
	return (ack & BIT(0)) ? 0 : -ENXIO;
}

static int airoha_sif_write_bytes(struct airoha_sif_i2c *i2c,
				  const u8 *buf, size_t len)
{
	size_t off;

	/* The SIF data registers hold up to 8 bytes per page (SIFMD0/SIFMD1). */
	for (off = 0; off < len; off += 8) {
		size_t n = min(len - off, (size_t)8);
		u8 page[8] = { 0 };
		u32 d0, d1, ack, expected;
		int ret;

		memcpy(page, buf + off, n);
		memcpy(&d0, page, 4);
		memcpy(&d1, page + 4, 4);
		writel(d0, i2c->base + AIROHA_SIF_REG_SIFMD0);
		writel(d1, i2c->base + AIROHA_SIF_REG_SIFMD1);
		ret = airoha_sif_cmd(i2c, AIROHA_SIF_SM0CTL1_WRITE, n);
		if (ret)
			return ret;
		ack = readl(i2c->base + AIROHA_SIF_REG_SIFMCTL1);
		ack = (ack & AIROHA_SIF_SM0CTL1_ACK_MASK) >> 16;
		expected = (1U << n) - 1U;
		if ((ack & expected) != expected)
			return -ENXIO;
	}
	return 0;
}

static int airoha_sif_read_bytes(struct airoha_sif_i2c *i2c,
				 u8 *buf, size_t len)
{
	size_t off;

	for (off = 0; off < len; off += 8) {
		size_t remaining = len - off;
		size_t n = min(remaining, (size_t)8);
		u32 cmd = (remaining > 8) ? AIROHA_SIF_SM0CTL1_READ :
					    AIROHA_SIF_SM0CTL1_READ_LAST;
		u8 page[8];
		u32 d0, d1;
		int ret;

		ret = airoha_sif_cmd(i2c, cmd, n);
		if (ret)
			return ret;
		d0 = readl(i2c->base + AIROHA_SIF_REG_SIFMD0);
		d1 = readl(i2c->base + AIROHA_SIF_REG_SIFMD1);
		memcpy(page, &d0, 4);
		memcpy(page + 4, &d1, 4);
		memcpy(buf + off, page, n);
	}
	return 0;
}

static int airoha_sif_transfer(struct airoha_sif_i2c *i2c, u8 addr7, u8 reg,
			       u8 *buf, size_t len, bool write)
{
	int ret;

	ret = airoha_sif_wait_idle(i2c);
	if (ret)
		goto err_recover;

	ret = airoha_sif_start(i2c);
	if (ret)
		goto err_recover;

	ret = airoha_sif_send_addr(i2c, addr7, false);
	if (ret)
		goto err_stop;

	ret = airoha_sif_write_bytes(i2c, &reg, 1);
	if (ret)
		goto err_stop;

	/* Repeated START switches the transfer direction without a STOP. */
	ret = airoha_sif_start(i2c);
	if (ret)
		goto err_recover;

	ret = airoha_sif_send_addr(i2c, addr7, !write);
	if (ret)
		goto err_stop;

	if (write)
		ret = airoha_sif_write_bytes(i2c, buf, len);
	else
		ret = airoha_sif_read_bytes(i2c, buf, len);
	if (ret)
		goto err_stop;

	ret = airoha_sif_stop(i2c);
	if (ret)
		goto err_recover;
	return 0;

err_stop:
	airoha_sif_stop(i2c);
	return ret;

err_recover:
	airoha_sif_reset_hw(i2c);
	return ret;
}

int airoha_sif_i2c_read(struct airoha_sif_i2c *i2c, u8 addr7, u8 reg,
			u8 *buf, size_t len)
{
	int ret;

	if (!len)
		return 0;
	mutex_lock(&i2c->lock);
	ret = airoha_sif_transfer(i2c, addr7, reg, buf, len, false);
	mutex_unlock(&i2c->lock);
	return ret;
}
EXPORT_SYMBOL_GPL(airoha_sif_i2c_read);

int airoha_sif_i2c_write(struct airoha_sif_i2c *i2c, u8 addr7, u8 reg,
			 const u8 *buf, size_t len)
{
	int ret;

	if (!len)
		return 0;
	mutex_lock(&i2c->lock);
	ret = airoha_sif_transfer(i2c, addr7, reg, (u8 *)buf, len, true);
	mutex_unlock(&i2c->lock);
	return ret;
}
EXPORT_SYMBOL_GPL(airoha_sif_i2c_write);

int airoha_sif_i2c_read_byte(struct airoha_sif_i2c *i2c, u8 addr7, u8 reg,
			     u8 *val)
{
	return airoha_sif_i2c_read(i2c, addr7, reg, val, 1);
}
EXPORT_SYMBOL_GPL(airoha_sif_i2c_read_byte);

int airoha_sif_i2c_write_byte(struct airoha_sif_i2c *i2c, u8 addr7, u8 reg,
			      u8 val)
{
	return airoha_sif_i2c_write(i2c, addr7, reg, &val, 1);
}
EXPORT_SYMBOL_GPL(airoha_sif_i2c_write_byte);

int airoha_sif_i2c_init(struct airoha_sif_i2c *i2c, void __iomem *base,
			u32 bus_freq_hz)
{
	u32 div;

	if (!base)
		return -EINVAL;
	if (!bus_freq_hz)
		bus_freq_hz = AIROHA_SIF_DEFAULT_FREQ_HZ;

	div = AIROHA_SIF_SYS_CLOCK_HZ / bus_freq_hz;
	if (div)
		div--;
	if (div > AIROHA_SIF_SM0CTL0_CLK_DIV_MAX)
		div = AIROHA_SIF_SM0CTL0_CLK_DIV_MAX;

	mutex_init(&i2c->lock);
	i2c->base = base;
	i2c->clk_div = div;
	airoha_sif_reset_hw(i2c);
	return 0;
}
EXPORT_SYMBOL_GPL(airoha_sif_i2c_init);
