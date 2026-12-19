// SPDX-License-Identifier: GPL-2.0-only
/*
 * kmod-airoha-pon-phy -- per-SoC PON/XFI SerDes page tables, PON digital
 * hole guard and mode programming for AN7581 / AN7583 / AN7552.
 *
 * Bases:
 *   AN7581  PON ANA 0x1fa8a000 / PON PMA 0x1fa8b000,
 *           XFI ANA 0x1fa7a000 / XFI PMA 0x1fa7b000   (SDK ecnt_pon_phy.c:89-95)
 *   AN7583  PON ANA 0x1fa8f000 / PON PMA 0x1fa8e000,
 *           XFI ANA 0x1fa7f000 / XFI PMA 0x1fa7e000
 *   AN7552  PON ANA 0x1faf3000 / PON PMA 0x1faf4000   (SDK ecnt_pon_phy.c:63-78)
 *
 * The digital block at 0x1faf0000 contains a documented bus-lock hole at
 * offsets 0x000..0x0fc (airoha_hw_extra.h:104-115).  Every register access
 * is checked with airoha_pon_phy_dig_offset_valid() before the MMIO address
 * is formed.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/io.h>
#include <linux/errno.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <linux/jiffies.h>

#include "airoha_pon_phy.h"
#include "airoha_soc_map.h"

static const struct airoha_pon_phy_soc airoha_pon_phy_socs[] = {
	{
		.name = "AN7581",
		.pon_ana_base = 0x1fa8a000UL,
		.pon_pma_base = 0x1fa8b000UL,
		.xfi_ana_base = 0x1fa7a000UL,
		.xfi_pma_base = 0x1fa7b000UL,
		.has_xfi = true,
		.has_758x_pma_pll = true,
	},
	{
		.name = "AN7583",
		.pon_ana_base = 0x1fa8f000UL,
		.pon_pma_base = 0x1fa8e000UL,
		.xfi_ana_base = 0x1fa7f000UL,
		.xfi_pma_base = 0x1fa7e000UL,
		.has_xfi = true,
		.has_758x_pma_pll = true,
	},
	{
		.name = "AN7552",
		.pon_ana_base = 0x1faf3000UL,
		.pon_pma_base = 0x1faf4000UL,
		.xfi_ana_base = 0UL,
		.xfi_pma_base = 0UL,
		.has_xfi = false,
		.has_758x_pma_pll = false,
	},
};

static DEFINE_MUTEX(airoha_pon_phy_global_lock);
static struct airoha_pon_phy *airoha_pon_phy_global;

bool airoha_pon_phy_mode_is_xg(enum airoha_pon_mode mode)
{
	return mode == AIROHA_PON_XGPON || mode == AIROHA_PON_XGSPON;
}

bool airoha_pon_phy_mode_is_xepon(enum airoha_pon_mode mode)
{
	return mode == AIROHA_PON_10GEPON_ASY || mode == AIROHA_PON_10GEPON_SYM;
}

int airoha_pon_phy_dig_read(struct airoha_pon_phy *p, u32 off, u32 *val)
{
	if (!airoha_pon_phy_dig_offset_valid(off))
		return -EINVAL;
	*val = readl(p->dig + off);
	return 0;
}

int airoha_pon_phy_dig_write(struct airoha_pon_phy *p, u32 off, u32 mask, u32 val)
{
	u32 reg;

	if (!airoha_pon_phy_dig_offset_valid(off))
		return -EINVAL;
	reg = readl(p->dig + off);
	reg = (reg & ~mask) | (val & mask);
	writel(reg, p->dig + off);
	return 0;
}

int airoha_pon_phy_run_table(struct airoha_pon_phy *p,
			     const struct airoha_pon_phy_regop *tbl, size_t n)
{
	size_t i;
	int ret;

	for (i = 0; i < n; i++) {
		ret = airoha_pon_phy_dig_write(p, tbl[i].off, tbl[i].mask,
					       tbl[i].val);
		if (ret) {
			p->last_error = ret;
			return ret;
		}
	}
	return 0;
}

/* Mode entry sequences.  Values are bit fields verified in en7581_reg.h. */
static const struct airoha_pon_phy_regop gpon_pre[] = {
	{ AIROHA_PON_PHY_GEPON_PHYSET10, AIROHA_PON_PHY_GEPON_GPON_MODE,
	  AIROHA_PON_PHY_GEPON_GPON_MODE },
	{ AIROHA_PON_PHY_GEPON_PHYSET3, AIROHA_PON_PHY_GEPON_PHYSET3_PLL_RST,
	  AIROHA_PON_PHY_GEPON_PHYSET3_PLL_RST },
};
/*
 * Do not write AIROHA_PON_PHY_GEPON_XPON_INT_EN (0x1faf05f0) here: on AN7581
 * silicon, writing 0x123 to 0x1faf05f0 hangs the bus and triggers a hardware
 * watchdog reset (verified with readback 0x0 and no SPI 43 handler registered).
 * Sync state is polled via pon_phy_sync.c instead.
 */
