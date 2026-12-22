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
#include <linux/sysfs.h>

#include "airoha_pon_phy.h"
#include "airoha_soc_map.h"

#define AIROHA_SCU_SSTR_REG			0x009cU
#define   AIROHA_SCU_PON_XSI_SEL_MASK		GENMASK(10, 9)
#define   AIROHA_SCU_PON_XSI_HSGMII		0U
#define   AIROHA_SCU_PON_XSI_USXGMII		BIT(9)
#define AIROHA_SCU_RST_CTRL2_REG		0x0830U
#define   AIROHA_SCU_XPON_PHY_RST_BIT		BIT(0)
#define AIROHA_SCU_RST_CTRL1_REG_LOC		0x0834U
#define   AIROHA_SCU_XPON_MAC_RST_BIT		BIT(31)
#define AIROHA_SCU_PBUS_CTRL_REG		0x092cU
#define   AIROHA_SCU_PHY_PBUS_DISABLE_BIT	BIT(2)

#define AIROHA_XEPON_PCS_RX_ENABLE		0x80810302U
#define AIROHA_XEPON_PCS_RX_DISABLE		0x80810300U
#define AIROHA_XEPON_PCS_SFP_STATUS_DEFAULT	0xdf800000U
#define AIROHA_XEPON_PCS_INT_NOT_RX_LOSS	BIT(25)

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
	       airoha_pon_phy_mode_is_xepon(mode) ||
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

static void airoha_pon_phy_scu_prepare(struct airoha_pon_phy *p, u32 xsi_sel)
{
	u32 sstr, rst1, rst2, pbus;

	if (!p->scu)
		return;

	sstr = readl(p->scu + AIROHA_SCU_SSTR_REG);
	sstr = (sstr & ~AIROHA_SCU_PON_XSI_SEL_MASK) |
	       (xsi_sel & AIROHA_SCU_PON_XSI_SEL_MASK);
	writel(sstr, p->scu + AIROHA_SCU_SSTR_REG);

	rst1 = readl(p->scu + AIROHA_SCU_RST_CTRL1_REG_LOC);
	rst2 = readl(p->scu + AIROHA_SCU_RST_CTRL2_REG);
	writel(rst1 | AIROHA_SCU_XPON_MAC_RST_BIT,
	       p->scu + AIROHA_SCU_RST_CTRL1_REG_LOC);
	writel(rst2 | AIROHA_SCU_XPON_PHY_RST_BIT,
	       p->scu + AIROHA_SCU_RST_CTRL2_REG);
	udelay(5);
	writel(rst1 & ~AIROHA_SCU_XPON_MAC_RST_BIT,
	       p->scu + AIROHA_SCU_RST_CTRL1_REG_LOC);
	writel(rst2 & ~AIROHA_SCU_XPON_PHY_RST_BIT,
	       p->scu + AIROHA_SCU_RST_CTRL2_REG);
	udelay(10);

	pbus = readl(p->scu + AIROHA_SCU_PBUS_CTRL_REG);
	if (pbus & AIROHA_SCU_PHY_PBUS_DISABLE_BIT)
		writel(pbus & ~AIROHA_SCU_PHY_PBUS_DISABLE_BIT,
		       p->scu + AIROHA_SCU_PBUS_CTRL_REG);
}

static int airoha_pon_phy_apply_xepon(struct airoha_pon_phy *p,
				      enum airoha_pon_mode mode)
{
	u32 sfp_status, irq_sta;
	int ret;

	/* Route PON SerDes to 10G XSI/USXGMII lane, pulse PON MAC/PHY resets, allow PBUS. */
	airoha_pon_phy_scu_prepare(p, AIROHA_SCU_PON_XSI_USXGMII);

