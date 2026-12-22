// SPDX-License-Identifier: GPL-2.0-only
/*
 * Zero-Blob ROM DSP Driver Backend for Skyworks/Silicon Labs Si32192-A-FM1
 * over the Airoha EN7581 ISI-SPI Serial Wrapper.
 *
 * Operates strictly in built-in silicon ROM DSP mode (JMPEN = 0) using the
 * documented soft-start erratum workaround (RAM 0x0604 = 0x00700000).
 */

#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/lockdep.h>
#include <linux/workqueue.h>

#include "airoha_en7581_fxs.h"

struct si3219x_ram_entry {
	u16 addr;
	u32 val;
};

/* 1. General & LCCB DC-DC Configuration Table (batType = 0x0c, VBAT ~60.0 V) */
static const struct si3219x_ram_entry si3219x_lccb_dcdc_table[] = {
	{ 0x02f4, 0x0048d15b }, { 0x02f7, 0x07feb800 }, { 0x02fc, 0x00083120 },
	{ 0x02ff, 0x03d70a20 }, { 0x0300, 0x06666635 }, { 0x0393, 0x0fff0000 },
	{ 0x0394, 0x01999a00 }, { 0x0397, 0x00f00000 }, { 0x0398, 0x00f00000 },
	{ 0x03ca, 0x00800000 }, { 0x03cd, 0x00ffffff }, { 0x03ce, 0x00a18937 },
	{ 0x03cf, 0x00e49ba5 }, { 0x03ec, 0x01018900 }, { 0x03ed, 0x0080c480 },
	{ 0x03ee, 0x00000000 }, { 0x03ef, 0x01a00000 }, { 0x0604, 0x00400000 },
	{ 0x0605, 0x00400000 }, { 0x0606, 0x00200000 }, { 0x0607, 0x00400000 },
	{ 0x0612, 0x00000000 }, { 0x0618, 0x00200000 }, { 0x0632, 0x00180000 },
	{ 0x0633, 0x00100000 }, { 0x0634, 0x012fc000 },
	/* Fixed baseline DSP constants */
	{ 0x0215, 0x071eb851 }, { 0x0623, 0x00200000 }, { 0x0201, 0x004eddb9 },
	{ 0x0202, 0x000806d6 }, { 0x0204, 0x0010038d }, { 0x0616, 0x00000000 },
	{ 0x02c5, 0x00106240 }, { 0x0205, 0x0010059f }, { 0x02c4, 0x000f0000 },
	{ 0x02ee, 0x00206280 },
	/* Computed DC-DC switching & supervision limits */
	{ 0x060b, 0x00a00000 }, { 0x060a, 0x00500000 }, { 0x0609, 0x00900000 },
	{ 0x03c7, 0x03a2e8ba }, { 0x0370, 0x0099999a }, { 0x061d, 0x00c00000 },
};

/* 2. Narrowband 8 kHz Decimator / Interpolator Filter Coefficients */
static const struct si3219x_ram_entry si3219x_nb_filter_table[] = {
	{ 0x0206, 0x03538e80 }, { 0x0207, 0x03538e80 }, { 0x0208, 0x01aa9100 },
	{ 0x0209, 0x0216d100 }, { 0x020a, 0x02505400 }, { 0x020b, 0x0216d100 },
	{ 0x020c, 0x02cb8100 }, { 0x020d, 0x1d7fa500 }, { 0x020e, 0x02cd9b00 },
	{ 0x020f, 0x01276d00 }, { 0x0210, 0x02cd9b00 }, { 0x0211, 0x02335300 },
	{ 0x0212, 0x19d5f700 },
	{ 0x0226, 0x06a71d00 }, { 0x0227, 0x06a71d00 }, { 0x0228, 0x01aa9100 },
	{ 0x0229, 0x0216d100 }, { 0x022a, 0x02505400 }, { 0x022b, 0x0216d100 },
	{ 0x022c, 0x02cb8100 }, { 0x022d, 0x1d7fa500 }, { 0x022e, 0x02cd9b00 },
	{ 0x022f, 0x01276d00 }, { 0x0230, 0x02cd9b00 }, { 0x0231, 0x02335300 },
	{ 0x0232, 0x19d5f700 },
};

/* 3. DC Feed Table (48.0 V open-circuit, 20.0 mA loop limit) */
static const struct si3219x_ram_entry si3219x_dc_feed_table[] = {
	{ 0x027a, 0x1c8a024c }, { 0x027b, 0x1f909679 }, { 0x027c, 0x0040a0e0 },
	{ 0x027e, 0x1d5b21a9 }, { 0x027f, 0x1dd87a3e }, { 0x0280, 0x05a38633 },
	{ 0x0281, 0x050d2839 }, { 0x0282, 0x03fe7f0f }, { 0x0283, 0x00b4f3c3 },
	{ 0x0284, 0x005d0fa6 }, { 0x0285, 0x002d8d96 }, { 0x0355, 0x005b0afb },
	{ 0x0354, 0x006d4060 }, { 0x02bd, 0x00008000 }, { 0x035a, 0x0048d595 },
	{ 0x035b, 0x003fbae2 }, { 0x02be, 0x00008000 }, { 0x0356, 0x000f0000 },
	{ 0x0357, 0x00080000 }, { 0x0358, 0x00140000 }, { 0x0359, 0x00140000 },
	{ 0x02ec, 0x01ba5e35 }, { 0x02f0, 0x0051eb85 }, { 0x02ef, 0x00418937 },
};

/* 4a. Ringing Preset: China 25 Hz sinusoidal (~55 Vrms, VBATR = 82.9 V) */
static const struct si3219x_ram_entry si3219x_ring_cn_25hz_table[] = {
	{ 0x02f3, 0x00040000 }, { 0x034c, 0x07e6c000 }, { 0x034d, 0x0025a3b2 },
	{ 0x034e, 0x00000000 }, { 0x034b, 0x00000000 }, { 0x027d, 0x15e5200e },
	{ 0x035c, 0x006c94d7 }, { 0x0350, 0x005bb14e }, { 0x034f, 0x0fffffff },
	{ 0x0352, 0x00008000 }, { 0x0351, 0x00008000 }, { 0x02f1, 0x0051eb82 },
	{ 0x0380, 0x00000000 }, { 0x0300, 0x054eaec9 }, { 0x0398, 0x01893740 },
	{ 0x02ed, 0x02a75764 }, { 0x01e2, 0x02a75764 }, { 0x01e3, 0x003126e8 },
	{ 0x0618, 0x00200000 },
};

/* 4b. Ringing Preset: US 20 Hz sinusoidal (~50 Vrms, VBATR = 77.5 V) */
static const struct si3219x_ram_entry si3219x_ring_us_20hz_table[] = {
	{ 0x02f3, 0x00050000 }, { 0x034c, 0x07efe000 }, { 0x034d, 0x001c0afc },
	{ 0x034e, 0x00000000 }, { 0x034b, 0x00000000 }, { 0x027d, 0x15e5200e },
	{ 0x035c, 0x006c94d7 }, { 0x0350, 0x0068a9b9 }, { 0x034f, 0x0fffffff },
	{ 0x0352, 0x00006000 }, { 0x0351, 0x00006000 }, { 0x02f1, 0x0051eb82 },
	{ 0x0380, 0x00000000 }, { 0x0300, 0x04f7da57 }, { 0x0398, 0x01893740 },
	{ 0x02ed, 0x027bed2b }, { 0x01e2, 0x027bed2b }, { 0x01e3, 0x003126e8 },
	{ 0x0618, 0x00200000 },
};