static const struct airoha_pon_phy_regop gpon_post[] = {
	{ AIROHA_PON_PHY_GEPON_PHYSET3, AIROHA_PON_PHY_GEPON_PHYSET3_PLL_RST, 0 },
};
static const struct airoha_pon_phy_regop epon1g_pre[] = {
	{ AIROHA_PON_PHY_GEPON_PHYSET10, AIROHA_PON_PHY_GEPON_GPON_MODE, 0 },
	{ AIROHA_PON_PHY_GEPON_PHYSET3, AIROHA_PON_PHY_GEPON_PHYSET3_PLL_RST,
	  AIROHA_PON_PHY_GEPON_PHYSET3_PLL_RST },
};
static const struct airoha_pon_phy_regop epon1g_post[] = {
	{ AIROHA_PON_PHY_GEPON_PHYSET3, AIROHA_PON_PHY_GEPON_PHYSET3_PLL_RST, 0 },
};
static const struct airoha_pon_phy_regop xg_pre[] = {
	{ AIROHA_PON_PHY_XG_PHY_RST_N, 0x3U, AIROHA_PON_PHY_XG_RST_ASSERT },
	{ AIROHA_PON_PHY_XG_RX_SYNC_CTRL, AIROHA_PON_PHY_XG_RX_SYNC_ENABLE, 0 },
};
static const struct airoha_pon_phy_regop xg_post[] = {
	{ AIROHA_PON_PHY_XG_PHY_RST_N, 0x3U, AIROHA_PON_PHY_XG_RST_RELEASE },
	{ AIROHA_PON_PHY_XG_RX_SYNC_CTRL, AIROHA_PON_PHY_XG_RX_SYNC_ENABLE,
	  AIROHA_PON_PHY_XG_RX_SYNC_ENABLE },
	{ AIROHA_PON_PHY_XG_INT_EN, 0xffffffffU,
	  AIROHA_PON_PHY_XG_INT_RX_SYNC_OK | AIROHA_PON_PHY_XG_INT_RX_LOS |
	  AIROHA_PON_PHY_XG_INT_RX_LOF |
	  AIROHA_PON_PHY_XG_INT_TX_BURST_SPACE_ERR },
	{ AIROHA_PON_PHY_XG_TX_FEC_EN_CTRL, 0xffffffffU,
	  AIROHA_PON_PHY_XG_TX_FEC_ENABLE },
};
static const struct airoha_pon_phy_regop xepon_pre[] = {
	{ AIROHA_PON_PHY_XEPON_PCS_LOGIC_RST, 0xffU, 0 },
};
static const struct airoha_pon_phy_regop xepon_post[] = {
	{ AIROHA_PON_PHY_XEPON_PCS_LOGIC_RST, 0xffU, 1 },
	{ AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_CFG, 0xffffffffU,
	  AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_FEC_DEC_EN |
	  AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_DESCR_EN |
	  AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_PCS_RX_EN |
	  AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_SYNC_TIMES(3) },
	{ AIROHA_PON_PHY_XEPON_PCS_TX_CTRL_CFG, 0xffffffffU,
	  AIROHA_PON_PHY_XEPON_PCS_TX_CTRL_FEC_EN |
	  AIROHA_PON_PHY_XEPON_PCS_TX_CTRL_SCR_EN },
	{ AIROHA_PON_PHY_XEPON_PCS_INT_EN, 0xffffffffU,
	  AIROHA_PON_PHY_XEPON_PCS_INT_SYNC_OK |
	  AIROHA_PON_PHY_XEPON_PCS_INT_SYNC_LOSS |
	  AIROHA_PON_PHY_XEPON_PCS_INT_LASER_RX_LOSS |
	  AIROHA_PON_PHY_XEPON_PCS_INT_LASER_TX_FAULT },
};