	/* Hold PCS RX disabled and PCS logic in reset during PMA bringup. */
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_PCS_INT_EN,
				       0xffffffffU, 0);
	if (ret)
		return ret;
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_CFG,
				       0xffffffffU, AIROHA_XEPON_PCS_RX_DISABLE);
	if (ret)
		return ret;
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_PCS_LOGIC_RST,
				       0xffU, 0);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	ret = airoha_pon_phy_pma_bringup(p, mode);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	/* Ensure grant-controlled burst mode (never continuous TX). */
	airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_DUMMY_RX,
				 AIROHA_PON_PHY_XEPON_CONT_TX, 0);

	/* Restore optical frontend SFP/BEN polarity after PMA bringup, then release PCS. */
	sfp_status = p->link_cfg_valid ? p->link_cfg.xepon_sfp_status :
		     AIROHA_XEPON_PCS_SFP_STATUS_DEFAULT;
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_PCS_SFP_STATUS,
				       0xffffffffU, sfp_status);
	if (ret)
		return ret;

	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_PCS_LOGIC_RST,
				       0xffU, 1);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_CFG,
				       0xffffffffU, AIROHA_XEPON_PCS_RX_ENABLE);
	if (ret)
		return ret;

	/*
	 * Preserve hardware TX_GB_THR [4:0] in PCS_TX_CTRL_CFG; enable 10G
	 * TX scrambler/FEC only for symmetric 10G/10G upstream.
	 */
	if (mode == AIROHA_PON_10GEPON_SYM) {
		ret = airoha_pon_phy_dig_write(
			p, AIROHA_PON_PHY_XEPON_PCS_TX_CTRL_CFG,
			AIROHA_PON_PHY_XEPON_PCS_TX_CTRL_FEC_EN |
			AIROHA_PON_PHY_XEPON_PCS_TX_CTRL_SCR_EN,
			AIROHA_PON_PHY_XEPON_PCS_TX_CTRL_FEC_EN |
			AIROHA_PON_PHY_XEPON_PCS_TX_CTRL_SCR_EN);
		if (ret)
			return ret;
	}

	if (!airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_INT_STATUS,
				     &irq_sta) && irq_sta)
		airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_PCS_INT_STATUS,
					 0xffffffffU, irq_sta);
	ret = airoha_pon_phy_dig_write(
		p, AIROHA_PON_PHY_XEPON_PCS_INT_EN, 0xffffffffU,
		AIROHA_PON_PHY_XEPON_PCS_INT_SYNC_OK |
		AIROHA_PON_PHY_XEPON_PCS_INT_SYNC_LOSS |
		AIROHA_PON_PHY_XEPON_PCS_INT_LASER_RX_LOSS |
		AIROHA_XEPON_PCS_INT_NOT_RX_LOSS |
		AIROHA_PON_PHY_XEPON_PCS_INT_LASER_TX_FAULT);
	if (ret)
		return ret;

	p->pma_recal_cnt = 0;
	p->last_recal_jiffies = jiffies;
	usleep_range(1000, 2000);
	return 0;
}

static int airoha_pon_phy_apply_xg(struct airoha_pon_phy *p,
				   enum airoha_pon_mode mode)
{
	u32 sfp_vld, irq_mask;
	int ret;

	airoha_pon_phy_scu_prepare(p, AIROHA_SCU_PON_XSI_USXGMII);