/* 5a. AC Impedance Profile: 600-ohm flat resistive (ZSYNTH_SCALE = 0x59) */
static const struct si3219x_ram_entry si3219x_ac_600r_table[] = {
	{ 0x021c, 0x07167066 }, { 0x021d, 0x000cb63d }, { 0x021e, 0x00007656 },
	{ 0x021f, 0x1ffdacd7 }, { 0x0220, 0x088e0c58 }, { 0x0221, 0x0121f3f5 },
	{ 0x038a, 0x0121f3f5 }, { 0x0222, 0x07ef4fa0 }, { 0x0223, 0x0013f560 },
	{ 0x0224, 0x1ffde108 }, { 0x0225, 0x1ffcb440 }, { 0x0233, 0x0027cb00 },
	{ 0x0234, 0x1f8a8880 }, { 0x0235, 0x02801180 }, { 0x0236, 0x1f625c80 },
	{ 0x0237, 0x0314fb00 }, { 0x0238, 0x1e6b8e80 }, { 0x0239, 0x00c5ff00 },
	{ 0x023a, 0x1fc96f00 }, { 0x023b, 0x1ffd1200 }, { 0x023c, 0x00023c00 },
	{ 0x023d, 0x0ed29d00 }, { 0x023e, 0x192a9400 }, { 0x028d, 0x00810e00 },
	{ 0x028e, 0x1efebe80 }, { 0x028f, 0x00803500 }, { 0x0290, 0x0ff66d00 },
	{ 0x0291, 0x18099080 }, { 0x0292, 0x07abe580 }, { 0x0293, 0x18541b00 },
	{ 0x0294, 0x0757cb00 },
};

/* 5b. AC Impedance Profile: China PSTN 200 + 680 || 100nF (ZSYNTH_SCALE = 0x8e) */
static const struct si3219x_ram_entry si3219x_ac_cn_table[] = {
	{ 0x021c, 0x066d1b29 }, { 0x021d, 0x1fcc8de8 }, { 0x021e, 0x0001eabf },
	{ 0x021f, 0x1ffd39fc }, { 0x0220, 0x07fffd28 }, { 0x0221, 0x00ef3a54 },
	{ 0x038a, 0x00ef3a54 }, { 0x0222, 0x09c28518 }, { 0x0223, 0x1d1fdae0 },
	{ 0x0224, 0x0071a1d8 }, { 0x0225, 0x1fdf77e0 }, { 0x0233, 0x1ff15a00 },
	{ 0x0234, 0x005c0600 }, { 0x0235, 0x00828200 }, { 0x0236, 0x01b11d00 },
	{ 0x0237, 0x027bb800 }, { 0x0238, 0x1ee9f200 }, { 0x0239, 0x028bab80 },
	{ 0x023a, 0x1e57be80 }, { 0x023b, 0x01007580 }, { 0x023c, 0x1ef8b780 },
	{ 0x023d, 0x0556ee80 }, { 0x023e, 0x028dfb80 }, { 0x028d, 0x014f2c00 },
	{ 0x028e, 0x1c7a1180 }, { 0x028f, 0x02369a00 }, { 0x0290, 0x0a138100 },
	{ 0x0291, 0x1dea2280 }, { 0x0292, 0x07bb2500 }, { 0x0293, 0x1844db80 },
	{ 0x0294, 0x07764980 },
};

/* =========================================================================
 * Low-Level Direct Register & 29-bit Indirect RAM Accessors
 * ========================================================================= */

int si3219x_write_reg(struct airoha_fxs *fxs, u8 reg, u8 val)
{
	int ret;

	lockdep_assert_held(&fxs->slic_lock);

	if (fxs->legacy_chan_sel)
		writel(0, fxs->isi_base + EN7581_ISI_CHAN_SEL);

	ret = airoha_isi_write_byte(fxs, si3219x_spi_ctrl_byte(0, false, false));
	if (ret)
		return ret;
	ret = airoha_isi_write_byte(fxs, reg & SI3219X_REG_ADDR_MASK);
	if (ret)
		return ret;
	return airoha_isi_write_byte(fxs, val);
}

int si3219x_read_reg(struct airoha_fxs *fxs, u8 reg, u8 *val)
{
	int ret;

	lockdep_assert_held(&fxs->slic_lock);

	if (fxs->legacy_chan_sel)
		writel(0, fxs->isi_base + EN7581_ISI_CHAN_SEL);

	ret = airoha_isi_write_byte(fxs, si3219x_spi_ctrl_byte(0, true, false));
	if (ret)
		return ret;
	ret = airoha_isi_write_byte(fxs, reg & SI3219X_REG_ADDR_MASK);
	if (ret)
		return ret;
	return airoha_isi_read_byte(fxs, val);
}

static int si3219x_wait_ram_idle(struct airoha_fxs *fxs)
{
	int i, ret;
	u8 st = 0;

	/* Bounded poll: 10 us steps up to 20 ms */
	for (i = 0; i < 2000; i++) {
		ret = si3219x_read_reg(fxs, SI3219X_REG_RAMSTAT, &st);
		if (ret)
			return ret;
		if (!(st & SI3219X_RAMSTAT_BUSY))
			return 0;
		usleep_range(10, 20);
	}

	dev_err_ratelimited(fxs->dev, "Si32192 RAMSTAT busy timeout (0x%02x)\n", st);
	return -ETIMEDOUT;
}

int si3219x_write_ram(struct airoha_fxs *fxs, u16 addr, u32 val)
{
	u8 bytes[4];
	int ret;

	lockdep_assert_held(&fxs->slic_lock);

	ret = si3219x_wait_ram_idle(fxs);
	if (ret)
		return ret;

	si3219x_ram_pack_bytes(val, bytes);

	ret = si3219x_write_reg(fxs, SI3219X_REG_RAM_ADDR_HI,
				si3219x_ram_addr_hi(addr));
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RAM_DATA_B0, bytes[0]);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RAM_DATA_B1, bytes[1]);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RAM_DATA_B2, bytes[2]);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RAM_DATA_B3, bytes[3]);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RAM_ADDR_LO,
				si3219x_ram_addr_lo(addr));
	if (ret)
		return ret;

	return si3219x_wait_ram_idle(fxs);
}

int si3219x_read_ram(struct airoha_fxs *fxs, u16 addr, u32 *val)
{
	u8 bytes[4];
	int ret;

	lockdep_assert_held(&fxs->slic_lock);

	ret = si3219x_wait_ram_idle(fxs);
	if (ret)
		return ret;

	ret = si3219x_write_reg(fxs, SI3219X_REG_RAM_ADDR_HI,
				si3219x_ram_addr_hi(addr));
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RAM_ADDR_LO,
				si3219x_ram_addr_lo(addr));
	if (ret)
		return ret;

	ret = si3219x_wait_ram_idle(fxs);
	if (ret)
		return ret;

	ret = si3219x_read_reg(fxs, SI3219X_REG_RAM_DATA_B0, &bytes[0]);
	if (ret)
		return ret;
	ret = si3219x_read_reg(fxs, SI3219X_REG_RAM_DATA_B1, &bytes[1]);
	if (ret)
		return ret;
	ret = si3219x_read_reg(fxs, SI3219X_REG_RAM_DATA_B2, &bytes[2]);
	if (ret)
		return ret;
	ret = si3219x_read_reg(fxs, SI3219X_REG_RAM_DATA_B3, &bytes[3]);
	if (ret)
		return ret;

	*val = si3219x_ram_unpack_bytes(bytes);
	return 0;
}