struct airoha_pon_phy_mode_profile {
	const struct airoha_pon_phy_regop *pre;
	size_t npre;
	const struct airoha_pon_phy_regop *post;
	size_t npost;
};

static const struct airoha_pon_phy_mode_profile airoha_pon_phy_profiles[] = {
	[AIROHA_PON_OFF] = { NULL, 0, NULL, 0 },
	[AIROHA_PON_GPON] = { gpon_pre, ARRAY_SIZE(gpon_pre),
			      gpon_post, ARRAY_SIZE(gpon_post) },
	[AIROHA_PON_XGPON] = { xg_pre, ARRAY_SIZE(xg_pre),
			       xg_post, ARRAY_SIZE(xg_post) },
	[AIROHA_PON_XGSPON] = { xg_pre, ARRAY_SIZE(xg_pre),
				xg_post, ARRAY_SIZE(xg_post) },
	[AIROHA_PON_EPON_1G] = { epon1g_pre, ARRAY_SIZE(epon1g_pre),
				 epon1g_post, ARRAY_SIZE(epon1g_post) },
	[AIROHA_PON_10GEPON_ASY] = { xepon_pre, ARRAY_SIZE(xepon_pre),
				     xepon_post, ARRAY_SIZE(xepon_post) },
	[AIROHA_PON_10GEPON_SYM] = { xepon_pre, ARRAY_SIZE(xepon_pre),
				     xepon_post, ARRAY_SIZE(xepon_post) },
};

static void airoha_pon_phy_rmw(void __iomem *reg, u32 mask, u32 val)
{
	u32 cur = readl(reg);

	writel((cur & ~mask) | (val & mask), reg);
}

static bool airoha_pon_phy_mode_needs_pll(enum airoha_pon_mode mode)
{
	return airoha_pon_phy_mode_is_xg(mode) ||
	       mode == AIROHA_PON_GPON ||
	       mode == AIROHA_PON_EPON_1G;
}

/*
 * AN7581 PON PMA JCPLL/TXPLL clock outputs are required for:
 *   - XG(S)-PON MAC SRAM table init (GPIDX/MIB/GEM), and
 *   - GEPON CSR offsets >= 0x200 (0x1faf021c PHYRX_STATUS, 0x1faf05e0
 *     XPON_STA, 0x1faf05f0 XPON_INT_EN), which otherwise bus-lock and trigger
 *     a hardware watchdog reset in GPON and 1G-EPON modes.
 * Optical TX stays gated by EN7572 BEN/TX_DISABLE; only internal PLL clocks
 * are toggled here.
 */