	/* Hold digital XG PHY in reset and disable RX sync across PMA bringup. */
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_INT_EN,
				       0xffffffffU, 0);
	if (ret)
		return ret;
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_RX_SYNC_CTRL,
				       AIROHA_PON_PHY_XG_RX_SYNC_ENABLE, 0);
	if (ret)
		return ret;
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_PHY_RST_N,
				       0x3U, AIROHA_PON_PHY_XG_RST_ASSERT);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	ret = airoha_pon_phy_pma_bringup(p, mode);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	/* Program optical frontend LOS/RX_RDY polarity and force burst-only TX. */
	sfp_vld = p->link_cfg_valid ? p->link_cfg.xgpon_sfp_valid_level :
		  AIROHA_PON_PHY_XG_SFP_VLD_DEFAULT;
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_SFP_VLD_LEVEL,
				       0xffffffffU, sfp_vld);
	if (ret)
		return ret;
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_CONTINUE_CTRL,
				       AIROHA_PON_PHY_XG_CONTINUE_MASK, 0);
	if (ret)
		return ret;

	/* Release digital XG PHY reset, arm RX sync (mode=1) and status IRQs. */
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_PHY_RST_N,
				       0x3U, AIROHA_PON_PHY_XG_RST_RELEASE);
	if (ret)
		return ret;
	usleep_range(1000, 1500);

	irq_mask = AIROHA_PON_PHY_XG_INT_RX_LOS |
		   AIROHA_PON_PHY_XG_INT_RX_SYNC_OK |
		   AIROHA_PON_PHY_XG_INT_RX_LOF |
		   AIROHA_PON_PHY_XG_INT_RX_RDY;
	airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_INT_STA,
				 0xffffffffU, irq_mask);
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_INT_EN,
				       0xffffffffU, irq_mask);
	if (ret)
		return ret;
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_RX_SYNC_CTRL,
				       AIROHA_PON_PHY_XG_RX_MODE_MASK |
				       AIROHA_PON_PHY_XG_RX_SYNC_ENABLE,
				       AIROHA_PON_PHY_XG_RX_MODE_XGPON |
				       AIROHA_PON_PHY_XG_RX_SYNC_ENABLE);
	if (ret)
		return ret;

	p->pma_recal_cnt = 0;
	p->last_recal_jiffies = jiffies;
	usleep_range(1000, 2000);
	return 0;
}

static int airoha_pon_phy_apply_gepon(struct airoha_pon_phy *p,
				      enum airoha_pon_mode mode)
{
	bool is_gpon = (mode == AIROHA_PON_GPON);
	u32 gepon_cfg;
	int ret;

	/* GPON routes over HSGMII (2.488G); 1G-EPON uses USXGMII XSI + 1G PHY. */
	airoha_pon_phy_scu_prepare(p, is_gpon ? AIROHA_SCU_PON_XSI_HSGMII :
						AIROHA_SCU_PON_XSI_USXGMII);

	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_GEPON_PHYSET10,
				       AIROHA_PON_PHY_GEPON_GPON_MODE,
				       is_gpon ? AIROHA_PON_PHY_GEPON_GPON_MODE : 0);
	if (ret)
		return ret;

	gepon_cfg = p->link_cfg_valid ? p->link_cfg.gepon_xpon_setting :
		    AIROHA_PON_PHY_GEPON_XPON_SETTING_DFLT;
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_GEPON_XPON_SETTING,
				       0xffffffffU, gepon_cfg);
	if (ret)
		return ret;

	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_GEPON_PHYSET3,
				       AIROHA_PON_PHY_GEPON_PHYSET3_PLL_RST,
				       AIROHA_PON_PHY_GEPON_PHYSET3_PLL_RST);
	if (ret)
		return ret;

	ret = airoha_pon_phy_pma_bringup(p, mode);
	if (ret)
		return ret;
	usleep_range(1000, 2000);

	/*
	 * Never write GEPON_XPON_INT_EN (0x05f0) here: on AN7581 silicon that
	 * register can bus-lock without a dedicated SPI 43 handler; sync state
	 * is polled by pon_phy_sync.c instead.
	 */
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_GEPON_PHYSET3,
				       AIROHA_PON_PHY_GEPON_PHYSET3_PLL_RST, 0);
	if (ret)
		return ret;

	p->pma_recal_cnt = 0;
	p->last_recal_jiffies = jiffies;
	usleep_range(1000, 2000);
	return 0;
}

static int airoha_pon_phy_apply_mode(struct airoha_pon_phy *p,
				     enum airoha_pon_mode mode)
{
	const struct airoha_pon_phy_mode_profile *prof;
	int ret;