static int si3219x_write_ram_table(struct airoha_fxs *fxs,
				   const struct si3219x_ram_entry *tbl,
				   size_t count)
{
	size_t i;
	int ret;

	for (i = 0; i < count; i++) {
		ret = si3219x_write_ram(fxs, tbl[i].addr, tbl[i].val);
		if (ret)
			return ret;
	}
	return 0;
}

/* =========================================================================
 * Calibration, Linefeed, Gain & Configuration Helpers
 * ========================================================================= */

static int si3219x_wait_cal(struct airoha_fxs *fxs, unsigned int step_ms,
			    unsigned int max_iters, const char *label)
{
	unsigned int i;
	u8 calr3 = 0;
	int ret;

	for (i = 0; i < max_iters; i++) {
		ret = si3219x_read_reg(fxs, SI3219X_REG_CALR3, &calr3);
		if (ret)
			return ret;
		if (!(calr3 & SI3219X_CALR3_START))
			return 0;
		if (step_ms >= 5)
			msleep(step_ms);
		else
			usleep_range(step_ms * 1000u, step_ms * 1000u + 200u);
	}

	dev_warn(fxs->dev, "Si32192 %s calibration timeout (CALR3=0x%02x)\n",
		 label, calr3);
	return -ETIMEDOUT;
}

static int si3219x_set_linefeed_raw(struct airoha_fxs *fxs, u8 lf)
{
	u8 auto_reg = 0;
	u8 cur_lf = 0;
	int i, ret;

	ret = si3219x_read_reg(fxs, SI3219X_REG_LINEFEED, &cur_lf);
	if (ret)
		return ret;

	if (lf == SI3219X_LF_RINGING) {
		/* Ensure hardware auto ring-trip assist (AUTO BIT(2)) is active */
		ret = si3219x_read_reg(fxs, SI3219X_REG_AUTO, &auto_reg);
		if (ret)
			return ret;
		if (!(auto_reg & SI3219X_AUTO_RING_TRIP_BIT)) {
			ret = si3219x_write_reg(fxs, SI3219X_REG_AUTO,
						auto_reg | SI3219X_AUTO_RING_TRIP_BIT);
			if (ret)
				return ret;
		}
		return si3219x_write_reg(fxs, SI3219X_REG_LINEFEED, lf);
	}

	/* Clear AUTO BIT(2) around non-ringing LINEFEED transitions */
	ret = si3219x_read_reg(fxs, SI3219X_REG_AUTO, &auto_reg);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_AUTO,
				auto_reg & ~SI3219X_AUTO_RING_TRIP_BIT);
	if (ret)
		return ret;

	ret = si3219x_write_reg(fxs, SI3219X_REG_LINEFEED, lf);
	if (ret)
		goto restore_auto;

	/* Wait briefly if exiting ringing across zero-crossing (actual == 0x40) */
	if ((cur_lf & SI3219X_LINEFEED_STATE_MASK) == SI3219X_LF_RINGING) {
		for (i = 0; i < 12; i++) {
			u8 rd = 0;

			msleep(5);
			if (si3219x_read_reg(fxs, SI3219X_REG_LINEFEED, &rd))
				break;
			if ((rd & SI3219X_LINEFEED_ACTUAL_MASK) !=
			    SI3219X_LINEFEED_RING_EXIT_BUSY)
				break;
		}
	} else {
		usleep_range(1000, 2000);
	}

restore_auto:
	si3219x_write_reg(fxs, SI3219X_REG_AUTO, auto_reg);
	return ret;
}

static u8 si3219x_state_to_lf(u32 state)
{
	switch (state) {
	case FXS_STATE_DISCONNECT:
		return SI3219X_LF_OPEN;
	case FXS_STATE_STANDBY:
		return SI3219X_LF_FWD_OHT;
	case FXS_STATE_ACTIVE:
		return SI3219X_LF_FWD_ACTIVE;
	case FXS_STATE_POLREV:
		return SI3219X_LF_REV_ACTIVE;
	case FXS_STATE_RING:
		return SI3219X_LF_RINGING;
	default:
		return SI3219X_LF_FWD_OHT;
	}
}

static int si3219x_apply_gains_locked(struct airoha_fxs *fxs)
{
	u32 nom_rx, nom_tx, final_rx, final_tx;
	int ret;

	switch (fxs->ac_profile) {
	case FXS_AC_PROFILE_CN:
		nom_rx = SI3219X_RXACGAIN_CN;
		nom_tx = SI3219X_TXACGAIN_CN;
		break;
	case FXS_AC_PROFILE_RAW:
		nom_rx = SI3219X_RXACGAIN_RAW;
		nom_tx = SI3219X_TXACGAIN_RAW;
		break;
	case FXS_AC_PROFILE_600R:
	default:
		nom_rx = SI3219X_RXACGAIN_600R;
		nom_tx = SI3219X_TXACGAIN_600R;
		break;
	}

	if (fxs->rx_acgain_override)
		nom_rx = fxs->rx_acgain_override;
	if (fxs->tx_acgain_override)
		nom_tx = fxs->tx_acgain_override;

	final_rx = si3219x_scale_gain_db(nom_rx, fxs->rx_gain_db);
	final_tx = si3219x_scale_gain_db(nom_tx, fxs->tx_gain_db);

	ret = si3219x_write_ram(fxs, SI3219X_RAM_RXACGAIN, final_rx);
	if (ret)
		return ret;
	ret = si3219x_write_ram(fxs, SI3219X_RAM_TXACGAIN, final_tx);
	if (ret)
		return ret;
	return si3219x_write_ram(fxs, SI3219X_RAM_TXACGAIN_SAVE, final_tx);
}

static int si3219x_unlock_usermode(struct airoha_fxs *fxs)
{
	static const u8 unlock_seq[4] = { 0x02, 0x08, 0x0e, 0x00 };
	u8 val = 0;
	int i, ret;

	ret = si3219x_read_reg(fxs, SI3219X_REG_USERMODE, &val);
	if (ret)
		return ret;
	if (val & SI3219X_USERMODE_UNLOCKED)
		return 0;

	for (i = 0; i < 4; i++) {
		ret = si3219x_write_reg(fxs, SI3219X_REG_USERMODE, unlock_seq[i]);
		if (ret)
			return ret;
	}

	ret = si3219x_read_reg(fxs, SI3219X_REG_USERMODE, &val);
	if (ret)
		return ret;
	if (!(val & SI3219X_USERMODE_UNLOCKED)) {
		dev_err(fxs->dev, "failed to unlock Si32192 User Mode (0x%02x)\n", val);
		return -EIO;
	}
	return 0;
}

