// SPDX-License-Identifier: GPL-2.0-only
/*
 * EN7581 / AN7581 SCU, CHIP_SCU, and ISI-SPI Byte Transport Layer.
 */

#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/gpio/consumer.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/lockdep.h>
#include <linux/mfd/syscon.h>
#include <linux/of.h>
#include <linux/of_address.h>

#include "airoha_en7581_fxs.h"

static int airoha_bind_one_scu(struct airoha_fxs *fxs,
			       const char *phandle_prop,
			       const char *compat,
			       struct regmap **out_map,
			       void __iomem **out_base)
{
	struct device_node *np = fxs->dev->of_node;
	struct device_node *scu_np = NULL;
	struct regmap *map;

	if (np) {
		map = syscon_regmap_lookup_by_phandle(np, phandle_prop);
		if (!IS_ERR(map)) {
			*out_map = map;
			return 0;
		}
		if (PTR_ERR(map) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
	}

	map = syscon_regmap_lookup_by_compatible(compat);
	if (!IS_ERR(map)) {
		*out_map = map;
		return 0;
	}
	if (PTR_ERR(map) == -EPROBE_DEFER)
		return -EPROBE_DEFER;

	/*
	 * Fallback when the platform DT node does not list "syscon" in its
	 * compatible string (e.g., dedicated clock controller node). Map via
	 * OF phandle/compatible node using standard kernel of_iomap().
	 */
	if (np)
		scu_np = of_parse_phandle(np, phandle_prop, 0);
	if (!scu_np)
		scu_np = of_find_compatible_node(NULL, NULL, compat);
	if (!scu_np)
		return -ENODEV;

	*out_base = of_iomap(scu_np, 0);
	of_node_put(scu_np);
	if (!*out_base)
		return -ENOMEM;

	dev_info(fxs->dev, "%s mapped via OF fallback (%s)\n",
		 phandle_prop, compat);
	return 0;
}

int airoha_isi_bind_scu(struct airoha_fxs *fxs)
{
	int ret;

	ret = airoha_bind_one_scu(fxs, "airoha,scu", "airoha,en7581-scu",
				  &fxs->scu_regmap, &fxs->scu_base);
	if (ret) {
		dev_err(fxs->dev, "failed to bind SCU: %d\n", ret);
		return ret;
	}

	ret = airoha_bind_one_scu(fxs, "airoha,chip-scu",
				  "airoha,en7581-chip-scu",
				  &fxs->chip_scu_regmap, &fxs->chip_scu_base);
	if (ret) {
		dev_err(fxs->dev, "failed to bind CHIP_SCU: %d\n", ret);
		airoha_isi_unbind_scu(fxs);
		return ret;
	}

	return 0;
}

void airoha_isi_unbind_scu(struct airoha_fxs *fxs)
{
	if (fxs->chip_scu_base) {
		iounmap(fxs->chip_scu_base);
		fxs->chip_scu_base = NULL;
	}
	if (fxs->scu_base) {
		iounmap(fxs->scu_base);
		fxs->scu_base = NULL;
	}
	fxs->chip_scu_regmap = NULL;
	fxs->scu_regmap = NULL;
}

int airoha_scu_read(struct airoha_fxs *fxs, u32 offset, u32 *val)
{
	if (fxs->scu_regmap)
		return regmap_read(fxs->scu_regmap, offset, val);
	if (!fxs->scu_base)
		return -ENODEV;

	*val = readl(fxs->scu_base + offset);
	return 0;
}

int airoha_scu_update_bits(struct airoha_fxs *fxs, u32 offset, u32 mask, u32 val)
{
	unsigned long flags;
	u32 reg;

	if (fxs->scu_regmap)
		return regmap_update_bits(fxs->scu_regmap, offset, mask, val);
	if (!fxs->scu_base)
		return -ENODEV;

	spin_lock_irqsave(&fxs->scu_lock, flags);
	reg = readl(fxs->scu_base + offset);
	reg = (reg & ~mask) | (val & mask);
	writel(reg, fxs->scu_base + offset);
	spin_unlock_irqrestore(&fxs->scu_lock, flags);
	return 0;
}

int airoha_chip_scu_read(struct airoha_fxs *fxs, u32 offset, u32 *val)
{
	if (fxs->chip_scu_regmap)
		return regmap_read(fxs->chip_scu_regmap, offset, val);
	if (!fxs->chip_scu_base)
		return -ENODEV;

	*val = readl(fxs->chip_scu_base + offset);
	return 0;
}

int airoha_chip_scu_update_bits(struct airoha_fxs *fxs, u32 offset,
				u32 mask, u32 val)
{
	unsigned long flags;
	u32 reg;

	if (fxs->chip_scu_regmap)
		return regmap_update_bits(fxs->chip_scu_regmap, offset, mask, val);
	if (!fxs->chip_scu_base)
		return -ENODEV;

	spin_lock_irqsave(&fxs->scu_lock, flags);
	reg = readl(fxs->chip_scu_base + offset);
	reg = (reg & ~mask) | (val & mask);
	writel(reg, fxs->chip_scu_base + offset);
	spin_unlock_irqrestore(&fxs->scu_lock, flags);
	return 0;
}

static int airoha_scu_pulse_reset(struct airoha_fxs *fxs, u32 rst_bit)
{
	int ret;

	ret = airoha_scu_update_bits(fxs, EN7581_SCU_RST_CTRL1, rst_bit, rst_bit);
	if (ret)
		return ret;
	usleep_range(5000, 6000);

	ret = airoha_scu_update_bits(fxs, EN7581_SCU_RST_CTRL1, rst_bit, 0);
	if (ret)
		return ret;
	usleep_range(5000, 6000);

	return 0;
}

int airoha_isi_init_hw(struct airoha_fxs *fxs)
{
	u32 cfg;
	int ret;

	/* Optional external SLIC reset GPIO pulse */
	if (fxs->reset_gpio) {
		gpiod_set_value_cansleep(fxs->reset_gpio, 1);
		msleep(10);
		gpiod_set_value_cansleep(fxs->reset_gpio, 0);
		msleep(15);
	}

	/*
	 * Configure CHIP_SCU VoIP clock routing and companion pinmux while
	 * preserving pcm_spi / pcm_spi_cs1 pad mux bits (0x00030000 in 0x0218
	 * and bit 0 in 0x01d0).
	 */
	ret = airoha_chip_scu_update_bits(fxs, EN7581_CHIP_SCU_VOIP_CLKSRC,
					  EN7581_CHIP_SCU_VOIP_CLKSRC_MASK,
					  EN7581_CHIP_SCU_VOIP_CLKSRC_VAL);
	if (ret)
		return ret;

	ret = airoha_chip_scu_update_bits(fxs, EN7581_CHIP_SCU_VOIP_PINMUX,
					  EN7581_CHIP_SCU_VOIP_PINMUX_MASK,
					  EN7581_CHIP_SCU_VOIP_PINMUX_VAL);
	if (ret)
		return ret;

	/* Select ISI serial wrapper bus mode in SCU + 0x0094 */
	ret = airoha_scu_update_bits(fxs, EN7581_SCU_VOIP_BUS_MODE,
				     EN7581_SCU_VOIP_BUS_MODE_MASK,
				     EN7581_SCU_VOIP_BUS_MODE_ISI);
	if (ret)
		return ret;

	/* Pulse ISI-SPI wrapper reset (BIT(4)), then PCM1 ISI reset (BIT(0)) */
	ret = airoha_scu_pulse_reset(fxs, EN7581_SCU_RST_ISI_SPI);
	if (ret)
		return ret;

	ret = airoha_scu_pulse_reset(fxs, EN7581_SCU_RST_PCM1_ISI);
	if (ret)
		return ret;

	/* Enable ISI wrapper timing and control bits */
	cfg = readl(fxs->isi_base + EN7581_ISI_WRAPPER_CFG);
	cfg |= EN7581_ISI_WRAPPER_CFG_ENABLE;
	writel(cfg, fxs->isi_base + EN7581_ISI_WRAPPER_CFG);

	if (fxs->legacy_chan_sel)
		writel(0, fxs->isi_base + EN7581_ISI_CHAN_SEL);

	/* Allow Si32192 ISI slave & PLL to lock onto running PCLK/FSYNC */
	msleep(15);

	{
		u32 r_clk = 0, r_mux = 0, r_bus = 0;

		airoha_chip_scu_read(fxs, EN7581_CHIP_SCU_VOIP_CLKSRC, &r_clk);
		airoha_chip_scu_read(fxs, EN7581_CHIP_SCU_VOIP_PINMUX, &r_mux);
		airoha_scu_read(fxs, EN7581_SCU_VOIP_BUS_MODE, &r_bus);
		dev_info(fxs->dev,
			 "ISI-SPI ready (CLKSRC=0x%08x PINMUX=0x%08x BUS=0x%08x CFG=0x%08x)\n",
			 r_clk, r_mux, r_bus,
			 readl(fxs->isi_base + EN7581_ISI_WRAPPER_CFG));
	}

	return 0;
}

int airoha_isi_write_byte(struct airoha_fxs *fxs, u8 byte)
{
	u32 st;
	int ret;

	lockdep_assert_held(&fxs->slic_lock);

	writel(byte, fxs->isi_base + EN7581_ISI_TX_DATA);

	ret = readl_poll_timeout_atomic(fxs->isi_base + EN7581_ISI_CTRL_STAT,
					st, (st & EN7581_ISI_TX_DONE),
					EN7581_ISI_POLL_STEP_US,
					EN7581_ISI_POLL_TIMEOUT_US);
	if (ret) {
		dev_err_ratelimited(fxs->dev,
				    "ISI TX timeout (byte=0x%02x stat=0x%08x)\n",
				    byte, st);
		return -ETIMEDOUT;
	}

	writel(st | EN7581_ISI_TX_DONE, fxs->isi_base + EN7581_ISI_CTRL_STAT);
	return 0;
}

int airoha_isi_read_byte(struct airoha_fxs *fxs, u8 *out)
{
	u32 st;
	int ret;

	lockdep_assert_held(&fxs->slic_lock);

	st = readl(fxs->isi_base + EN7581_ISI_CTRL_STAT);
	writel(st | EN7581_ISI_RX_KICK, fxs->isi_base + EN7581_ISI_CTRL_STAT);

	ret = readl_poll_timeout_atomic(fxs->isi_base + EN7581_ISI_CTRL_STAT,
					st, (st & EN7581_ISI_RX_DONE),
					EN7581_ISI_POLL_STEP_US,
					EN7581_ISI_POLL_TIMEOUT_US);
	if (ret) {
		dev_err_ratelimited(fxs->dev,
				    "ISI RX timeout (stat=0x%08x)\n", st);
		return -ETIMEDOUT;
	}

	*out = (u8)(readl(fxs->isi_base + EN7581_ISI_RX_DATA) & 0xffu);
	writel(st | EN7581_ISI_RX_DONE, fxs->isi_base + EN7581_ISI_CTRL_STAT);
	return 0;
}