	if (mode >= ARRAY_SIZE(airoha_pon_phy_profiles))
		return -EINVAL;
	if (airoha_pon_phy_mode_is_xepon(mode))
		return airoha_pon_phy_apply_xepon(p, mode);
	if (airoha_pon_phy_mode_is_xg(mode))
		return airoha_pon_phy_apply_xg(p, mode);
	if (mode == AIROHA_PON_GPON || mode == AIROHA_PON_EPON_1G)
		return airoha_pon_phy_apply_gepon(p, mode);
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
		if (airoha_pon_phy_mode_is_xg(p->mode))
			airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_RX_SYNC_CTRL,
						 AIROHA_PON_PHY_XG_RX_SYNC_ENABLE, 0);
		if (airoha_pon_phy_mode_is_xepon(p->mode))
			airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_CFG,
						 0xffffffffU, AIROHA_XEPON_PCS_RX_DISABLE);
		if (airoha_pon_phy_mode_needs_pll(p->mode))
			airoha_pon_phy_pll_set(p, false);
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

static int airoha_pon_phy_do_set_link_config(
	struct airoha_pon_phy *p, const struct airoha_pon_phy_link_cfg *cfg)
{
	if (!cfg)
		return -EINVAL;
	mutex_lock(&p->lock);
	p->link_cfg = *cfg;
	p->link_cfg_valid = true;
	mutex_unlock(&p->lock);
	return 0;
}

static int airoha_pon_phy_ops_set_link_config(
	const struct airoha_pon_phy_link_cfg *cfg)
{
	struct airoha_pon_phy *p;
	int ret;

	mutex_lock(&airoha_pon_phy_global_lock);
	p = airoha_pon_phy_global;
	if (!p)
		ret = -ENODEV;
	else
		ret = airoha_pon_phy_do_set_link_config(p, cfg);
	mutex_unlock(&airoha_pon_phy_global_lock);
	return ret;
}

static int airoha_pon_phy_do_set_xg_profile(
	struct airoha_pon_phy *p, const struct airoha_pon_phy_xg_profile *prof)
{
	u32 pre_reg, del_reg, psbu, fec_bit;
	int ret;

	if (!prof || prof->index >= 4U ||
	    prof->delim_len > 8U || prof->pream_len > 8U)
		return -EINVAL;

	pre_reg = AIROHA_PON_PHY_XG_PREAMBLE_BASE +
		  prof->index * AIROHA_PON_PHY_XG_PROFILE_STRIDE;
	del_reg = AIROHA_PON_PHY_XG_DELIMITER_BASE +
		  prof->index * AIROHA_PON_PHY_XG_PROFILE_STRIDE;
	fec_bit = BIT(prof->index * 8U);
	psbu = (prof->delim_len & 0xfU) |
	       (((u32)prof->pream_len & 0xfU) << 8) |
	       ((u32)prof->repeat << 16);

	mutex_lock(&p->lock);
	ret = airoha_pon_phy_dig_write(p, pre_reg, 0xffffffffU, prof->pream[0]);
	if (!ret)
		ret = airoha_pon_phy_dig_write(p, pre_reg + 4U, 0xffffffffU,
					       prof->pream[1]);
	if (!ret)
		ret = airoha_pon_phy_dig_write(p, del_reg, 0xffffffffU,
					       prof->delim[0]);
	if (!ret)
		ret = airoha_pon_phy_dig_write(p, del_reg + 4U, 0xffffffffU,
					       prof->delim[1]);
	if (!ret)
		ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_TX_FEC_EN_CTRL,
					       fec_bit,
					       prof->fec_en ? fec_bit : 0U);
	if (!ret)
		ret = airoha_pon_phy_dig_write(
			p, AIROHA_PON_PHY_XG_PSBU_INFO_BASE +
			   prof->index * AIROHA_PON_PHY_XG_PSBU_STRIDE,
			0xffffffffU, psbu);
	mutex_unlock(&p->lock);
	return ret;
}