static int si3219x_probe_bus(struct airoha_fxs *fxs)
{
	int attempt, ret;
	u8 id = 0, rd = 0, mstr = 0;
	u32 scratch = 0;

	for (attempt = 0; attempt < 15; attempt++) {
		ret = si3219x_read_reg(fxs, SI3219X_REG_ID, &id);
		if (ret || !si3219x_id_valid(id))
			goto retry;

		/* Bus write/readback test on PCMTXHI (0x0d) */
		ret = si3219x_write_reg(fxs, SI3219X_REG_PCMTXHI, 0x13u);
		if (ret)
			goto retry;
		msleep(5);
		ret = si3219x_read_reg(fxs, SI3219X_REG_PCMTXHI, &rd);
		si3219x_write_reg(fxs, SI3219X_REG_PCMTXHI, 0x00u);
		if (ret || rd != 0x13u)
			goto retry;

		/* Master PCLK/FSYNC/PLL lock verification */
		ret = si3219x_write_reg(fxs, SI3219X_REG_MSTRSTAT, 0xffu);
		if (ret)
			goto retry;
		ret = si3219x_read_reg(fxs, SI3219X_REG_MSTRSTAT, &mstr);
		if (ret || (mstr & SI3219X_MSTRSTAT_LOCK_MASK) != SI3219X_MSTRSTAT_LOCK_MASK)
			goto retry;

		/* 29-bit indirect RAM scratch verification */
		ret = si3219x_write_ram(fxs, SI3219X_RAM_SCRATCH_TEST,
					SI3219X_RAM_SCRATCH_PATTERN);
		if (ret)
			goto retry;
		ret = si3219x_read_ram(fxs, SI3219X_RAM_SCRATCH_TEST, &scratch);
		if (ret || scratch != SI3219X_RAM_SCRATCH_PATTERN)
			goto retry;

		fxs->chip_id = id;
		fxs->chip_part = si3219x_id_part(id);
		fxs->chip_rev = si3219x_id_rev(id);

		dev_info(fxs->dev,
			 "detected %s (ID=0x%02x part=%u rev=%u MSTRSTAT=0x%02x) on ISI\n",
			 si3219x_part_name(fxs->chip_part),
			 fxs->chip_id, fxs->chip_part, fxs->chip_rev, mstr);
		return 0;

retry:
		msleep(20);
	}

	dev_err(fxs->dev,
		"Si32192 ISI probe failed after 15 attempts (last ID=0x%02x PCMTXHI=0x%02x MSTRSTAT=0x%02x SCRATCH=0x%08x)\n",
		id, rd, mstr, scratch);
	return -ENODEV;
}

static int si3219x_power_up_dcdc(struct airoha_fxs *fxs)
{
	u8 saved_enhance = 0;
	u32 raw_exp = 0, raw_vbat = 0, dcdc_st = 0, hvic_flt = 0;
	s32 vbat_exp, vbat;
	int i, ret;

	/* Ensure line is OPEN before converter ramp */
	ret = si3219x_set_linefeed_raw(fxs, SI3219X_LF_FWD_OHT);
	if (ret)
		return ret;
	ret = si3219x_set_linefeed_raw(fxs, SI3219X_LF_OPEN);
	if (ret)
		return ret;

	ret = si3219x_read_reg(fxs, SI3219X_REG_ENHANCE, &saved_enhance);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_ENHANCE,
				saved_enhance & SI3219X_ENHANCE_CAL_MASK);
	if (ret)
		return ret;

	/*
	 * Zero-blob ROM DSP erratum workaround (JMPEN = 0):
	 * Program RAM 0x0604 = 0x00700000 after Cal Pass 1 and prior to DC-DC
	 * soft-start to prevent ROM soft-start controller collapse.
	 */
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_SOFTSTART_CFG,
				SI3219X_DCDC_ERRATUM_0604_VAL);
	if (ret)
		goto err_restore_enhance;

	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CTRL, SI3219X_DCDC_CTRL_INIT);
	if (ret)
		goto err_restore_enhance;
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CFG663, 0x00000000u);
	if (ret)
		goto err_restore_enhance;
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_POL, 0x00000000u);
	if (ret)
		goto err_restore_enhance;
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CFG613, 0x00100000u);
	if (ret)
		goto err_restore_enhance;
	msleep(20);

	/* Initiate DC-DC soft-start */
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CTRL, SI3219X_DCDC_CTRL_SOFTSTART);
	if (ret)
		goto err_restore_enhance;
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_SS_585, 0x00200000u);
	if (ret)
		goto err_restore_enhance;
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_SS_596, 0x00200000u);
	if (ret)
		goto err_restore_enhance;
	msleep(50);

	/* Short-circuit safety check */
	ret = si3219x_read_ram(fxs, SI3219X_RAM_VBATH_EXPECT, &raw_exp);
	if (ret)
		goto err_short_off;
	ret = si3219x_read_ram(fxs, SI3219X_RAM_MADC_VBAT, &raw_vbat);
	if (ret)
		goto err_short_off;

	vbat_exp = si3219x_ram_sext29(raw_exp);
	vbat = si3219x_ram_sext29(raw_vbat);
	if (vbat < vbat_exp / 2) {
		si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CTRL,
				  SI3219X_DCDC_CTRL_SHORT_OFF);
		si3219x_read_ram(fxs, SI3219X_RAM_DCDC_STATUS, &dcdc_st);
		si3219x_read_ram(fxs, SI3219X_RAM_HVIC_FAULT, &hvic_flt);
		dev_err(fxs->dev,
			"DC-DC short-circuit protection triggered (VBAT=%d mV exp=%d mV DCDC_STATUS=0x%08x HVIC=0x%08x)\n",
			si3219x_vbat_raw_to_mv(raw_vbat),
			si3219x_vbat_raw_to_mv(raw_exp),
			dcdc_st, hvic_flt);
		ret = -EIO;
		goto err_restore_enhance;
	}

	/* Enter closed-loop regulation */
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_STATUS, 0x00000000u);
	if (ret)
		goto err_graceful_off;
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CTRL, SI3219X_DCDC_CTRL_RUN);
	if (ret)
		goto err_graceful_off;
	ret = si3219x_write_reg(fxs, SI3219X_REG_ENHANCE, saved_enhance);
	if (ret)
		goto err_graceful_off;
	msleep(50);

	/* Poll VBAT ramp within 5 V of VBATH_EXPECT (201 x 10 ms) */
	for (i = 0; i < 201; i++) {
		ret = si3219x_read_ram(fxs, SI3219X_RAM_MADC_VBAT, &raw_vbat);
		if (ret)
			goto err_graceful_off;
		vbat = si3219x_ram_sext29(raw_vbat);
		if (vbat >= vbat_exp - SI3219X_VBAT_5V_COUNTS) {
			fxs->last_vbat_mv = si3219x_vbat_raw_to_mv(raw_vbat);
			fxs->dcdc_powered = true;
			dev_info(fxs->dev,
				 "Si32192 DC-DC regulation ready (VBAT=%d mV, target=%d mV)\n",
				 fxs->last_vbat_mv,
				 si3219x_vbat_raw_to_mv(raw_exp));
			return 0;
		}
		msleep(10);
	}

	dev_err(fxs->dev,
		"Si32192 DC-DC ramp timeout (VBAT=%d mV, target=%d mV)\n",
		si3219x_vbat_raw_to_mv(raw_vbat),
		si3219x_vbat_raw_to_mv(raw_exp));
	ret = -ETIMEDOUT;

err_graceful_off:
	si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CTRL, SI3219X_DCDC_CTRL_GRACEFUL_OFF);
	return ret;

err_short_off:
	si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CTRL, SI3219X_DCDC_CTRL_SHORT_OFF);
err_restore_enhance:
	si3219x_write_reg(fxs, SI3219X_REG_ENHANCE, saved_enhance);
	return ret;
}