static void airoha_pon_phy_pll_set(struct airoha_pon_phy *p, bool enable)
{
	if (!p->pon_ana || !p->pon_pma || !p->soc->has_758x_pma_pll)
		return;

	if (enable) {
		airoha_pon_phy_rmw(p->pon_pma + AIROHA_PON_PMA_FORCE_JCPLL_CKOUT,
				   AIROHA_PON_PMA_FORCE_PLL_EN_SEL |
				   AIROHA_PON_PMA_FORCE_PLL_EN |
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT_SEL |
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT,
				   AIROHA_PON_PMA_FORCE_PLL_EN_SEL |
				   AIROHA_PON_PMA_FORCE_PLL_EN |
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT_SEL |
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT);
		usleep_range(500, 700);

		airoha_pon_phy_rmw(p->pon_pma + AIROHA_PON_PMA_FORCE_TXPLL_CKOUT,
				   AIROHA_PON_PMA_FORCE_PLL_EN_SEL |
				   AIROHA_PON_PMA_FORCE_PLL_EN,
				   AIROHA_PON_PMA_FORCE_PLL_EN_SEL |
				   AIROHA_PON_PMA_FORCE_PLL_EN);
		airoha_pon_phy_rmw(p->pon_pma + AIROHA_PON_PMA_LCPLL_PWCTL0,
				   AIROHA_PON_PMA_SW_LCPLL_EN,
				   AIROHA_PON_PMA_SW_LCPLL_EN);
		udelay(10);

		airoha_pon_phy_rmw(p->pon_ana + AIROHA_PON_ANA_JCPLL_FREQ_MEAS_EN,
				   AIROHA_PON_ANA_FREQ_MEAS_EN,
				   AIROHA_PON_ANA_FREQ_MEAS_EN);
		airoha_pon_phy_rmw(p->pon_pma + AIROHA_PON_PMA_FORCE_TXPLL_CKOUT,
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT_SEL |
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT,
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT_SEL |
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT);
		airoha_pon_phy_rmw(p->pon_ana + AIROHA_PON_ANA_TXPLL_TCL_KBAND_VREF,
				   AIROHA_PON_ANA_TXPLL_KBAND_MEAS_EN |
				   AIROHA_PON_ANA_TXPLL_KBAND_VREF_SEL,
				   AIROHA_PON_ANA_TXPLL_KBAND_MEAS_EN);
		airoha_pon_phy_rmw(p->pon_ana + AIROHA_PON_ANA_TXPLL_PHY_CK_EN,
				   AIROHA_PON_ANA_TXPLL_CK2_EN |
				   AIROHA_PON_ANA_TXPLL_CK1_EN,
				   AIROHA_PON_ANA_TXPLL_CK2_EN |
				   AIROHA_PON_ANA_TXPLL_CK1_EN);
		airoha_pon_phy_rmw(p->pon_ana + AIROHA_PON_ANA_JCPLL_FREQ_MEAS_EN,
				   AIROHA_PON_ANA_TXPLL_IB_EXT_EN |
				   AIROHA_PON_ANA_750M_SYS_CK_EN |
				   AIROHA_PON_ANA_FREQ_MEAS_EN, 0);
		usleep_range(500, 1000);
	} else {
		airoha_pon_phy_rmw(p->pon_pma + AIROHA_PON_PMA_FORCE_TXPLL_CKOUT,
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT |
				   AIROHA_PON_PMA_FORCE_PLL_EN, 0);
		airoha_pon_phy_rmw(p->pon_pma + AIROHA_PON_PMA_LCPLL_PWCTL0,
				   AIROHA_PON_PMA_SW_LCPLL_EN, 0);
		airoha_pon_phy_rmw(p->pon_pma + AIROHA_PON_PMA_FORCE_JCPLL_CKOUT,
				   AIROHA_PON_PMA_FORCE_PLL_CKOUT |
				   AIROHA_PON_PMA_FORCE_PLL_EN, 0);
	}
}

static int airoha_pon_phy_apply_mode(struct airoha_pon_phy *p,
				     enum airoha_pon_mode mode)
{
	const struct airoha_pon_phy_mode_profile *prof;
	int ret;

	if (mode >= ARRAY_SIZE(airoha_pon_phy_profiles))
		return -EINVAL;
	prof = &airoha_pon_phy_profiles[mode];
	ret = airoha_pon_phy_run_table(p, prof->pre, prof->npre);
	if (ret)
		return ret;
	if (airoha_pon_phy_mode_needs_pll(mode))
		airoha_pon_phy_pll_set(p, true);
	/* Allow the PHY reset to settle before programming the mode bits. */
	usleep_range(1000, 2000);
	ret = airoha_pon_phy_run_table(p, prof->post, prof->npost);
	if (ret) {
		if (airoha_pon_phy_mode_needs_pll(mode))
			airoha_pon_phy_pll_set(p, false);
		return ret;
	}
	usleep_range(1000, 2000);
	return 0;
}

static int airoha_pon_phy_do_set_mode(struct airoha_pon_phy *p,
				      enum airoha_pon_mode mode)
{
	int ret = 0;

	/* Cancel the state-machine worker outside p->lock; the worker takes
	 * p->lock itself, so cancelling under it could deadlock. */
	cancel_delayed_work_sync(&p->work);