static int airoha_pon_phy_ops_set_xg_profile(
	const struct airoha_pon_phy_xg_profile *prof)
{
	struct airoha_pon_phy *p;
	int ret;

	mutex_lock(&airoha_pon_phy_global_lock);
	p = airoha_pon_phy_global;
	if (!p)
		ret = -ENODEV;
	else
		ret = airoha_pon_phy_do_set_xg_profile(p, prof);
	mutex_unlock(&airoha_pon_phy_global_lock);
	return ret;
}

static int airoha_pon_phy_ops_set_gpon_overhead(u32 preamble, u32 delimiter,
						u32 ext_preamble)
{
	struct airoha_pon_phy *p;
	int ret;

	mutex_lock(&airoha_pon_phy_global_lock);
	p = airoha_pon_phy_global;
	if (!p) {
		ret = -ENODEV;
	} else {
		mutex_lock(&p->lock);
		ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_GEPON_GPON_PREAMBLE,
					       0xffffffffU, preamble);
		if (!ret)
			ret = airoha_pon_phy_dig_write(
				p, AIROHA_PON_PHY_GEPON_GPON_DELIMITER,
				0xffffffffU, delimiter);
		if (!ret)
			ret = airoha_pon_phy_dig_write(
				p, AIROHA_PON_PHY_GEPON_GPON_EXT_PREAMBLE,
				0xffffffffU, ext_preamble);
		mutex_unlock(&p->lock);
	}
	mutex_unlock(&airoha_pon_phy_global_lock);
	return ret;
}

static bool airoha_pon_phy_ops_is_xg_phya_ready(void)
{
	struct airoha_pon_phy *p;
	u32 sta = 0, sync = 0;
	bool ready = false;

	mutex_lock(&airoha_pon_phy_global_lock);
	p = airoha_pon_phy_global;
	if (p) {
		mutex_lock(&p->lock);
		if (!airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XG_PHY_STA, &sta) &&
		    !airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XG_DBG_RX_SYNC_ST, &sync))
			ready = !!(sta & AIROHA_PON_PHY_XG_PHYA_READY) &&
				((sync & AIROHA_PON_PHY_XG_SYNC_STATE_MASK) ==
				 AIROHA_PON_PHY_XG_SYNC_STATE_IN);
		mutex_unlock(&p->lock);
	}
	mutex_unlock(&airoha_pon_phy_global_lock);
	return ready;
}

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
	.set_link_config = airoha_pon_phy_ops_set_link_config,
	.set_xg_profile = airoha_pon_phy_ops_set_xg_profile,
	.set_gpon_overhead = airoha_pon_phy_ops_set_gpon_overhead,
	.is_xg_phya_ready = airoha_pon_phy_ops_is_xg_phya_ready,
	.start_sync = airoha_pon_phy_ops_start_sync,
	.burst_calibrate = airoha_pon_phy_ops_burst_cal,
	.get_status = airoha_pon_phy_ops_get_status,
};

const struct airoha_pon_phy_ops *airoha_pon_phy_get_ops(void)
{
	return &airoha_pon_phy_ops;
}
EXPORT_SYMBOL_GPL(airoha_pon_phy_get_ops);