static int si3219x_setup_pcm_locked(struct airoha_fxs *fxs)
{
	u8 rxhi = 0, digcon = 0, enh = 0;
	int ret;

	/* XG2010G defaults: tx_slot_bit = 0 (capture), rx_slot_bit = 1 (playback) */
	ret = si3219x_write_reg(fxs, SI3219X_REG_PCMTXLO, fxs->tx_slot_bit & 0xffu);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_PCMTXHI,
				(fxs->tx_slot_bit >> 8) & SI3219X_PCMTXHI_HI_MASK);
	if (ret)
		return ret;

	ret = si3219x_write_reg(fxs, SI3219X_REG_PCMRXLO, fxs->rx_slot_bit & 0xffu);
	if (ret)
		return ret;
	ret = si3219x_read_reg(fxs, SI3219X_REG_PCMRXHI, &rxhi);
	if (ret)
		return ret;
	rxhi = (rxhi & ~SI3219X_PCMRXHI_HI_MASK) |
	       ((fxs->rx_slot_bit >> 8) & SI3219X_PCMRXHI_HI_MASK);
	ret = si3219x_write_reg(fxs, SI3219X_REG_PCMRXHI, rxhi);
	if (ret)
		return ret;

	/* Narrowband 8 kHz decimator / interpolator coefficients */
	ret = si3219x_write_ram_table(fxs, si3219x_nb_filter_table,
				      ARRAY_SIZE(si3219x_nb_filter_table));
	if (ret)
		return ret;

	ret = si3219x_read_reg(fxs, SI3219X_REG_DIGCON, &digcon);
	if (ret)
		return ret;
	digcon &= ~SI3219X_DIGCON_WB_MASK;
	if (fxs->highpass)
		digcon &= ~SI3219X_DIGCON_HPF_BYPASS;
	else
		digcon |= SI3219X_DIGCON_HPF_BYPASS;
	ret = si3219x_write_reg(fxs, SI3219X_REG_DIGCON, digcon);
	if (ret)
		return ret;

	ret = si3219x_read_reg(fxs, SI3219X_REG_ENHANCE, &enh);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_ENHANCE, enh & ~BIT(0));
	if (ret)
		return ret;

	ret = si3219x_write_reg(fxs, SI3219X_REG_PCMMODE, SI3219X_PCMMODE_INIT);
	if (ret)
		return ret;
	/* Ensure tx_edge (BIT(4)) stays cleared on rising PCLK edge */
	ret = si3219x_write_reg(fxs, SI3219X_REG_PCMTXHI,
				(fxs->tx_slot_bit >> 8) & SI3219X_PCMTXHI_HI_MASK);
	if (ret)
		return ret;

	return si3219x_write_reg(fxs, SI3219X_REG_PCMMODE, SI3219X_PCMMODE_ENABLED);
}

static int si3219x_apply_ring_preset_locked(struct airoha_fxs *fxs, u32 preset)
{
	const struct si3219x_ram_entry *tbl;
	size_t count;
	int ret;

	if (preset == FXS_RING_PRESET_US_20HZ) {
		tbl = si3219x_ring_us_20hz_table;
		count = ARRAY_SIZE(si3219x_ring_us_20hz_table);
	} else {
		preset = FXS_RING_PRESET_CN_25HZ;
		tbl = si3219x_ring_cn_25hz_table;
		count = ARRAY_SIZE(si3219x_ring_cn_25hz_table);
	}

	ret = si3219x_write_ram_table(fxs, tbl, count);
	if (ret)
		return ret;

	ret = si3219x_write_reg(fxs, SI3219X_REG_RINGTALO, 0x80u);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RINGTAHI, 0x3eu);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RINGTILO, 0x00u);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RINGTIHI, 0x7du);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_RINGCON, SI3219X_RINGCON_SW_CADENCE);
	if (ret)
		return ret;
	ret = si3219x_write_reg(fxs, SI3219X_REG_USERSTAT, 0x00u);
	if (ret)
		return ret;

	fxs->ring_preset = preset;
	return 0;
}

static int si3219x_setup_dc_feed_locked(struct airoha_fxs *fxs)
{
	u8 saved_lf = 0;
	int ret;

	ret = si3219x_read_reg(fxs, SI3219X_REG_LINEFEED, &saved_lf);
	if (ret)
		return ret;

	ret = si3219x_set_linefeed_raw(fxs, SI3219X_LF_OPEN);
	if (ret)
		return ret;

	ret = si3219x_write_ram_table(fxs, si3219x_dc_feed_table,
				      ARRAY_SIZE(si3219x_dc_feed_table));
	si3219x_set_linefeed_raw(fxs, saved_lf & SI3219X_LINEFEED_STATE_MASK);
	return ret;
}

static int si3219x_apply_ac_profile_locked(struct airoha_fxs *fxs, u32 profile)
{
	u8 saved_lf = 0;
	int ret;

	if (profile >= FXS_AC_PROFILE_MAX)
		return -EINVAL;

	ret = si3219x_read_reg(fxs, SI3219X_REG_LINEFEED, &saved_lf);
	if (ret)
		return ret;

	ret = si3219x_set_linefeed_raw(fxs, SI3219X_LF_OPEN);
	if (ret)
		return ret;

	if (profile == FXS_AC_PROFILE_600R) {
		ret = si3219x_write_ram_table(fxs, si3219x_ac_600r_table,
					      ARRAY_SIZE(si3219x_ac_600r_table));
		if (ret)
			goto out_restore;
		ret = si3219x_write_reg(fxs, SI3219X_REG_ZSYNTH_SCALE,
					SI3219X_ZSYNTH_SCALE_600R);
		if (ret)
			goto out_restore;
	} else if (profile == FXS_AC_PROFILE_CN) {
		ret = si3219x_write_ram_table(fxs, si3219x_ac_cn_table,
					      ARRAY_SIZE(si3219x_ac_cn_table));
		if (ret)
			goto out_restore;
		ret = si3219x_write_reg(fxs, SI3219X_REG_ZSYNTH_SCALE,
					SI3219X_ZSYNTH_SCALE_CN);
		if (ret)
			goto out_restore;
	} else {
		ret = si3219x_write_reg(fxs, SI3219X_REG_ZSYNTH_SCALE,
					SI3219X_ZSYNTH_SCALE_RAW);
		if (ret)
			goto out_restore;
	}

	/* Run ZCAL for synthesized impedance profiles (600R / CN) */
	if (profile != FXS_AC_PROFILE_RAW) {
		ret = si3219x_write_reg(fxs, SI3219X_REG_CALR0, 0x00u);
		if (ret)
			goto out_restore;
		ret = si3219x_write_reg(fxs, SI3219X_REG_CALR1, 0x40u);
		if (ret)
			goto out_restore;
		ret = si3219x_write_reg(fxs, SI3219X_REG_CALR2, 0x00u);
		if (ret)
			goto out_restore;
		ret = si3219x_write_reg(fxs, SI3219X_REG_CALR3, SI3219X_CALR3_START);
		if (ret)
			goto out_restore;
		ret = si3219x_wait_cal(fxs, 1, 500, "ZCAL");
		if (ret)
			goto out_restore;
	}

	fxs->ac_profile = profile;
	ret = si3219x_apply_gains_locked(fxs);

out_restore:
	si3219x_set_linefeed_raw(fxs, saved_lf & SI3219X_LINEFEED_STATE_MASK);
	return ret;
}

/* =========================================================================
 * Complete Zero-Blob Bring-Up & Safe HV DC-DC Power-Down
 * ========================================================================= */