	mutex_lock(&p->lock);
	if (mode >= ARRAY_SIZE(airoha_pon_phy_profiles)) {
		ret = -EINVAL;
		goto out;
	}
	if (mode == AIROHA_PON_OFF) {
		/* Park the active engine's receive path, leave paging intact. */
		if (airoha_pon_phy_mode_needs_pll(p->mode)) {
			if (airoha_pon_phy_mode_is_xg(p->mode))
				airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_RX_SYNC_CTRL,
							 AIROHA_PON_PHY_XG_RX_SYNC_ENABLE, 0);
			airoha_pon_phy_pll_set(p, false);
		} else if (airoha_pon_phy_mode_is_xepon(p->mode))
			airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_CFG,
						 AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_PCS_RX_EN, 0);
		p->mode = AIROHA_PON_OFF;
		p->state = AIROHA_PON_PHY_STATE_OFF;
		p->synced = false;
		p->last_error = 0;
		goto out;
	}

	p->state = AIROHA_PON_PHY_STATE_SYNC_HUNT;
	p->synced = false;
	p->los = false;
	p->sync_retries = 0;
	p->burst_attempts = 0;
	p->round_trip_last = 0;
	p->round_trip_delay = 0;
	p->burst_adjust = 0;
	p->burst_cycles = 0;
	p->last_error = 0;
	if (airoha_pon_phy_mode_needs_pll(p->mode) &&
	    !airoha_pon_phy_mode_needs_pll(mode))
		airoha_pon_phy_pll_set(p, false);
	p->mode = AIROHA_PON_OFF;

	ret = airoha_pon_phy_apply_mode(p, mode);
	if (ret) {
		p->state = AIROHA_PON_PHY_STATE_ERROR;
		p->last_error = ret;
		goto out;
	}
	p->mode = mode;
	p->state = AIROHA_PON_PHY_STATE_SYNC_HUNT;
out:
	mutex_unlock(&p->lock);
	if (!ret && mode != AIROHA_PON_OFF)
		airoha_pon_phy_sync_arm(p);
	return ret;
}

static int airoha_pon_phy_do_start_sync(struct airoha_pon_phy *p,
					enum airoha_pon_mode mode)
{
	int ret = 0;

	mutex_lock(&p->lock);
	if (mode != p->mode || mode == AIROHA_PON_OFF) {
		ret = -EINVAL;
		goto out;
	}
	p->state = AIROHA_PON_PHY_STATE_SYNC_HUNT;
	p->sync_retries = 0;
	p->burst_attempts = 0;
	p->last_error = 0;
out:
	mutex_unlock(&p->lock);
	if (!ret)
		airoha_pon_phy_sync_arm(p);
	return ret;
}

static int airoha_pon_phy_do_burst_cal(struct airoha_pon_phy *p,
				       enum airoha_pon_mode mode)
{
	int ret = 0;

	mutex_lock(&p->lock);
	if (mode != p->mode || mode == AIROHA_PON_OFF) {
		ret = -EINVAL;
		goto out;
	}
	if (p->state == AIROHA_PON_PHY_STATE_SYNCED ||
	    p->state == AIROHA_PON_PHY_STATE_READY) {
		p->state = AIROHA_PON_PHY_STATE_BURST_CAL;
		p->burst_attempts = 0;
		p->last_error = 0;
	} else {
		ret = -EAGAIN;
	}
out:
	mutex_unlock(&p->lock);
	if (!ret)
		airoha_pon_phy_sync_arm(p);
	return ret;
}

static int airoha_pon_phy_do_get_status(struct airoha_pon_phy *p,
					struct airoha_pon_phy_status *st)
{
	mutex_lock(&p->lock);
	st->mode = p->mode;
	st->state = p->state;
	st->synced = p->synced;
	st->los = p->los;
	st->sync_retries = p->sync_retries;
	st->round_trip_delay = p->round_trip_delay;
	st->burst_adjust = p->burst_adjust;
	st->burst_cycles = p->burst_cycles;
	st->last_error = p->last_error;
	mutex_unlock(&p->lock);
	return 0;
}

#define AIROHA_PON_PHY_CALL(fn)						\
static int airoha_pon_phy_ops_##fn(enum airoha_pon_mode mode)		\
{									\
	struct airoha_pon_phy *p;					\
	int ret;							\
	mutex_lock(&airoha_pon_phy_global_lock);			\
	p = airoha_pon_phy_global;					\
	if (!p)								\
		ret = -ENODEV;						\
	else								\
		ret = airoha_pon_phy_do_##fn(p, mode);			\
	mutex_unlock(&airoha_pon_phy_global_lock);			\
	return ret;							\
}

AIROHA_PON_PHY_CALL(set_mode)
AIROHA_PON_PHY_CALL(start_sync)
AIROHA_PON_PHY_CALL(burst_cal)

static int airoha_pon_phy_ops_get_status(struct airoha_pon_phy_status *st)
{
	struct airoha_pon_phy *p;
	int ret;

	mutex_lock(&airoha_pon_phy_global_lock);
	p = airoha_pon_phy_global;
	if (!p)
		ret = -ENODEV;
	else
		ret = airoha_pon_phy_do_get_status(p, st);
	mutex_unlock(&airoha_pon_phy_global_lock);
	return ret;
}