static ssize_t status_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct airoha_pon_phy *p = dev_get_drvdata(dev);
	u32 pcs_sync = 0, pcs_sfp = 0, pcs_rx = 0, pcs_tx = 0, pcs_irq = 0;
	u32 pcs_ok_cnt = 0, pcs_loss_cnt = 0, pcs_fec_err = 0, pcs_dec_err = 0;
	u32 pcs_rx_sof = 0, pcs_rx_eof = 0, pcs_all_cdwd = 0;
	u32 pcs_corr = 0, pcs_uncorr = 0, pcs_rx_info = 0;
	u32 pcs_tx_sof = 0, pcs_tx_eof = 0, pcs_gb_sof = 0, pcs_gb_eof = 0;
	u32 tx1g_set3 = 0, tx1g_sts = 0, tx1g_ctl = 0, tx1g_frm = 0, tx1g_bst = 0, tx1g_sta = 0;
	u32 pma_s0 = 0, pma_s1 = 0, pma_freq = 0, pma_rst = 0;
	u32 pma_tdc0 = 0, pma_tdc_ro4 = 0, pma_xsta = 0, pma_ista0 = 0;
	u32 pma_mode1 = 0, pma_lcpll = 0, pma_rx2a1 = 0, pma_rx2a2 = 0, pma_rx2a3 = 0;
	u32 pma_fifo_ck = 0, pma_pll_freq = 0, pma_dbg5 = 0, pma_dbg9 = 0, pma_dbg10 = 0;
	u32 pma_txf0 = 0, pma_txf1 = 0, pma_txf2 = 0, pma_ckset = 0;
	u32 pma_txdly = 0, pma_sdsta = 0, pma_firc0 = 0, pma_firc1 = 0, pma_txr = 0;
	u32 ana_jcpll = 0, ana_txpll = 0, ana_oscal = 0;
	u32 scu_wan = 0, scu_sstr = 0, scu_rst2 = 0, scu_rst1 = 0, scu_pbus = 0;
	u32 cscu_iomux3 = 0, cscu_fgpio32 = 0;
	ssize_t n;

	mutex_lock(&p->lock);
	airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_RX_SYNC_STATUS, &pcs_sync);
	airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_SFP_STATUS, &pcs_sfp);
	airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_RX_CTRL_CFG, &pcs_rx);
	airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_TX_CTRL_CFG, &pcs_tx);
	airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_INT_STATUS, &pcs_irq);
	airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_RX_SYNC_OK_CNT, &pcs_ok_cnt);
	airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_RX_SYNC_LOSS_CNT, &pcs_loss_cnt);
	airoha_pon_phy_dig_read(p, 0x1048U, &pcs_dec_err);
	airoha_pon_phy_dig_read(p, 0x104cU, &pcs_fec_err);
	airoha_pon_phy_dig_read(p, 0x1054U, &pcs_rx_sof);
	airoha_pon_phy_dig_read(p, 0x1058U, &pcs_rx_eof);
	airoha_pon_phy_dig_read(p, 0x105cU, &pcs_tx_sof);
	airoha_pon_phy_dig_read(p, 0x1060U, &pcs_tx_eof);
	airoha_pon_phy_dig_read(p, 0x1064U, &pcs_gb_sof);
	airoha_pon_phy_dig_read(p, 0x1068U, &pcs_gb_eof);
	airoha_pon_phy_dig_read(p, 0x1294U, &pcs_all_cdwd);
	airoha_pon_phy_dig_read(p, 0x129cU, &pcs_corr);
	airoha_pon_phy_dig_read(p, 0x12a0U, &pcs_uncorr);
	airoha_pon_phy_dig_read(p, 0x12b0U, &pcs_rx_info);
	if (airoha_pon_phy_mode_is_xepon(p->mode)) {
		u32 trig = 0;

		airoha_pon_phy_dig_read(p, 0x1608U, &tx1g_set3);
		airoha_pon_phy_dig_read(p, 0x190cU, &tx1g_sts);
		airoha_pon_phy_dig_read(p, 0x1910U, &tx1g_ctl);
		if (!airoha_pon_phy_dig_read(p, 0x1924U, &trig))
			airoha_pon_phy_dig_write(p, 0x1924U, BIT(3), BIT(3));
		airoha_pon_phy_dig_read(p, 0x1934U, &tx1g_frm);
		airoha_pon_phy_dig_read(p, 0x1938U, &tx1g_bst);
		airoha_pon_phy_dig_read(p, 0x1ae0U, &tx1g_sta);
	}
	if (p->pon_pma) {
		u32 dbg0 = readl(p->pon_pma + 0x20cU);

		writel(dbg0 & ~BIT(24), p->pon_pma + 0x20cU);
		udelay(5);
		writel(dbg0 | BIT(24), p->pon_pma + 0x20cU);

		pma_tdc0 = readl(p->pon_pma + 0x010U);
		pma_tdc_ro4 = readl(p->pon_pma + 0x05cU);
		pma_dbg5 = readl(p->pon_pma + 0x248U);
		pma_dbg9 = readl(p->pon_pma + 0x258U);
		pma_dbg10 = readl(p->pon_pma + 0x25cU);
		pma_s0 = readl(p->pon_pma + 0x270U);
		pma_s1 = readl(p->pon_pma + 0x274U);
		pma_xsta = readl(p->pon_pma + 0x27cU);
		pma_ista0 = readl(p->pon_pma + 0x288U);
		pma_txf0 = readl(p->pon_pma + 0x400U);
		pma_txf1 = readl(p->pon_pma + 0x404U);
		pma_txf2 = readl(p->pon_pma + 0x408U);
		pma_mode1 = readl(p->pon_pma + 0x414U);
		pma_lcpll = readl(p->pon_pma + 0x420U);
		pma_rx2a1 = readl(p->pon_pma + 0x424U);
		pma_rx2a2 = readl(p->pon_pma + 0x428U);
		pma_rx2a3 = readl(p->pon_pma + 0x42cU);
		pma_ckset = readl(p->pon_pma + 0x450U);
		pma_rst = readl(p->pon_pma + 0x460U);
		pma_txdly = readl(p->pon_pma + 0x468U);
		pma_sdsta = readl(p->pon_pma + 0x488U);
		pma_freq = readl(p->pon_pma + 0x530U);
		pma_pll_freq = readl(p->pon_pma + 0x534U);
		pma_txr = readl(p->pon_pma + 0x580U);
		pma_fifo_ck = readl(p->pon_pma + 0x59cU);
		pma_firc0 = readl(p->pon_pma + 0x778U);
		pma_firc1 = readl(p->pon_pma + 0x780U);
	}
	if (p->pon_ana) {
		ana_jcpll = readl(p->pon_ana + 0x0acU);
		ana_txpll = readl(p->pon_ana + 0x0b0U);
		ana_oscal = readl(p->pon_ana + 0x15cU);
	}
	if (p->scu) {
		scu_wan = readl(p->scu + AIROHA_SCU_WAN_CONF_REG);
		scu_sstr = readl(p->scu + AIROHA_SCU_SSTR_REG);
		scu_rst2 = readl(p->scu + AIROHA_SCU_RST_CTRL2_REG);
		scu_rst1 = readl(p->scu + AIROHA_SCU_RST_CTRL1_REG);
		scu_pbus = readl(p->scu + AIROHA_SCU_PBUS_CTRL_REG);
	}
	if (p->chip_scu) {
		cscu_iomux3 = readl(p->chip_scu + 0x21cU);
		cscu_fgpio32 = readl(p->chip_scu + 0x22cU);
	}
	n = sysfs_emit(buf,
		       "soc=%s pdidr=0x%x mode=%u state=%u synced=%d los=%d retries=%u err=%d\n"
		       "pma: leq_gain=%u leq_peak=%u eye_fom=%u recal=%u s0=0x%08x s1=0x%08x rst=0x%08x freq=0x%08x\n"
		       "pma_ro: xsta=0x%08x ista0=0x%08x mode1=0x%08x lcpll=0x%08x fifo_ck=0x%08x pll_freq=0x%08x\n"
		       "pma_tx: f0=0x%08x f1=0x%08x f2=0x%08x ckset=0x%08x txdly=0x%08x sdsta=0x%08x firc0=0x%08x firc1=0x%08x txr=0x%08x\n"
		       "pma_rx: tdc0=0x%08x tdc_ro4=0x%08x rx2a1=0x%08x rx2a2=0x%08x rx2a3=0x%08x\n"
		       "pma_eye: dbg5=0x%08x dbg9=0x%08x dbg10=0x%08x ana_jc=0x%08x ana_tx=0x%08x ana_os=0x%08x\n"
		       "pcs: sync=0x%08x sfp=0x%08x rx_ctrl=0x%08x tx_ctrl=0x%08x irq=0x%08x rx_info=0x%08x\n"
		       "pcs_cnt: sync_ok=%u sync_loss=%u dec_err=%u fec_err=%u sof=%u eof=%u cdwd=%u corr=%u uncorr=%u\n"
		       "pcs_tx: mac_sof=%u mac_eof=%u gb_sof=%u gb_eof=%u\n"
		       "tx1g: set3=0x%08x sts=0x%08x ctl=0x%08x frm=%u bst=%u sta=0x%08x\n"
		       "scu: wan=0x%08x sstr=0x%08x rst2=0x%08x rst1=0x%08x pbus=0x%08x iomux3=0x%08x fgpio32=0x%08x link_cfg=%d\n",
		       p->soc->name, p->pdidr, p->mode, p->state,
		       p->synced ? 1 : 0, p->los ? 1 : 0,
		       p->sync_retries, p->last_error,
		       p->pma_leq_gain, p->pma_leq_peaking,
		       p->pma_eye_fom, p->pma_recal_cnt,
		       pma_s0, pma_s1, pma_rst, pma_freq,
		       pma_xsta, pma_ista0, pma_mode1, pma_lcpll, pma_fifo_ck, pma_pll_freq,
		       pma_txf0, pma_txf1, pma_txf2, pma_ckset, pma_txdly, pma_sdsta,
		       pma_firc0, pma_firc1, pma_txr,
		       pma_tdc0, pma_tdc_ro4, pma_rx2a1, pma_rx2a2, pma_rx2a3,
		       pma_dbg5, pma_dbg9, pma_dbg10, ana_jcpll, ana_txpll, ana_oscal,
		       pcs_sync, pcs_sfp, pcs_rx, pcs_tx, pcs_irq, pcs_rx_info,
		       pcs_ok_cnt, pcs_loss_cnt, pcs_dec_err, pcs_fec_err,
		       pcs_rx_sof, pcs_rx_eof, pcs_all_cdwd, pcs_corr, pcs_uncorr,
		       pcs_tx_sof, pcs_tx_eof, pcs_gb_sof, pcs_gb_eof,
		       tx1g_set3, tx1g_sts, tx1g_ctl, tx1g_frm, tx1g_bst, tx1g_sta,
		       scu_wan, scu_sstr, scu_rst2, scu_rst1, scu_pbus,
		       cscu_iomux3, cscu_fgpio32,
		       p->link_cfg_valid ? 1 : 0);
	mutex_unlock(&p->lock);
	return n;
}

static DEVICE_ATTR_RO(status);

static struct attribute *airoha_pon_phy_attrs[] = {
	&dev_attr_status.attr,
	NULL,
};

static const struct attribute_group airoha_pon_phy_group = {
	.attrs = airoha_pon_phy_attrs,
};

static int airoha_pon_phy_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct airoha_pon_phy_soc *soc;
	struct airoha_pon_phy *p;
	struct resource *res;
	unsigned long dig_base;
	int ret;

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
	p->scu = devm_ioremap(dev, AIROHA_SCU_BASE, 0x1000);
	p->chip_scu = devm_ioremap(dev, 0x1fa20000UL, 0x1000);
	if (!p->pon_ana || !p->pon_pma || !p->scu) {
		dev_err(dev, "failed to map PON ANA/PMA/SCU pages\n");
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
	ret = devm_device_add_group(dev, &airoha_pon_phy_group);
	if (ret)
		dev_warn(dev, "failed to register PON PHY sysfs group (%d)\n", ret);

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