int si3219x_probe_and_init(struct airoha_fxs *fxs)
{
	u8 clkcon = 0, saved_lf = 0, saved_enh = 0, dummy = 0;
	u32 ram627 = 0;
	int ret;

	mutex_lock(&fxs->slic_lock);

	/* Step 1: Probe chip ID, register R/W, PLL lock, and indirect RAM */
	ret = si3219x_probe_bus(fxs);
	if (ret)
		goto out_unlock;

	/* Step 2: Unlock User Mode (0x7e) and force ROM DSP (JMPEN = 0) */
	ret = si3219x_unlock_usermode(fxs);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_reg(fxs, SI3219X_REG_JMPEN, SI3219X_JMPEN_ROM_DSP);
	if (ret)
		goto out_unlock;

	/* Step 3: General & LCCB DC-DC init */
	ret = si3219x_write_reg(fxs, SI3219X_REG_ENHANCE, 0x00u);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_reg(fxs, SI3219X_REG_AUTO, SI3219X_AUTO_INIT);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_ram_table(fxs, si3219x_lccb_dcdc_table,
				      ARRAY_SIZE(si3219x_lccb_dcdc_table));
	if (ret)
		goto out_unlock;

	ret = si3219x_read_reg(fxs, SI3219X_REG_CLKCON, &clkcon);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_reg(fxs, SI3219X_REG_CLKCON, (clkcon & 0xf9u) | 0x60u);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_reg(fxs, SI3219X_REG_EXT98, 0x80u);
	if (ret)
		goto out_unlock;

	ret = si3219x_read_ram(fxs, SI3219X_RAM_DCDC_CFG627, &ram627);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CFG627, ram627 & 0x07ffffffu);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_ram(fxs, SI3219X_RAM_IRNG_LIM, SI3219X_IRNG_LIM_DEFAULT);
	if (ret)
		goto out_unlock;

	/* Step 4: Calibration Pass 1 (MADC pre-DC-DC) */
	ret = si3219x_write_reg(fxs, SI3219X_REG_CALR0, 0x00u);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_reg(fxs, SI3219X_REG_CALR1, 0x00u);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_reg(fxs, SI3219X_REG_CALR2, 0x01u);
	if (ret)
		goto out_unlock;
	ret = si3219x_write_reg(fxs, SI3219X_REG_CALR3, SI3219X_CALR3_START);
	if (ret)
		goto out_unlock;
	ret = si3219x_wait_cal(fxs, 10, 100, "Pass1-MADC");
	if (ret)
		goto out_unlock;

	/* Step 5: Safe DC-DC Converter Power-Up with ROM Erratum Fix */
	ret = si3219x_power_up_dcdc(fxs);
	if (ret)
		goto out_unlock;

	/* Step 6: Calibration Pass 2 (analog offset/gain post-DC-DC) */
	ret = si3219x_write_reg(fxs, SI3219X_REG_CALR0, 0x00u);
	if (ret)
		goto err_power_down;
	ret = si3219x_write_reg(fxs, SI3219X_REG_CALR1, 0xc0u);
	if (ret)
		goto err_power_down;
	ret = si3219x_write_reg(fxs, SI3219X_REG_CALR2, 0x18u);
	if (ret)
		goto err_power_down;
	ret = si3219x_write_reg(fxs, SI3219X_REG_CALR3, SI3219X_CALR3_START);
	if (ret)
		goto err_power_down;
	ret = si3219x_wait_cal(fxs, 10, 300, "Pass2-Analog");
	if (ret)
		goto err_power_down;

	/* Step 7: Post-Cal Enable & Longitudinal Balance Calibration (Pass 3) */
	ret = si3219x_write_reg(fxs, SI3219X_REG_ENHANCE, SI3219X_ENHANCE_NORMAL);
	if (ret)
		goto err_power_down;
	ret = si3219x_write_reg(fxs, SI3219X_REG_AUTO, SI3219X_AUTO_NORMAL);
	if (ret)
		goto err_power_down;
	ret = si3219x_write_reg(fxs, SI3219X_REG_DIAG1, SI3219X_DIAG1_POST_CAL);
	if (ret)
		goto err_power_down;

	if (!fxs->skip_lbcal) {
		ret = si3219x_read_reg(fxs, SI3219X_REG_LINEFEED, &saved_lf);
		if (ret)
			goto err_power_down;
		ret = si3219x_read_reg(fxs, SI3219X_REG_ENHANCE, &saved_enh);
		if (ret)
			goto err_power_down;

		ret = si3219x_write_reg(fxs, SI3219X_REG_ENHANCE,
					saved_enh & SI3219X_ENHANCE_CAL_MASK);
		if (ret)
			goto err_power_down;
		ret = si3219x_set_linefeed_raw(fxs, SI3219X_LF_FWD_ACTIVE);
		if (ret)
			goto err_power_down;
		ret = si3219x_write_reg(fxs, SI3219X_REG_CALR0, 0x0fu);
		if (ret)
			goto err_power_down;
		ret = si3219x_write_reg(fxs, SI3219X_REG_CALR3, SI3219X_CALR3_START);
		if (ret)
			goto err_power_down;

		/* Warn and continue on LBCal timeout per spec */
		(void)si3219x_wait_cal(fxs, 10, 2410, "Pass3-LBCal");

		si3219x_set_linefeed_raw(fxs, saved_lf & SI3219X_LINEFEED_STATE_MASK);
		si3219x_write_reg(fxs, SI3219X_REG_ENHANCE, saved_enh);
	}

	/* Step 8: PCM, Ringing, DC Feed, AC Impedance & Supervision Setup */
	ret = si3219x_setup_pcm_locked(fxs);
	if (ret)
		goto err_power_down;

	ret = si3219x_apply_ring_preset_locked(fxs, fxs->ring_preset);
	if (ret)
		goto err_power_down;

	ret = si3219x_setup_dc_feed_locked(fxs);
	if (ret)
		goto err_power_down;

	ret = si3219x_apply_ac_profile_locked(fxs, fxs->ac_profile);
	if (ret)
		goto err_power_down;

	ret = si3219x_write_ram(fxs, SI3219X_RAM_SUPERVISION_TH,
				SI3219X_SUPERVISION_POST_INIT);
	if (ret)
		goto err_power_down;

	/* Configure IRQ enables (hook + ring-trip only; NO hardware DTMF) */
	ret = si3219x_write_reg(fxs, SI3219X_REG_IRQEN1, SI3219X_IRQEN1_INIT);
	if (ret)
		goto err_power_down;
	ret = si3219x_write_reg(fxs, SI3219X_REG_IRQEN2, SI3219X_IRQEN2_HOOK_RTIP);
	if (ret)
		goto err_power_down;
	ret = si3219x_write_reg(fxs, SI3219X_REG_IRQEN3, SI3219X_IRQEN3_INIT);
	if (ret)
		goto err_power_down;
	ret = si3219x_write_reg(fxs, SI3219X_REG_IRQEN4, SI3219X_IRQEN4_INIT);
	if (ret)
		goto err_power_down;

	/* Clear pending IRQ latches */
	si3219x_read_reg(fxs, SI3219X_REG_IRQ1, &dummy);
	si3219x_read_reg(fxs, SI3219X_REG_IRQ2, &dummy);
	si3219x_read_reg(fxs, SI3219X_REG_IRQ3, &dummy);
	si3219x_read_reg(fxs, SI3219X_REG_IRQ4, &dummy);

	/* Put line into initial STANDBY (FWD_OHT = 0x02) */
	ret = si3219x_set_linefeed_raw(fxs, SI3219X_LF_FWD_OHT);
	if (ret)
		goto err_power_down;
	fxs->state = FXS_STATE_STANDBY;
	fxs->ring_mode = FXS_RING_OFF;

	mutex_unlock(&fxs->slic_lock);
	return 0;

