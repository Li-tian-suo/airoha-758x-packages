/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Airoha SIF I2C BOSA/DDMI driver -- module-local hardware access layer.
 *
 * Register offsets below are re-derived from the read-only vendor SDK file
 * linux/drivers/i2c/busses/i2c-airoha.c (lines 16-44): the SIF controller
 * window is mapped at 0x1fbf8000 (vendor dts xg2010g.dts line 676).
 * A0h (0x50) carries the 16-byte vendor name at byte 20; A2h (0x51)
 * carries the SFF-8472 diagnostics at bytes 96..110; those byte offsets are
 * confirmed in private/xpon_phy_10g/inc/i2c.h lines 229, 248, 370, 440-452.
 */
#ifndef AIROHA_BOSA_H
#define AIROHA_BOSA_H

#include <linux/types.h>
#include <linux/mutex.h>

#include "airoha_bosa_hw.h"

struct airoha_sif_i2c {
	void __iomem *base;
	struct mutex lock;	/* serialises the whole start..stop transaction */
	u32 clk_div;
};

int airoha_sif_i2c_init(struct airoha_sif_i2c *i2c, void __iomem *base,
			u32 bus_freq_hz);
int airoha_sif_i2c_read(struct airoha_sif_i2c *i2c, u8 addr7, u8 reg,
			u8 *buf, size_t len);
int airoha_sif_i2c_write(struct airoha_sif_i2c *i2c, u8 addr7, u8 reg,
			 const u8 *buf, size_t len);
int airoha_sif_i2c_read_byte(struct airoha_sif_i2c *i2c, u8 addr7, u8 reg,
			     u8 *val);
int airoha_sif_i2c_write_byte(struct airoha_sif_i2c *i2c, u8 addr7, u8 reg,
			      u8 val);

/*
 * Provider ABI exported by kmod-airoha-bosa and consumed by the GET_BOSA
 * handler of the "airoha_xpon" Generic Netlink family in kmod-airoha-xpon.
 * The consumer resolves airoha_bosa_get_ops() through symbol_get() so the
 * two modules have no hard link-time dependency.
 */
enum airoha_bosa_vendor_id {
	AIROHA_BOSA_VENDOR_UX3363 = 0,
	AIROHA_BOSA_VENDOR_UX3320 = 1,
	AIROHA_BOSA_VENDOR_GN28L95 = 2,
	AIROHA_BOSA_VENDOR_EN7572 = 3,
	AIROHA_BOSA_VENDOR_UNKNOWN = 0xff,
};

enum airoha_bosa_chan_id {
	AIROHA_BOSA_CH_TEMP = 0,
	AIROHA_BOSA_CH_VCC,
	AIROHA_BOSA_CH_BIAS,
	AIROHA_BOSA_CH_TX_POWER,
	AIROHA_BOSA_CH_RX_POWER,
	AIROHA_BOSA_CH_MAX,
};

#endif /* AIROHA_BOSA_H */