static const struct airoha_pon_phy_ops airoha_pon_phy_ops = {
	.owner = THIS_MODULE,
	.set_mode = airoha_pon_phy_ops_set_mode,
	.start_sync = airoha_pon_phy_ops_start_sync,
	.burst_calibrate = airoha_pon_phy_ops_burst_cal,
	.get_status = airoha_pon_phy_ops_get_status,
};

const struct airoha_pon_phy_ops *airoha_pon_phy_get_ops(void)
{
	return &airoha_pon_phy_ops;
}
EXPORT_SYMBOL_GPL(airoha_pon_phy_get_ops);

static int airoha_pon_phy_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct airoha_pon_phy_soc *soc;
	struct airoha_pon_phy *p;
	struct resource *res;
	unsigned long dig_base;

	soc = of_device_get_match_data(dev);
	if (!soc)
		return -EINVAL;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->dev = dev;
	p->soc = soc;
	p->mode = AIROHA_PON_OFF;
	p->state = AIROHA_PON_PHY_STATE_OFF;
	mutex_init(&p->lock);
	INIT_DELAYED_WORK(&p->work, airoha_pon_phy_sync_work);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	dig_base = res ? res->start : AIROHA_PON_PHY_BASE;
	p->dig = devm_ioremap(dev, dig_base, AIROHA_PON_PHY_DIG_SIZE);
	if (!p->dig)
		return -ENOMEM;
	p->pon_ana = devm_ioremap(dev, soc->pon_ana_base, 0x1000);
	p->pon_pma = devm_ioremap(dev, soc->pon_pma_base, 0x1000);
	if (!p->pon_ana || !p->pon_pma) {
		dev_err(dev, "failed to map PON ANA/PMA pages\n");
		return -ENOMEM;
	}
	if (soc->has_xfi) {
		p->xfi_ana = devm_ioremap(dev, soc->xfi_ana_base, 0x1000);
		p->xfi_pma = devm_ioremap(dev, soc->xfi_pma_base, 0x1000);
		if (!p->xfi_ana || !p->xfi_pma) {
			dev_err(dev, "failed to map XFI ANA/PMA pages\n");
			return -ENOMEM;
		}
	}

	mutex_lock(&airoha_pon_phy_global_lock);
	if (airoha_pon_phy_global) {
		mutex_unlock(&airoha_pon_phy_global_lock);
		return -EBUSY;
	}
	airoha_pon_phy_global = p;
	mutex_unlock(&airoha_pon_phy_global_lock);
	platform_set_drvdata(pdev, p);

	dev_info(dev,
		 "PON PHY for %s: dig=0x%lx pon_ana=0x%lx pon_pma=0x%lx%s\n",
		 soc->name, dig_base, soc->pon_ana_base, soc->pon_pma_base,
		 soc->has_xfi ? " (XFI pages mapped)" : "");
	return 0;
}

static void airoha_pon_phy_remove(struct platform_device *pdev)
{
	struct airoha_pon_phy *p = platform_get_drvdata(pdev);

	mutex_lock(&airoha_pon_phy_global_lock);
	if (airoha_pon_phy_global == p)
		airoha_pon_phy_global = NULL;
	mutex_unlock(&airoha_pon_phy_global_lock);
	cancel_delayed_work_sync(&p->work);
}

static const struct of_device_id airoha_pon_phy_of_match[] = {
	{ .compatible = "airoha,an7581-pon-phy",
	  .data = &airoha_pon_phy_socs[0] },
	{ .compatible = "airoha,an7583-pon-phy",
	  .data = &airoha_pon_phy_socs[1] },
	{ .compatible = "airoha,an7552-pon-phy",
	  .data = &airoha_pon_phy_socs[2] },
	{ }
};
MODULE_DEVICE_TABLE(of, airoha_pon_phy_of_match);

static struct platform_driver airoha_pon_phy_driver = {
	.probe = airoha_pon_phy_probe,
	.remove = airoha_pon_phy_remove,
	.driver = {
		.name = "airoha-pon-phy",
		.of_match_table = airoha_pon_phy_of_match,
	},
};

module_platform_driver(airoha_pon_phy_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Airoha Open SoC Enablement contributors");
MODULE_DESCRIPTION("Airoha AN7581/AN7583/AN7552 PON PHY page, guard and sync driver");
MODULE_ALIAS("platform:airoha-pon-phy");