err_power_down:
	mutex_unlock(&fxs->slic_lock);
	si3219x_power_down(fxs);
	return ret;

out_unlock:
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

void si3219x_power_down(struct airoha_fxs *fxs)
{
	u8 pcmmode = 0;
	u32 dcdc_ctrl = 0, raw_vbat = 0;
	int i;

	mutex_lock(&fxs->slic_lock);

	/* Disable SLIC PCM output and stop EN7581 PCM DMA */
	if (si3219x_read_reg(fxs, SI3219X_REG_PCMMODE, &pcmmode) == 0)
		si3219x_write_reg(fxs, SI3219X_REG_PCMMODE,
				  pcmmode & ~SI3219X_PCMMODE_PCM_EN);
	airoha_pcm_stop_dma(fxs);

	/* Transition line safely to OPEN before shutting down HV DC-DC */
	if (fxs->chip_id) {
		si3219x_set_linefeed_raw(fxs, SI3219X_LF_FWD_OHT);
		msleep(10);
		si3219x_set_linefeed_raw(fxs, SI3219X_LF_OPEN);
		msleep(50);

		if (si3219x_read_ram(fxs, SI3219X_RAM_DCDC_CTRL, &dcdc_ctrl) == 0 &&
		    !(dcdc_ctrl & SI3219X_DCDC_CTRL_OFF_BIT)) {
			si3219x_write_ram(fxs, SI3219X_RAM_DCDC_CTRL,
					  SI3219X_DCDC_CTRL_GRACEFUL_OFF);
			msleep(50);

			for (i = 0; i < 201; i++) {
				if (si3219x_read_ram(fxs, SI3219X_RAM_MADC_VBAT,
						     &raw_vbat) != 0)
					break;
				if (si3219x_ram_sext29(raw_vbat) <= SI3219X_VBAT_5V_COUNTS)
					break;
				msleep(10);
			}
			fxs->last_vbat_mv = si3219x_vbat_raw_to_mv(raw_vbat);
			dev_info(fxs->dev,
				 "Si32192 HV DC-DC powered down safely (VBAT=%d mV)\n",
				 fxs->last_vbat_mv);
		}
	}

	fxs->dcdc_powered = false;
	fxs->state = FXS_STATE_DISCONNECT;
	fxs->ring_mode = FXS_RING_OFF;
	fxs->ring_cad_active = false;
	airoha_pcm_cancel_cid(fxs);

	mutex_unlock(&fxs->slic_lock);
}

/* =========================================================================
 * Runtime Control APIs & Hook / Ring Cadence Polling
 * ========================================================================= */

int si3219x_set_state(struct airoha_fxs *fxs, u32 state)
{
	int ret;

	if (state >= FXS_STATE_MAX)
		return -EINVAL;

	mutex_lock(&fxs->slic_lock);
	if (state != FXS_STATE_RING) {
		fxs->ring_mode = FXS_RING_OFF;
		fxs->ring_cad_active = false;
		airoha_pcm_cancel_cid(fxs);
	}
	ret = si3219x_set_linefeed_raw(fxs, si3219x_state_to_lf(state));
	if (!ret) {
		fxs->state = state;
		airoha_fxs_update_led(fxs);
	}
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

static int si3219x_set_ring_locked(struct airoha_fxs *fxs, u32 ring_mode,
				   const struct fxs_cid *cid)
{
	unsigned long flags;
	int ret = 0;

	airoha_pcm_cancel_cid(fxs);

	if (ring_mode == FXS_RING_OFF) {
		fxs->ring_mode = FXS_RING_OFF;
		fxs->ring_cad_active = false;
		if (fxs->state == FXS_STATE_RING) {
			u32 next_state = fxs->hook ? FXS_STATE_ACTIVE : FXS_STATE_STANDBY;

			ret = si3219x_set_linefeed_raw(fxs, si3219x_state_to_lf(next_state));
			if (!ret)
				fxs->state = next_state;
		}
	} else {
		/* Do not ring an off-hook handset */
		if (fxs->hook)
			return -EBUSY;

		airoha_pcm_set_tone(fxs, FXS_TONE_OFF);
		if (cid) {
			spin_lock_irqsave(&fxs->pcm_lock, flags);
			fxs->cid = *cid;
			fxs->cid.playing = false;
			spin_unlock_irqrestore(&fxs->pcm_lock, flags);
		}
		fxs->ring_mode = ring_mode;
		fxs->ring_cad_active = true;
		fxs->ring_cad_start_ns = ktime_get_boottime_ns();
		ret = si3219x_set_linefeed_raw(fxs, SI3219X_LF_RINGING);
		if (!ret) {
			fxs->state = FXS_STATE_RING;
		} else {
			fxs->ring_mode = FXS_RING_OFF;
			fxs->ring_cad_active = false;
			airoha_pcm_cancel_cid(fxs);
		}
	}

	airoha_fxs_update_led(fxs);
	return ret;
}

int si3219x_set_ring(struct airoha_fxs *fxs, u32 ring_mode)
{
	int ret;

	if (ring_mode >= FXS_RING_MAX)
		return -EINVAL;

	mutex_lock(&fxs->slic_lock);
	ret = si3219x_set_ring_locked(fxs, ring_mode, NULL);
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

int si3219x_set_ring_cid(struct airoha_fxs *fxs, const struct fxs_cid *cid)
{
	int ret;

	if (!cid || !cid->len)
		return -EINVAL;

	mutex_lock(&fxs->slic_lock);
	ret = si3219x_set_ring_locked(fxs, FXS_RING_CADENCE, cid);
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

int si3219x_set_ring_preset(struct airoha_fxs *fxs, u32 preset)
{
	int ret;

	if (preset >= FXS_RING_PRESET_MAX)
		return -EINVAL;

	mutex_lock(&fxs->slic_lock);
	ret = si3219x_apply_ring_preset_locked(fxs, preset);
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

int si3219x_set_ac_profile(struct airoha_fxs *fxs, u32 profile)
{
	int ret;

	if (profile >= FXS_AC_PROFILE_MAX)
		return -EINVAL;

	mutex_lock(&fxs->slic_lock);
	ret = si3219x_apply_ac_profile_locked(fxs, profile);
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

int si3219x_set_gains(struct airoha_fxs *fxs, s32 tx_db, s32 rx_db)
{
	int ret;

	if (tx_db < SI3219X_GAIN_DB_MIN || tx_db > SI3219X_GAIN_DB_MAX ||
	    rx_db < SI3219X_GAIN_DB_MIN || rx_db > SI3219X_GAIN_DB_MAX)
		return -EINVAL;

	mutex_lock(&fxs->slic_lock);
	fxs->tx_gain_db = tx_db;
	fxs->rx_gain_db = rx_db;
	ret = si3219x_apply_gains_locked(fxs);
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

int si3219x_set_highpass(struct airoha_fxs *fxs, bool enable)
{
	u8 digcon = 0;
	int ret;

	mutex_lock(&fxs->slic_lock);
	ret = si3219x_read_reg(fxs, SI3219X_REG_DIGCON, &digcon);
	if (!ret) {
		if (enable)
			digcon &= ~SI3219X_DIGCON_HPF_BYPASS;
		else
			digcon |= SI3219X_DIGCON_HPF_BYPASS;
		ret = si3219x_write_reg(fxs, SI3219X_REG_DIGCON, digcon);
		if (!ret)
			fxs->highpass = enable;
	}
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

int si3219x_set_loopback(struct airoha_fxs *fxs, bool enable)
{
	u8 lb = 0;
	int ret;

	mutex_lock(&fxs->slic_lock);
	ret = si3219x_read_reg(fxs, SI3219X_REG_LOOPBACK, &lb);
	if (!ret) {
		if (enable)
			lb |= SI3219X_LOOPBACK_PCM;
		else
			lb &= ~SI3219X_LOOPBACK_PCM;
		ret = si3219x_write_reg(fxs, SI3219X_REG_LOOPBACK, lb);
		if (!ret)
			fxs->loopback = enable ? 1u : 0u;
	}
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

int si3219x_read_vbat_mv(struct airoha_fxs *fxs, s32 *vbat_mv)
{
	u32 raw = 0;
	int ret;

	mutex_lock(&fxs->slic_lock);
	ret = si3219x_read_ram(fxs, SI3219X_RAM_MADC_VBAT, &raw);
	if (!ret) {
		*vbat_mv = si3219x_vbat_raw_to_mv(raw);
		fxs->last_vbat_mv = *vbat_mv;
	}
	mutex_unlock(&fxs->slic_lock);
	return ret;
}

void si3219x_poll_work_fn(struct work_struct *work)
{
	struct airoha_fxs *fxs = container_of(work, struct airoha_fxs, poll_work.work);
	u8 lcrrtp = 0, lf = 0, irq2 = 0;
	bool rtip, hook_raw, ring_tripped = false;
	bool hook_changed = false;

	mutex_lock(&fxs->slic_lock);
	if (fxs->shutting_down) {
		mutex_unlock(&fxs->slic_lock);
		return;
	}

	if (si3219x_read_reg(fxs, SI3219X_REG_LCRRTP, &lcrrtp) != 0)
		goto reschedule;
	if (si3219x_read_reg(fxs, SI3219X_REG_LINEFEED, &lf) != 0)
		goto reschedule;
	si3219x_read_reg(fxs, SI3219X_REG_IRQ2, &irq2);

	rtip = !!(lcrrtp & SI3219X_LCRRTP_RTIP) || !!(irq2 & BIT(0));
	hook_raw = !!(lcrrtp & SI3219X_LCRRTP_LCR);

	/* Handle active ringing and automatic ring-trip */
	if (fxs->ring_mode != FXS_RING_OFF) {
		bool hw_exited_ring = fxs->ring_cad_active &&
			((lf & SI3219X_LINEFEED_STATE_MASK) != SI3219X_LF_RINGING);

		if (rtip || hook_raw || hw_exited_ring) {
			ring_tripped = true;
			fxs->ring_mode = FXS_RING_OFF;
			fxs->ring_cad_active = false;
			airoha_pcm_cancel_cid(fxs);
			si3219x_set_linefeed_raw(fxs, SI3219X_LF_FWD_ACTIVE);
			fxs->state = FXS_STATE_ACTIVE;
			if (!fxs->hook) {
				fxs->hook = 1u;
				fxs->hook_debounce_raw = 1u;
				fxs->hook_debounce_cnt = 0;
				hook_changed = true;
			}
		} else if (fxs->ring_mode == FXS_RING_CADENCE) {
			/* China standard cadence: 1000 ms ON / 4000 ms OFF */
			u64 elapsed_ms = div_u64(ktime_get_boottime_ns() -
						 fxs->ring_cad_start_ns,
						 1000000ULL);
			bool want_on = (elapsed_ms % 5000ULL) < 1000ULL;
			unsigned long flags;

			if (want_on && !fxs->ring_cad_active) {
				airoha_pcm_cancel_cid(fxs);
				if (si3219x_set_linefeed_raw(fxs, SI3219X_LF_RINGING) == 0) {
					fxs->ring_cad_active = true;
					fxs->state = FXS_STATE_RING;
				}
			} else if (!want_on && fxs->ring_cad_active) {
				/*
				 * Si32192 FWD_OHT (standby) keeps on-hook
				 * transmission active so Type-I Bell 202 FSK
				 * caller ID transmits cleanly between Ring 1
				 * and Ring 2 without entering FWD_ACTIVE.
				 */
				if (si3219x_set_linefeed_raw(fxs, SI3219X_LF_FWD_OHT) == 0) {
					fxs->ring_cad_active = false;
					fxs->state = FXS_STATE_STANDBY;
					spin_lock_irqsave(&fxs->pcm_lock, flags);
					if (fxs->cid.len)
						fxs->cid.playing = true;
					spin_unlock_irqrestore(&fxs->pcm_lock, flags);
				}
			} else if (!fxs->ring_cad_active) {
				bool cid_done = false;

				spin_lock_irqsave(&fxs->pcm_lock, flags);
				if (fxs->cid.len && !fxs->cid.playing) {
					memset(&fxs->cid, 0, sizeof(fxs->cid));
					cid_done = true;
				}
				spin_unlock_irqrestore(&fxs->pcm_lock, flags);
				(void)cid_done;
			}
		}
	}

	/* 2-sample (40 ms) debounced hook detection when not mid-ring-trip */
	if (!ring_tripped) {
		u8 sample = hook_raw ? 1u : 0u;

		if (sample != fxs->hook) {
			if (sample == fxs->hook_debounce_raw) {
				fxs->hook_debounce_cnt++;
				if (fxs->hook_debounce_cnt >= 2) {
					fxs->hook = sample;
					fxs->hook_debounce_cnt = 0;
					hook_changed = true;
				}
			} else {
				fxs->hook_debounce_raw = sample;
				fxs->hook_debounce_cnt = 1;
			}
		} else {
			fxs->hook_debounce_raw = sample;
			fxs->hook_debounce_cnt = 0;
		}
	}

	if (hook_changed) {
		atomic_inc(&fxs->hook_seq);

		if (fxs->auto_mode && !fxs->loopback) {
			if (fxs->hook) {
				if (fxs->state == FXS_STATE_STANDBY) {
					si3219x_set_linefeed_raw(fxs, SI3219X_LF_FWD_ACTIVE);
					fxs->state = FXS_STATE_ACTIVE;
				}
				if (!ring_tripped &&
				    atomic_read(&fxs->open_count) == 0 &&
				    airoha_pcm_get_tone(fxs) == FXS_TONE_OFF)
					airoha_pcm_set_tone(fxs, fxs->default_dial_tone);
			} else {
				airoha_pcm_set_tone(fxs, FXS_TONE_OFF);
				if (fxs->state == FXS_STATE_ACTIVE ||
				    fxs->state == FXS_STATE_POLREV) {
					si3219x_set_linefeed_raw(fxs, SI3219X_LF_FWD_OHT);
					fxs->state = FXS_STATE_STANDBY;
				}
			}
		}
		airoha_fxs_update_led(fxs);
	}

reschedule:
	if (!fxs->shutting_down)
		schedule_delayed_work(&fxs->poll_work,
				      msecs_to_jiffies(AIROHA_FXS_POLL_INTERVAL_MS));
	mutex_unlock(&fxs->slic_lock);

	if (hook_changed)
		wake_up_interruptible(&fxs->rx_wait);
}
