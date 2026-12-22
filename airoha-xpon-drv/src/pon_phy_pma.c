// SPDX-License-Identifier: GPL-2.0-only
/*
 * Clean-room AN7581 PON SerDes (PON ANA 0x1fa8a000 / PON PMA 0x1fa8b000)
 * initialization, CDR calibration, and 10G LEQ eye-opening scan.
 *
 * Implements the hardware clock, PLL, TX/RX rate, offset calibration, PI/PDOS/
 * FEOS/SDCAL calibration, LEQ eye optimization, and TDC bringup sequence for
 * 10G-EPON (asymmetric 10G/1.25G and symmetric 10G/10G) and XG(S)-PON modes.
 */
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/types.h>

#include "airoha_pon_phy.h"

/* SCU offsets (relative to 0x1fb00000). */
#define AN7581_SCU_PDIDR			0x005cU
#define AN7581_SCU_PBUS_CTRL			0x092cU
#define   AN7581_SCU_PHY_PBUS_DISABLE		BIT(2)

/* PON ANA register offsets (relative to 0x1fa8a000). */
#define ANA_CMN_EN				0x0000U
#define ANA_JCPLL_IB_EXT_EN			0x0004U
#define ANA_JCPLL_LPF_BR			0x0008U
#define ANA_JCPLL_LPF_BWC			0x000cU
#define ANA_JCPLL_KBAND_KFC			0x0010U
#define ANA_JCPLL_MMD_PREDIV			0x0014U
#define ANA_JCPLL_RST_DLY			0x001cU
#define ANA_JCPLL_SDM_IFM			0x0020U
#define ANA_JCPLL_SDM_HREN			0x0024U
#define ANA_JCPLL_TCL_CMP_EN			0x0028U
#define ANA_JCPLL_VCODIV			0x002cU
#define ANA_JCPLL_VCO_TCLVAR			0x0030U
#define ANA_JCPLL_SSC_TRI_EN			0x0034U
#define ANA_JCPLL_SSC_DELTA			0x0038U
#define ANA_JCPLL_SPARE_H			0x0048U
#define ANA_JCPLL_FREQ_MEAS_EN			0x004cU
#define ANA_TXPLL_CHP_IBIAS			0x0050U
#define ANA_TXPLL_LPF_BP			0x0054U
#define ANA_TXPLL_KBAND_CODE			0x0058U
#define ANA_TXPLL_KBAND_KS			0x005cU
#define ANA_TXPLL_PHY_CK1_EN			0x0060U
#define ANA_TXPLL_REFIN_INT			0x0064U
#define ANA_TXPLL_SDM_DI_EN			0x0068U
#define ANA_TXPLL_SDM_ORD			0x006cU
#define ANA_TXPLL_TCL_AMP_GAIN			0x0070U
#define ANA_TXPLL_TCL_LPF_EN			0x0074U
#define ANA_TXPLL_VCO_HALFLSB			0x0078U
#define ANA_TXPLL_SSC_EN			0x007cU
#define ANA_TXPLL_SSC_DELTA1			0x0080U
#define ANA_TXPLL_SSC_PERIOD			0x0084U
#define ANA_TXPLL_VTP_EN			0x0088U
#define ANA_TXPLL_TCL_KBAND_VREF		0x0094U
#define ANA_PLL_MONCLK_SEL			0x00a0U
#define ANA_TDC_TXCK_SEL			0x00a4U
#define ANA_TDC_SYNC_CK_SEL			0x00a8U
#define ANA_TX_SER_LOADSEL			0x00b4U
#define ANA_TX_TXLBRX_EN			0x00c0U
#define ANA_TX_CKLDO_EN				0x00c4U
#define ANA_TX_MULTLANE_EN			0x00c8U
#define ANA_RX_BUSBIT_SEL			0x00ccU
#define ANA_RX_REV_0				0x00d4U
#define ANA_RX_PHYCK_DIV			0x00d8U
#define ANA_CDR_PD_PICAL_INV			0x00dcU
#define ANA_CDR_LPF_BOT_LIM			0x00e0U
#define ANA_CDR_LPF_RATIO			0x00e8U
#define ANA_CDR_PR_INJ_MODE			0x00f4U
#define ANA_CDR_PR_BETA_DAC			0x00f8U
#define ANA_CDR_PR_VREG_IBAND			0x00fcU
#define ANA_CDR_PR_CKREF_DIV			0x0100U
#define ANA_CDR_PR_TDC_REF_SEL			0x0108U
#define ANA_CDR_PR_MONPR_EN			0x010cU
#define ANA_RX_DAC_RANGE			0x0110U
#define ANA_RX_SIGDET_NOVTH			0x0114U
#define ANA_RX_FE_EQ_HZEN			0x0118U
#define ANA_RX_FE_VCM_PWDB			0x011cU
#define ANA_RX_OSCAL_WNDW			0x0120U
#define ANA_AEQ_CFORCE				0x013cU
#define ANA_RX_FE_PEAK_MSB			0x0144U
#define ANA_RX_DAC_D1_BYPASS			0x0148U

/* PON PMA register offsets (relative to 0x1fa8b000). */
#define PMA_LCPLL_PWCTL_0			0x0000U
#define PMA_LCPLL_PWCTL_1			0x0004U
#define PMA_LCPLL_TDC_PW_0			0x0010U
#define PMA_LCPLL_TDC_PW_5			0x0024U
#define PMA_LCPLL_TDC_FLT_0			0x0028U
#define PMA_LCPLL_TDC_FLT_1			0x002cU
#define PMA_LCPLL_TDC_FLT_3			0x0034U
#define PMA_LCPLL_TDC_FLT_5			0x003cU
#define PMA_LCPLL_TDC_FLT_6			0x0040U
#define PMA_LCPLL_TDC_PCW_1			0x0048U
#define PMA_LCPLL_TDC_PCW_2			0x004cU
#define PMA_EYE_INDEX_0				0x0068U
#define PMA_EYE_INDEX_1				0x006cU
#define PMA_EYE_INDEX_2				0x0070U
#define PMA_EYE_INDEX_3				0x0074U
#define PMA_EYE_OPEN_0				0x0078U
#define PMA_EYE_OPEN_1				0x007cU
#define PMA_EYE_CNT_0				0x0080U
#define PMA_EYE_CNT_1				0x0084U
#define PMA_EYE_CNT_2				0x0088U
#define PMA_RX_SEQ_CTRL_0			0x008cU
#define PMA_RX_SEQ_CTRL_1			0x0090U
#define PMA_RX_SEQ_CTRL_2			0x0094U
#define PMA_RX_SEQ_CTRL_3			0x0098U
#define PMA_RX_SEQ_CTRL_4			0x009cU
#define PMA_RX_SEQ_CTRL_5			0x0100U
#define PMA_RX_SEQ_CTRL_6			0x0104U
#define PMA_RX_SEQ_DISB_0			0x0108U
#define PMA_RX_SEQ_DISB_1			0x010cU
#define PMA_RX_SEQ_FORCE_0			0x0110U
#define PMA_RX_SEQ_FORCE_1			0x0114U
#define PMA_PHY_EQ_CTRL_0			0x0118U
#define PMA_PHY_EQ_CTRL_1			0x011cU
#define PMA_PHY_EQ_CTRL_2			0x0120U
#define PMA_SS_RX_FEOS				0x0144U
#define PMA_SS_RX_BLWC				0x0148U
#define PMA_SS_RX_FREQ_DET_1			0x014cU
#define PMA_SS_RX_FREQ_DET_2			0x0150U
#define PMA_SS_RX_FREQ_DET_3			0x0154U
#define PMA_SS_RX_FREQ_DET_4			0x0158U
#define PMA_SS_RX_PI_CAL			0x015cU
#define PMA_SS_RX_CAL_1				0x0160U
#define PMA_SS_RX_CAL_2				0x0164U
#define PMA_SS_RX_FLL_0				0x0170U
#define PMA_SS_RX_FLL_1				0x0174U
#define PMA_SS_RX_FLL_2				0x0178U
#define PMA_SS_RX_FLL_3				0x017cU
#define PMA_SS_RX_FLL_5				0x0184U
#define PMA_SS_RX_FLL_6				0x0188U
#define PMA_SS_RX_FLL_B				0x019cU
#define PMA_RX_PDOS_CTRL_0			0x0200U
#define PMA_RX_RESET_0				0x0204U
#define PMA_RX_RESET_1				0x0208U
#define PMA_RX_DEBUG_0				0x020cU
#define PMA_BIST_CTRL				0x0210U
#define PMA_BIST_ALIGN_PAT			0x0214U
#define PMA_BIST_POLLUTION			0x0220U
#define PMA_BIST_PRBS_SEED			0x0224U
#define PMA_BIST_PRBS_FAIL_TH			0x0230U
#define PMA_RX_TORGS_DBG_2			0x023cU
#define PMA_RX_TORGS_DBG_5			0x0248U
#define PMA_RX_TORGS_DBG_9			0x0258U
#define PMA_RX_TORGS_DBG_10			0x025cU
#define PMA_SS_TX_RST_B				0x0260U
#define PMA_SS_TX_CALIB_0			0x0264U
#define PMA_SS_TX_CALIB_1			0x0268U
#define PMA_XPON_SETTING_0			0x0270U
#define PMA_XPON_SETTING_1			0x0274U
#define PMA_XPON_INT_STA_0			0x0288U
#define PMA_RX_TORGS_DBG_11			0x0290U
#define PMA_RX_FORCE_MODE_0			0x0294U
#define PMA_RX_DISB_MODE_0			0x0300U
#define PMA_RX_DISB_MODE_1			0x0304U
#define PMA_RX_DISB_MODE_2			0x0308U
#define PMA_RX_FORCE_MODE_3			0x030cU
#define PMA_RX_FORCE_MODE_6			0x0318U
#define PMA_RX_DISB_MODE_3			0x031cU
#define PMA_RX_DISB_MODE_4			0x0320U
#define PMA_RX_DISB_MODE_5			0x0324U
#define PMA_RX_FORCE_MODE_7			0x0328U
#define PMA_RX_FORCE_MODE_8			0x032cU
#define PMA_RX_FORCE_MODE_9			0x0330U
#define PMA_RX_DISB_MODE_6			0x0334U
#define PMA_RX_DISB_MODE_7			0x0338U
#define PMA_RX_DISB_MODE_8			0x033cU
#define PMA_SS_BIST_1				0x0344U
#define PMA_SS_DA_PWDB_0			0x034cU
#define PMA_SS_DA_PWDB_1			0x0350U
#define PMA_ADD_DIG_RSV_0			0x0360U
#define PMA_RX_RESERVED_1			0x0374U
#define PMA_ADD_RX_SYS_EN_0			0x038cU
#define PMA_PLL_TDC_FREQDET_0			0x0390U
#define PMA_PLL_TDC_FREQDET_1			0x0394U
#define PMA_PLL_TDC_FREQDET_3			0x039cU
#define PMA_ADD_CLKPATH_RST_0			0x0410U
#define PMA_ADD_XPON_MODE_1			0x0414U
#define PMA_PON_TX_CNT_0			0x0440U
#define PMA_PON_TX_CNT_1			0x0444U
#define PMA_PON_TX_CNT_2			0x0448U
#define PMA_SW_RST_SET				0x0460U
#define PMA_TX_DLY_CTRL				0x0468U
#define PMA_RX_EXTRAL_CTRL			0x048cU
#define PMA_RO_RX_FREQDET			0x0530U
#define PMA_XPON_TX_RATE_CTRL			0x0580U
#define PMA_MD32_MEM_CLK_CTRL			0x060cU
#define PMA_FORCE_JCPLL_SCAN			0x0768U
#define PMA_FORCE_AEQ_SPEED			0x076cU
#define PMA_FORCE_TX_FIR_C0B			0x0778U
#define PMA_FORCE_TX_TERM_SEL			0x077cU
#define PMA_FORCE_TX_FIR_C1			0x0780U
#define PMA_FORCE_TX_RATE_CTRL			0x0784U
#define PMA_FORCE_CDR_PR_FLL			0x0790U
#define PMA_FORCE_CDR_PR_IDAC			0x0794U
#define PMA_FORCE_TXPLL_SDM_PCW			0x0798U
#define PMA_FORCE_RX_FE_VOS			0x079cU
#define PMA_FORCE_JCPLL_SDM_PCW			0x0800U
#define PMA_FORCE_AEQ_EN			0x0808U
#define PMA_FORCE_AEQ_BYPASS			0x080cU
#define PMA_FORCE_AEQ_RSTB			0x0814U
#define PMA_FORCE_CDR_LCK2DATA			0x0818U
#define PMA_FORCE_CDR_PD_PWDB			0x081cU
#define PMA_FORCE_CDR_PR_LPF			0x0820U
#define PMA_FORCE_CDR_PR_PIEYE			0x0824U
#define PMA_FORCE_JCPLL_CKOUT			0x0828U
#define PMA_FORCE_JCPLL_SCAN_RST		0x083cU
#define PMA_FORCE_RX_OSCAL_EN			0x0840U
#define PMA_FORCE_RX_SCAN_RST_B			0x084cU
#define PMA_FORCE_TXPLL_CKOUT			0x0854U
#define PMA_FORCE_TXPLL_KBAND_LD		0x0858U
#define PMA_FORCE_TXPLL_PCW_CHG			0x0864U
#define PMA_FORCE_TX_ACJTAG_EN			0x0874U
#define PMA_SCAN_MODE				0x0884U
#define PMA_FORCE_RX_FE_GAIN			0x088cU
#define PMA_FORCE_RX_FE_PWDB			0x0894U
#define PMA_FORCE_RX_SDCAL_EN			0x0898U
#define PMA_ADD_DIG_RSV_12			0x08b8U
#define PMA_ADD_DIG_RSV_47			0x0958U

#define PMA_LCPLL_A_TDC_DEFAULT			0x05U
#define PMA_RX_IMP_DEFAULT			0x02U
#define PMA_TX_IMP_DEFAULT			0x01U
#define PMA_TX_FIR_LOW_RATE			0x00080000U
#define PMA_TX_FIR_HIGH_RATE			0x000e0400U
#define PMA_PRBS31_ALIGN_PAT			0x8ff1fd53U
#define PMA_PRBS31_PAT_SEL			0x05U

struct an7581_pma_mode_cfg {
	u8 txpll_rate;		/* 10 = 10.3125G, 9 = 9.95328G */
	u8 ana_rate;		/* 10 / 9 / 1 */
	u8 tx_ckin_div;		/* 1=/8.25, 3=/4, 5=/1 */
	u8 tx_bus_rate;		/* 0=8b, 1=10b, 2=16b */
	u8 tx_dly_fine;
	u8 tx_dly_coarse;
	bool set_tx_dly_coarse;
	u16 fm_end;
	u16 fm_beg;
	u16 pr_fl_target;
	u8 fe_gain_init;
	u16 rx_rev0;
	bool is_xg;
	bool high_rate_tx;
};

static inline void reg_bits_wr(void __iomem *base, u32 off, u8 hi, u8 lo, u32 val)
{
	u32 mask = GENMASK(hi, lo);
	u32 cur = readl(base + off);

	writel((cur & ~mask) | ((val << lo) & mask), base + off);
}

static inline u32 reg_bits_rd(void __iomem *base, u32 off, u8 hi, u8 lo)
{
	u32 mask = GENMASK(hi, lo);

	return (readl(base + off) & mask) >> lo;
}

static const struct an7581_pma_mode_cfg *
an7581_pma_mode_lookup(enum airoha_pon_mode mode)
{
	static const struct an7581_pma_mode_cfg xepon_asy = {
		.txpll_rate = 10,
		.ana_rate = 1,
		.tx_ckin_div = 1,
		.tx_bus_rate = 1,
		.tx_dly_fine = 0x06,
		.tx_dly_coarse = 0x02,
		.set_tx_dly_coarse = true,
		.fm_end = 0x9f43,
		.fm_beg = 0x9e7a,
		.pr_fl_target = 0x9edf,
		.fe_gain_init = 3,
		.rx_rev0 = 0x18b0,
		.is_xg = false,
		.high_rate_tx = false,
	};
	static const struct an7581_pma_mode_cfg xepon_sym = {
		.txpll_rate = 10,
		.ana_rate = 10,
		.tx_ckin_div = 5,
		.tx_bus_rate = 2,
		.tx_dly_fine = 0x30,
		.tx_dly_coarse = 0x0d,
		.set_tx_dly_coarse = true,
		.fm_end = 0x9f43,
		.fm_beg = 0x9e7a,
		.pr_fl_target = 0x9edf,
		.fe_gain_init = 1,
		.rx_rev0 = 0x1030,
		.is_xg = false,
		.high_rate_tx = true,
	};
	static const struct an7581_pma_mode_cfg xgpon_asy = {
		.txpll_rate = 9,
		.ana_rate = 1,
		.tx_ckin_div = 3,
		.tx_bus_rate = 0,
		.tx_dly_fine = 0x08,
		.tx_dly_coarse = 0,
		.set_tx_dly_coarse = false,
		.fm_end = 0xa4ff,
		.fm_beg = 0xa436,
		.pr_fl_target = 0xa49a,
		.fe_gain_init = 1,
		.rx_rev0 = 0x1030,
		.is_xg = true,
		.high_rate_tx = false,
	};
	static const struct an7581_pma_mode_cfg xgspon_sym = {
		.txpll_rate = 9,
		.ana_rate = 9,
		.tx_ckin_div = 5,
		.tx_bus_rate = 2,
		.tx_dly_fine = 0x30,
		.tx_dly_coarse = 0x0d,
		.set_tx_dly_coarse = true,
		.fm_end = 0xa4ff,
		.fm_beg = 0xa436,
		.pr_fl_target = 0xa49a,
		.fe_gain_init = 1,
		.rx_rev0 = 0x1030,
		.is_xg = true,
		.high_rate_tx = true,
	};

	switch (mode) {
	case AIROHA_PON_10GEPON_ASY:
		return &xepon_asy;
	case AIROHA_PON_10GEPON_SYM:
		return &xepon_sym;
	case AIROHA_PON_XGPON:
		return &xgpon_asy;
	case AIROHA_PON_XGSPON:
		return &xgspon_sym;
	default:
		return NULL;
	}
}

static u32 an7581_read_pdidr(struct airoha_pon_phy *p)
{
	if (!p->scu)
		return 0;
	return readl(p->scu + AN7581_SCU_PDIDR) & 0xffffU;
}

static void pma_dig_reset_hold(struct airoha_pon_phy *p)
{
	reg_bits_wr(p->pon_pma, PMA_SW_RST_SET, 6, 0, 0);
}

static void pma_dig_ref_release(struct airoha_pon_phy *p)
{
	reg_bits_wr(p->pon_pma, PMA_SW_RST_SET, 5, 5, 1);
	udelay(100);
}

static void pma_dig_reset_release(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	/*
	 * Pulse SW_RST_SET[11:0] (PON + XFI/HSG PCS/PMA/FIFO resets) while
	 * preserving XFI MAC reset bits [17:16] and keeping LCPLL enabled.
	 */
	reg_bits_wr(pma, PMA_LCPLL_PWCTL_0, 24, 24, 1);
	udelay(100);
	reg_bits_wr(pma, PMA_SW_RST_SET, 11, 0, 0);
	udelay(10);
	reg_bits_wr(pma, PMA_SW_RST_SET, 11, 0, 0xfffU);
}

static void pma_cfg_txpll(struct airoha_pon_phy *p, u8 rate)
{
	void __iomem *pma = p->pon_pma;
	u32 pcw_sdm, pcw_ncpo;

	reg_bits_wr(pma, PMA_FORCE_CDR_PR_IDAC, 24, 24, 1);
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_3, 8, 8, 1);

	if (rate == 10) {
		pcw_sdm = 0x08400000U;
		pcw_ncpo = 0x10800000U;
	} else {
		pcw_sdm = 0x07f66e86U;
		pcw_ncpo = 0x0fecdd0cU;
	}

	reg_bits_wr(pma, PMA_FORCE_TXPLL_SDM_PCW, 30, 0, pcw_sdm);
	reg_bits_wr(pma, PMA_LCPLL_TDC_PCW_1, 30, 0, pcw_ncpo);
	reg_bits_wr(pma, PMA_LCPLL_TDC_PCW_2, 30, 0, pcw_ncpo);
}

static void pma_cfg_tx(struct airoha_pon_phy *p,
		       const struct an7581_pma_mode_cfg *cfg)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(ana, ANA_TX_CKLDO_EN, 24, 24, 1);
	reg_bits_wr(ana, ANA_TX_CKLDO_EN, 0, 0, 1);
	reg_bits_wr(ana, ANA_CMN_EN, 0, 0, 1);
	reg_bits_wr(ana, ANA_CMN_EN, 18, 16, 4);
	reg_bits_wr(ana, ANA_CMN_EN, 13, 8, 1);

	reg_bits_wr(pma, PMA_FORCE_TX_ACJTAG_EN, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_ACJTAG_EN, 16, 16, 1);

	reg_bits_wr(pma, PMA_FORCE_TX_TERM_SEL, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_TERM_SEL, 19, 16, cfg->tx_ckin_div);

	reg_bits_wr(pma, PMA_FORCE_TX_RATE_CTRL, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_RATE_CTRL, 1, 0, cfg->tx_bus_rate);
	reg_bits_wr(pma, PMA_XPON_TX_RATE_CTRL, 1, 0, cfg->tx_bus_rate);
	reg_bits_wr(pma, PMA_TX_DLY_CTRL, 6, 0, cfg->tx_dly_fine);
	if (cfg->set_tx_dly_coarse)
		reg_bits_wr(pma, PMA_TX_DLY_CTRL, 14, 8, cfg->tx_dly_coarse);
}

static void pma_cfg_rx_10g(struct airoha_pon_phy *p)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(ana, ANA_RX_REV_0, 31, 16, 0xcccbU);

	reg_bits_wr(ana, ANA_RX_FE_PEAK_MSB, 24, 24, 1);
	reg_bits_wr(ana, ANA_RX_DAC_D1_BYPASS, 0, 0, 1);
	reg_bits_wr(ana, ANA_RX_DAC_D1_BYPASS, 8, 8, 1);
	reg_bits_wr(ana, ANA_RX_DAC_D1_BYPASS, 16, 16, 1);
	reg_bits_wr(ana, ANA_RX_DAC_D1_BYPASS, 24, 24, 1);

	reg_bits_wr(ana, ANA_AEQ_CFORCE, 19, 8, 0x200U);
	reg_bits_wr(ana, ANA_RX_OSCAL_WNDW, 17, 8, 0x3ffU);

	reg_bits_wr(ana, ANA_CDR_PD_PICAL_INV, 8, 0, 0);

	reg_bits_wr(pma, PMA_FORCE_AEQ_BYPASS, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_AEQ_BYPASS, 16, 16, 0);

	reg_bits_wr(pma, PMA_FORCE_AEQ_RSTB, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_AEQ_RSTB, 16, 16, 1);

	reg_bits_wr(ana, ANA_CDR_PR_MONPR_EN, 28, 24, 0);
	reg_bits_wr(ana, ANA_RX_PHYCK_DIV, 9, 8, 1);

	/* Silicon FEOS enable bits for AN7581 PON PMA. */
	reg_bits_wr(pma, PMA_ADD_DIG_RSV_12, 0, 0, 1);
	reg_bits_wr(pma, PMA_ADD_DIG_RSV_47, 31, 28, 0x0fU);

	/* 10G downstream lane clock & bus width configuration. */
	reg_bits_wr(ana, ANA_CDR_PR_MONPR_EN, 2, 2, 1);
	writel(0x100U, pma + PMA_ADD_DIG_RSV_0);

	reg_bits_wr(ana, ANA_RX_BUSBIT_SEL, 24, 24, 0);
	reg_bits_wr(ana, ANA_RX_BUSBIT_SEL, 16, 16, 0);
	reg_bits_wr(ana, ANA_RX_PHYCK_DIV, 7, 0, 0);
	reg_bits_wr(ana, ANA_RX_PHYCK_DIV, 16, 16, 0);
	reg_bits_wr(ana, ANA_CDR_LPF_RATIO, 1, 0, 0);
	reg_bits_wr(ana, ANA_RX_BUSBIT_SEL, 8, 8, 0);
	reg_bits_wr(ana, ANA_RX_BUSBIT_SEL, 0, 0, 1);

	reg_bits_wr(pma, PMA_FORCE_AEQ_SPEED, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_AEQ_SPEED, 17, 16, 0);
	reg_bits_wr(pma, PMA_RX_RESERVED_1, 1, 0, 2);
}

static void pma_cfg_ana(struct airoha_pon_phy *p,
			const struct an7581_pma_mode_cfg *cfg)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;
	u8 ana_rate = cfg->ana_rate;
	bool is_xg = cfg->is_xg;

	/* JCPLL analog LDO, reset, SDM, SSC, LPF, VCO, K-band, TCL. */
	reg_bits_wr(ana, ANA_JCPLL_SPARE_H, 15, 8, 0x20U);
	reg_bits_wr(ana, ANA_JCPLL_SPARE_H, 7, 0, 0xffU);
	reg_bits_wr(ana, ANA_JCPLL_RST_DLY, 2, 0, 4);
	reg_bits_wr(ana, ANA_JCPLL_RST_DLY, 8, 8, 1);

	reg_bits_wr(ana, ANA_JCPLL_RST_DLY, 16, 16, 0);
	reg_bits_wr(ana, ANA_JCPLL_RST_DLY, 25, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_SDM_IFM, 0, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_SDM_IFM, 9, 8, 0);
	reg_bits_wr(ana, ANA_JCPLL_SDM_IFM, 17, 16, 3);
	reg_bits_wr(ana, ANA_JCPLL_SDM_IFM, 24, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_SDM_HREN, 0, 0, 0);

	writel(0, ana + ANA_JCPLL_SSC_DELTA);
	reg_bits_wr(ana, ANA_JCPLL_SSC_TRI_EN, 23, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 17, 16, 0);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 10, 8, 0);

	reg_bits_wr(ana, ANA_JCPLL_IB_EXT_EN, 21, 16, 0x18U);
	reg_bits_wr(ana, ANA_JCPLL_IB_EXT_EN, 29, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_IB_EXT_EN, 8, 8, 0);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BR, 28, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BR, 20, 16, 0x10U);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BR, 12, 8, 0x1fU);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BR, 4, 0, 0x0aU);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BWC, 4, 0, 0);

	reg_bits_wr(ana, ANA_JCPLL_VCODIV, 9, 8, 1);
	reg_bits_wr(ana, ANA_JCPLL_VCODIV, 26, 24, 4);
	reg_bits_wr(ana, ANA_JCPLL_VCODIV, 16, 16, 1);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 5, 3, 3);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 10, 8, 0);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 2, 0, is_xg ? 5U : 3U);

	reg_bits_wr(ana, ANA_JCPLL_MMD_PREDIV, 1, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_MMD_PREDIV, 24, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_VCODIV, 1, 0, 0);

	reg_bits_wr(ana, ANA_JCPLL_KBAND_KFC, 1, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_KBAND_KFC, 9, 8, 3);
	reg_bits_wr(ana, ANA_JCPLL_KBAND_KFC, 17, 16, 0);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BWC, 26, 24, 2);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BWC, 23, 16, 0xe4U);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BWC, 8, 8, 0);
	reg_bits_wr(ana, ANA_JCPLL_FREQ_MEAS_EN, 8, 8, 0);

	reg_bits_wr(pma, PMA_SCAN_MODE, 8, 8, 1);
	reg_bits_wr(pma, PMA_SCAN_MODE, 0, 0, 0);

	reg_bits_wr(ana, ANA_JCPLL_SPARE_H, 20, 16, 0x10U);
	reg_bits_wr(ana, ANA_JCPLL_SDM_HREN, 18, 16, 1);
	reg_bits_wr(ana, ANA_JCPLL_SDM_HREN, 28, 24, 5);
	reg_bits_wr(ana, ANA_JCPLL_SDM_HREN, 8, 8, 1);
	reg_bits_wr(ana, ANA_JCPLL_TCL_CMP_EN, 26, 24, is_xg ? 0U : 1U);
	reg_bits_wr(ana, ANA_JCPLL_TCL_CMP_EN, 16, 16, 1);
	reg_bits_wr(ana, ANA_JCPLL_TCL_CMP_EN, 10, 8, 0);
	reg_bits_wr(ana, ANA_JCPLL_TCL_CMP_EN, 0, 0, 1);

	/* TDC clock routing. */
	reg_bits_wr(ana, ANA_PLL_MONCLK_SEL, 24, 24, 1);
	reg_bits_wr(ana, ANA_TDC_TXCK_SEL, 16, 16, 0);
	reg_bits_wr(ana, ANA_TDC_TXCK_SEL, 24, 24, is_xg ? 1U : 0U);
	reg_bits_wr(ana, ANA_TDC_SYNC_CK_SEL, 0, 0, 0);

	/* TXPLL LDO, reset, SDM, SSC, LPF, VCO, K-band, TCL. */
	reg_bits_wr(ana, ANA_TXPLL_SSC_PERIOD, 25, 24, 1);
	reg_bits_wr(ana, ANA_TXPLL_SSC_PERIOD, 17, 16, 1);
	reg_bits_wr(ana, ANA_TXPLL_VTP_EN, 25, 24, 0);
	reg_bits_wr(ana, ANA_TXPLL_VTP_EN, 16, 16, 0);
	reg_bits_wr(ana, ANA_TXPLL_VTP_EN, 10, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_VTP_EN, 0, 0, 1);

	reg_bits_wr(ana, ANA_TXPLL_REFIN_INT, 24, 24, 1);
	reg_bits_wr(ana, ANA_TXPLL_REFIN_INT, 18, 16, 4);
	reg_bits_wr(ana, ANA_TXPLL_REFIN_INT, 0, 0, 1);
	reg_bits_wr(ana, ANA_TXPLL_REFIN_INT, 9, 8, 0);

	reg_bits_wr(ana, ANA_TXPLL_SDM_DI_EN, 25, 24, 0);
	reg_bits_wr(ana, ANA_TXPLL_SDM_DI_EN, 16, 16, 1);
	reg_bits_wr(ana, ANA_TXPLL_SDM_DI_EN, 9, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_SDM_DI_EN, 0, 0, is_xg ? 1U : 0U);
	reg_bits_wr(ana, ANA_TXPLL_SDM_ORD, 16, 16, 1);
	reg_bits_wr(ana, ANA_TXPLL_SDM_ORD, 8, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_SDM_ORD, 1, 0, 3);

	writel(0, ana + ANA_TXPLL_SSC_DELTA1);
	reg_bits_wr(ana, ANA_TXPLL_SSC_EN, 16, 16, 0);
	reg_bits_wr(ana, ANA_TXPLL_SSC_EN, 8, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_SSC_EN, 0, 0, 0);
	reg_bits_wr(ana, ANA_TXPLL_SSC_PERIOD, 15, 0, 0);

	reg_bits_wr(ana, ANA_TXPLL_CHP_IBIAS, 28, 24, 0x1fU);
	reg_bits_wr(ana, ANA_TXPLL_CHP_IBIAS, 20, 16, 5);
	reg_bits_wr(ana, ANA_TXPLL_CHP_IBIAS, 13, 8, is_xg ? 8U : 0U);
	reg_bits_wr(ana, ANA_TXPLL_CHP_IBIAS, 5, 0, is_xg ? 0x1fU : 0x0cU);
	reg_bits_wr(ana, ANA_TXPLL_LPF_BP, 20, 16, is_xg ? 0x0cU : 0x18U);
	reg_bits_wr(ana, ANA_TXPLL_LPF_BP, 12, 8, 0x0bU);
	reg_bits_wr(ana, ANA_TXPLL_LPF_BP, 4, 0, 2);
	reg_bits_wr(ana, ANA_JCPLL_FREQ_MEAS_EN, 25, 25, is_xg ? 1U : 0U);

	reg_bits_wr(ana, ANA_TXPLL_TCL_LPF_EN, 25, 24,
		    (ana_rate == 10) ? 1U : 3U);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 0, 0, 1);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 10, 8, 7);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 26, 24, 4);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 29, 27, 0);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 18, 16, 4);

	reg_bits_wr(ana, ANA_TXPLL_KBAND_CODE, 25, 24, 3);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_CODE, 17, 16, 0);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_KS, 1, 0, 1);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_CODE, 10, 8,
		    (ana_rate == 9) ? 5U : 4U);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_CODE, 7, 0, 0xe4U);
	reg_bits_wr(ana, ANA_TXPLL_LPF_BP, 24, 24, 0);
	reg_bits_wr(ana, ANA_TXPLL_TCL_KBAND_VREF, 24, 24, 0);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_KBAND_LD, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_KBAND_LD, 0, 0, 0);

	reg_bits_wr(ana, ANA_TXPLL_KBAND_KS, 17, 16, 0);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_KS, 8, 8, 1);
	reg_bits_wr(ana, ANA_TXPLL_TCL_LPF_EN, 17, 16, 0);

	reg_bits_wr(ana, ANA_TXPLL_TCL_KBAND_VREF, 4, 0, 0x0fU);
	reg_bits_wr(ana, ANA_TXPLL_TCL_AMP_GAIN, 2, 0, 3);
	reg_bits_wr(ana, ANA_TXPLL_TCL_AMP_GAIN, 12, 8, 0x0bU);
	reg_bits_wr(ana, ANA_TXPLL_TCL_LPF_EN, 10, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_TCL_LPF_EN, 0, 0, 1);
	reg_bits_wr(ana, ANA_TXPLL_SDM_ORD, 24, 24, 1);

	/* TX serializer load, termination vref, and initial FIR taps. */
	reg_bits_wr(ana, ANA_TX_SER_LOADSEL, 1, 0, 2);
	reg_bits_wr(ana, ANA_TX_TXLBRX_EN, 0, 0, 0);
	reg_bits_wr(ana, ANA_TX_TXLBRX_EN, 18, 16, 2);
	reg_bits_wr(ana, ANA_TX_TXLBRX_EN, 26, 24, 2);

	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 24, 24, 1);
	if (ana_rate == 10 || ana_rate == 9) {
		reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 20, 16, 0);
		reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 5, 0, 0x0eU);
		reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 4, 0, 4);
		reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 18, 16, 0);
	} else {
		reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 20, 16, 0);
		reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 5, 0, 0);
		reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 4, 0, 0);
		reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 18, 16, 0);
	}

	/* RX analog front-end biasing and CDR LPF limits. */
	reg_bits_wr(ana, ANA_RX_FE_EQ_HZEN, 24, 24, 1);
	reg_bits_wr(ana, ANA_RX_FE_EQ_HZEN, 16, 16, 1);
	reg_bits_wr(ana, ANA_RX_FE_EQ_HZEN, 8, 8, 1);
	reg_bits_wr(ana, ANA_RX_FE_VCM_PWDB, 10, 8, 4);
	reg_bits_wr(ana, ANA_RX_FE_EQ_HZEN, 0, 0, 0);
	reg_bits_wr(ana, ANA_RX_FE_VCM_PWDB, 0, 0, 1);

	reg_bits_wr(ana, ANA_CDR_LPF_RATIO, 26, 8,
		    is_xg ? 0x20000U : 0x08000U);
	reg_bits_wr(ana, ANA_CDR_LPF_BOT_LIM, 18, 0, 0x78000U);
	reg_bits_wr(ana, ANA_CDR_PR_CKREF_DIV, 16, 16, 0);
	if (is_xg)
		reg_bits_wr(ana, ANA_RX_PHYCK_DIV, 24, 24, 1);
	reg_bits_wr(ana, ANA_RX_DAC_RANGE, 9, 8, 0);
}

static void pma_cfg_phy_type(struct airoha_pon_phy *p,
			     const struct an7581_pma_mode_cfg *cfg)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;

	/* Hold JCPLL/TXPLL off and seed JCPLL fractional PCW. */
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_VOS, 16, 16, 1);
	writel(0x25800000U, pma + PMA_FORCE_JCPLL_SDM_PCW);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 16, 16, 0);

	/* TDC filter & clock select. */
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_3, 1, 0, 1);
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_1, 11, 8, PMA_LCPLL_A_TDC_DEFAULT);
	reg_bits_wr(ana, ANA_TX_MULTLANE_EN, 17, 16, 0);
	reg_bits_wr(ana, ANA_RX_PHYCK_DIV, 24, 24, 1);

	/* LCPLL power-control timers. */
	reg_bits_wr(pma, PMA_LCPLL_PWCTL_1, 31, 24, 0x01U);
	reg_bits_wr(pma, PMA_LCPLL_PWCTL_1, 23, 16, 0x10U);
	reg_bits_wr(pma, PMA_LCPLL_PWCTL_1, 15, 8, 0x0aU);
	reg_bits_wr(pma, PMA_LCPLL_PWCTL_1, 0, 0, 1);

	/* TX burst timers and TDC loop gain. */
	reg_bits_wr(pma, PMA_PON_TX_CNT_1, 31, 16, 0x113U);
	reg_bits_wr(pma, PMA_PON_TX_CNT_1, 15, 0, 0xfaU);
	reg_bits_wr(pma, PMA_PON_TX_CNT_2, 31, 16, 0x9bU);
	reg_bits_wr(pma, PMA_PON_TX_CNT_2, 15, 0, 0x210U);
	reg_bits_wr(pma, PMA_PON_TX_CNT_0, 31, 16, 0x04U);
	reg_bits_wr(pma, PMA_PON_TX_CNT_0, 15, 0, 0x26U);
	reg_bits_wr(pma, PMA_TX_DLY_CTRL, 23, 16, 0x02U);
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_0, 10, 8, 3);
	reg_bits_wr(pma, PMA_LCPLL_TDC_PW_5, 24, 24, 0);

	pma_cfg_txpll(p, cfg->txpll_rate);
	pma_cfg_tx(p, cfg);

	/* RX HW calibration sequence counters. */
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_0, 23, 8, 0x01U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_6, 15, 0, 0x02U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_0, 2, 0, 0x01U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_1, 15, 0, 0x02U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_1, 31, 16, 0x3e8U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_4, 15, 0, 0x02U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_4, 31, 16, 0x3e8U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_2, 15, 0, 0x02U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_2, 31, 16, 0x3e8U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_3, 15, 0, 0x02U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_3, 31, 16, 0x3e8U);

	/* RX EQ and eye monitor baseline. */
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_2, 12, 8, 1);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_2, 1, 0, 3);
	reg_bits_wr(pma, PMA_EYE_INDEX_0, 26, 16, 0x240U);
	reg_bits_wr(pma, PMA_EYE_INDEX_0, 10, 0, 0x1c0U);
	reg_bits_wr(pma, PMA_EYE_CNT_2, 8, 8, 0);
	reg_bits_wr(pma, PMA_EYE_CNT_2, 0, 0, 1);

	pma_cfg_rx_10g(p);
	pma_cfg_ana(p, cfg);

	/* Eye, calibration timing, FLL, and BLWC defaults. */
	reg_bits_wr(pma, PMA_EYE_INDEX_3, 16, 16, 1);
	reg_bits_wr(pma, PMA_EYE_OPEN_0, 15, 8, 4);
	reg_bits_wr(pma, PMA_EYE_OPEN_0, 7, 0, 4);
	reg_bits_wr(pma, PMA_EYE_OPEN_1, 23, 16, 4);
	reg_bits_wr(pma, PMA_EYE_OPEN_1, 10, 0, 4);
	reg_bits_wr(pma, PMA_EYE_CNT_0, 31, 24, 0xffU);
	reg_bits_wr(pma, PMA_EYE_CNT_0, 9, 0, 0xd0U);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_0, 7, 0, 1);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_0, 18, 8, 0);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_0, 31, 24, 0);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_1, 0, 0, 1);

	reg_bits_wr(pma, PMA_SS_RX_CAL_1, 25, 24, 1);
	reg_bits_wr(pma, PMA_SS_RX_CAL_1, 15, 8, 0x2eU);
	reg_bits_wr(pma, PMA_SS_RX_CAL_1, 0, 0, 1);
	reg_bits_wr(pma, PMA_SS_RX_CAL_1, 17, 16, 1);
	reg_bits_wr(pma, PMA_SS_RX_CAL_2, 0, 0, 0);
	reg_bits_wr(pma, PMA_SS_RX_CAL_2, 11, 8, 0);
	reg_bits_wr(pma, PMA_SS_RX_CAL_2, 17, 16, 0);

	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_5, 15, 0, 5);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_5, 31, 16, 0x0aU);
	reg_bits_wr(pma, PMA_SS_RX_FEOS, 7, 0, 0);
	reg_bits_wr(pma, PMA_SS_RX_FEOS, 8, 8, 0);

	reg_bits_wr(pma, PMA_EYE_INDEX_1, 6, 0, 0x40U);
	reg_bits_wr(pma, PMA_EYE_INDEX_1, 14, 8, 0x3fU);
	reg_bits_wr(pma, PMA_EYE_INDEX_1, 16, 16, 1);
	reg_bits_wr(pma, PMA_EYE_INDEX_2, 19, 0, 0x18U);

	reg_bits_wr(pma, PMA_RX_EXTRAL_CTRL, 15, 8, 2);
	reg_bits_wr(pma, PMA_RX_EXTRAL_CTRL, 1, 1, 1);
	reg_bits_wr(pma, PMA_RX_EXTRAL_CTRL, 0, 0, 0);

	reg_bits_wr(pma, PMA_SS_RX_FLL_0, 18, 8, 0xa5U);
	reg_bits_wr(pma, PMA_SS_RX_FLL_0, 2, 0, 3);
	reg_bits_wr(pma, PMA_SS_RX_FLL_0, 25, 24, 0);
	reg_bits_wr(pma, PMA_SS_RX_FLL_1, 26, 24, 4);
	reg_bits_wr(pma, PMA_SS_RX_FLL_1, 18, 16, 1);
	reg_bits_wr(pma, PMA_SS_RX_FLL_5, 10, 0, 0x1ffU);
	reg_bits_wr(pma, PMA_SS_RX_FLL_5, 26, 16, 0x400U);
	reg_bits_wr(pma, PMA_SS_RX_FLL_2, 10, 8, 4);
	reg_bits_wr(pma, PMA_SS_RX_FLL_2, 2, 0, 3);

	reg_bits_wr(pma, PMA_RX_DISB_MODE_4, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_PDOS_CTRL_0, 0, 0, 1);
	reg_bits_wr(pma, PMA_RX_PDOS_CTRL_0, 8, 8, 0);
	reg_bits_wr(pma, PMA_SS_RX_BLWC, 0, 0, 1);
	reg_bits_wr(pma, PMA_SS_RX_BLWC, 11, 8, 0x0aU);
	reg_bits_wr(pma, PMA_SS_RX_BLWC, 22, 16, 0x70U);
	reg_bits_wr(pma, PMA_SS_RX_BLWC, 29, 23, 0x10U);
}

static void pma_link_power_on(struct airoha_pon_phy *p,
			      const struct an7581_pma_mode_cfg *cfg)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;

	/* 1. JCPLL enable. */
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 0, 0, 1);
	usleep_range(500, 700);

	/* 2. TXPLL enable & K-band startup. */
	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 16, 16, 1);
	reg_bits_wr(pma, PMA_LCPLL_PWCTL_0, 24, 24, 1);
	udelay(10);
	reg_bits_wr(ana, ANA_JCPLL_FREQ_MEAS_EN, 0, 0, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 0, 0, 1);
	reg_bits_wr(ana, ANA_TXPLL_TCL_KBAND_VREF, 16, 16, 1);
	reg_bits_wr(ana, ANA_TXPLL_TCL_KBAND_VREF, 8, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_PHY_CK1_EN, 8, 8, 1);
	reg_bits_wr(ana, ANA_TXPLL_PHY_CK1_EN, 0, 0, 1);
	reg_bits_wr(ana, ANA_JCPLL_FREQ_MEAS_EN, 0, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_FREQ_MEAS_EN, 24, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_FREQ_MEAS_EN, 16, 16, 0);
	usleep_range(500, 700);

	/* 3. CDR feedback frequency meter window. */
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_1, 31, 16, 0x7fffU);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_1, 15, 0, 0x7fffU);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_2, 31, 16, cfg->fm_end);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_2, 15, 0, cfg->fm_beg);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_3, 31, 16, cfg->fm_end);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_3, 15, 0, cfg->fm_beg);

	/* 4. Release TX clock path & calibration resets. */
	reg_bits_wr(pma, PMA_SS_TX_RST_B, 0, 0, 1);
	reg_bits_wr(pma, PMA_ADD_CLKPATH_RST_0, 8, 8, 1);
	reg_bits_wr(pma, PMA_ADD_CLKPATH_RST_0, 0, 0, 1);
	reg_bits_wr(pma, PMA_SS_TX_RST_B, 8, 8, 1);
	reg_bits_wr(pma, PMA_SS_TX_RST_B, 0, 0, 1);
	reg_bits_wr(pma, PMA_ADD_XPON_MODE_1, 16, 16, 1);
	udelay(100);
}

/*
 * AN7581 E1 (PDIDR == 1) CDR PR IDAC binary search against the RX frequency
 * detector target so the CDR ring oscillator starts within capture range.
 */
static u32 pma_pr_cal_wk(struct airoha_pon_phy *p, u16 target)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;
	u32 best_idac = 0, fl_out;
	int bit;
	unsigned int coarse;

	reg_bits_wr(ana, ANA_CDR_PR_INJ_MODE, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_LPF, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_LPF, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_LPF, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_LPF, 0, 0, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_IDAC, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 16, 16, 1);

	for (coarse = 1; coarse < 8; coarse++) {
		reg_bits_wr(pma, PMA_FORCE_CDR_PR_IDAC, 10, 0, coarse << 8);
		reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_4, 2, 0, 3);
		usleep_range(5000, 5500);
		fl_out = reg_bits_rd(pma, PMA_RO_RX_FREQDET, 31, 16);
		if (fl_out > target)
			best_idac = coarse << 8;
	}

	for (bit = 7; bit >= 0; bit--) {
		u32 cand = best_idac | BIT(bit);

		reg_bits_wr(pma, PMA_FORCE_CDR_PR_IDAC, 10, 0, cand);
		reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_4, 2, 0, 3);
		usleep_range(5000, 5500);
		fl_out = reg_bits_rd(pma, PMA_RO_RX_FREQDET, 31, 16);
		if (fl_out >= target)
			best_idac = cand;
	}

	reg_bits_wr(pma, PMA_FORCE_CDR_PR_IDAC, 10, 0, best_idac);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_4, 2, 0, 3);
	fl_out = reg_bits_rd(pma, PMA_RO_RX_FREQDET, 0, 0);

	/* Hand IDAC back to FLL and load calibrated band. */
	reg_bits_wr(ana, ANA_CDR_PR_INJ_MODE, 24, 24, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_LPF, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_LPF, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_LPF, 8, 8, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_LPF, 0, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_IDAC, 16, 16, 0);
	reg_bits_wr(pma, PMA_SS_RX_FLL_B, 0, 0, 1);
	reg_bits_wr(pma, PMA_SS_RX_FLL_1, 10, 0, best_idac);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 24, 24, 1);

	return fl_out;
}

static void pma_rx_preset(struct airoha_pon_phy *p)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(ana, ANA_RX_SIGDET_NOVTH, 9, 8, 2);
	reg_bits_wr(ana, ANA_RX_SIGDET_NOVTH, 20, 16, 2);
	reg_bits_wr(ana, ANA_RX_DAC_RANGE, 25, 24, 3);
	reg_bits_wr(ana, ANA_CDR_PR_MONPR_EN, 19, 19, 0);
	reg_bits_wr(ana, ANA_CDR_PR_MONPR_EN, 18, 16, 7);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 8, 8, 0);

	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 0, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 8, 8, 0);

	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN, 19, 16, 4);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 1, 0, 1);

	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_8, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_8, 16, 16, 0);

	reg_bits_wr(pma, PMA_RX_DISB_MODE_7, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_8, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 16, 16, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 16, 16, 1);
}

static void pma_tdc_off(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_FORCE_CDR_PR_IDAC, 24, 24, 1);
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_3, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_PCW_CHG, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_PCW_CHG, 0, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_PCW_CHG, 0, 0, 1);
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_1, 0, 0, 0);
	reg_bits_wr(pma, PMA_LCPLL_TDC_PW_0, 0, 0, 0);
}

static void pma_tdc_on(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_6, 9, 8, 0);
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_0, 1, 0, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_PCW_CHG, 8, 8, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_IDAC, 24, 24, 0);
	reg_bits_wr(pma, PMA_LCPLL_TDC_PW_5, 16, 16, 1);
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_3, 8, 8, 0);
	udelay(100);
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_5, 16, 16, 0);
	udelay(100);
	reg_bits_wr(pma, PMA_LCPLL_TDC_FLT_1, 0, 0, 1);
	reg_bits_wr(pma, PMA_LCPLL_TDC_PW_0, 0, 0, 1);
	usleep_range(5000, 5500);
}

static void pma_rx_on(struct airoha_pon_phy *p,
		      const struct an7581_pma_mode_cfg *cfg, u32 pdidr)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 1, 0, cfg->fe_gain_init);
	reg_bits_wr(ana, ANA_RX_REV_0, 15, 0, cfg->rx_rev0);

	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 0, 0, 1);

	reg_bits_wr(pma, PMA_FORCE_CDR_PD_PWDB, 24, 24, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PD_PWDB, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PD_PWDB, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PD_PWDB, 0, 0, 1);

	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 0, 0, 1);

	reg_bits_wr(pma, PMA_FORCE_RX_SCAN_RST_B, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_SCAN_RST_B, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_SCAN_RST_B, 8, 8, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_SCAN_RST_B, 0, 0, 0);

	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 16, 16, 1);

	reg_bits_wr(pma, PMA_SS_DA_PWDB_0, 24, 24, 1);
	reg_bits_wr(pma, PMA_SS_DA_PWDB_0, 16, 16, 1);
	reg_bits_wr(pma, PMA_SS_DA_PWDB_0, 8, 8, 1);
	reg_bits_wr(pma, PMA_SS_DA_PWDB_0, 0, 0, 1);

	reg_bits_wr(pma, PMA_SS_DA_PWDB_1, 0, 0, 1);
	reg_bits_wr(pma, PMA_ADD_RX_SYS_EN_0, 1, 0, 1);

	reg_bits_wr(ana, ANA_CDR_PR_VREG_IBAND, 25, 24, 0);
	reg_bits_wr(ana, ANA_CDR_PR_VREG_IBAND, 20, 16, 8);
	reg_bits_wr(ana, ANA_CDR_PR_VREG_IBAND, 10, 8, 5);
	reg_bits_wr(ana, ANA_CDR_PR_VREG_IBAND, 2, 0, 5);

	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 16, 16, 0);

	/* Keep AEQ disabled; explicit EO scan tunes LEQ gain/peaking. */
	reg_bits_wr(pma, PMA_FORCE_AEQ_EN, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_AEQ_EN, 0, 0, 0);
	reg_bits_wr(ana, ANA_CDR_PR_CKREF_DIV, 1, 0, 0);
	reg_bits_wr(ana, ANA_CDR_PR_TDC_REF_SEL, 25, 24, 0);

	reg_bits_wr(pma, PMA_SW_RST_SET, 1, 1, 1);
	reg_bits_wr(pma, PMA_SW_RST_SET, 5, 5, 1);

	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 16, 16, 0);
	udelay(100);
	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 16, 16, 1);

	if (pdidr == 1U) {
		if (!pma_pr_cal_wk(p, cfg->pr_fl_target))
			pma_pr_cal_wk(p, cfg->pr_fl_target);
	}
}

static void pma_rx_l2r(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 24, 24, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 8, 8, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 0, 0, 0);
	udelay(100);
}

static void pma_rx_l2d(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 0, 0, 1);
	udelay(200);
}

static void pma_rx_oscal(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_RX_DISB_MODE_8, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 0, 0, 1);

	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN_RST, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN_RST, 16, 16, 1);

	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 0, 0, 1);
	udelay(200);

	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 0, 0, 1);
}

static void pma_rx_pical(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_RX_DISB_MODE_2, 24, 24, 1);
	reg_bits_wr(pma, PMA_SS_RX_PI_CAL, 10, 8, 4);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_0, 7, 0, 8);

	reg_bits_wr(pma, PMA_RX_RESET_0, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_6, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_6, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_3, 0, 0, 0);

	reg_bits_wr(pma, PMA_RX_FORCE_MODE_6, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_5, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_3, 0, 0, 0);

	reg_bits_wr(pma, PMA_RX_RESET_0, 16, 16, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 0, 0, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_6, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 8, 8, 1);
	udelay(200);

	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_6, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_3, 0, 0, 1);
}

static void pma_rx_pdos(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 16, 16, 1);

	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_1, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_1, 16, 16, 1);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_1, 24, 24, 1);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_2, 0, 0, 1);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_2, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_8, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_7, 0, 0, 0);

	reg_bits_wr(pma, PMA_EYE_CNT_1, 24, 24, 0);
	reg_bits_wr(pma, PMA_EYE_CNT_1, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_8, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_7, 24, 24, 0);
	reg_bits_wr(pma, PMA_EYE_CNT_1, 16, 16, 0);
	reg_bits_wr(pma, PMA_EYE_CNT_1, 0, 0, 0);

	reg_bits_wr(pma, PMA_RX_PDOS_CTRL_0, 18, 16, 2);

	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_6, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_RESET_1, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 16, 16, 0);

	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 16, 16, 1);
	reg_bits_wr(pma, PMA_RX_RESET_1, 0, 0, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 16, 16, 1);
	udelay(200);

	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 0, 0, 0);

	reg_bits_wr(pma, PMA_EYE_CNT_1, 24, 24, 0);
	reg_bits_wr(pma, PMA_EYE_CNT_1, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_8, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_7, 24, 24, 1);
	reg_bits_wr(pma, PMA_EYE_CNT_1, 16, 16, 0);
	reg_bits_wr(pma, PMA_EYE_CNT_1, 0, 0, 1);

	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 16, 16, 0);
}

static void pma_rx_feos(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_2, 16, 16, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_8, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_7, 0, 0, 0);

	reg_bits_wr(pma, PMA_SS_RX_FEOS, 7, 0, 0x30U);

	reg_bits_wr(pma, PMA_RX_FORCE_MODE_8, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_7, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_RESET_0, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 24, 24, 0);

	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 0, 0, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_8, 16, 16, 1);
	reg_bits_wr(pma, PMA_RX_RESET_0, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 24, 24, 1);
	usleep_range(1000, 1500);

	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 0, 0, 0);
}

static void pma_rx_sdcal(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_FORCE_RX_SDCAL_EN, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_SDCAL_EN, 0, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 0, 0, 1);

	reg_bits_wr(pma, PMA_RX_RESET_0, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_8, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_7, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 0, 0, 0);

	reg_bits_wr(pma, PMA_RX_RESET_0, 24, 24, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_8, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 0, 0, 1);
	udelay(200);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 0, 0, 0);

	reg_bits_wr(pma, PMA_FORCE_RX_SDCAL_EN, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_SDCAL_EN, 0, 0, 0);

	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN_RST, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN_RST, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_OSCAL_EN, 0, 0, 0);
}

static void pma_eye_cal_step(struct airoha_pon_phy *p)
{
	void __iomem *pma = p->pon_pma;

	reg_bits_wr(pma, PMA_FORCE_TX_RATE_CTRL, 22, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_TX_RATE_CTRL, 24, 24, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_FLL, 22, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_FLL, 24, 24, 1);

	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_0, 7, 0, 0x80U);
	reg_bits_wr(pma, PMA_SS_RX_PI_CAL, 10, 8, 1);
	reg_bits_wr(pma, PMA_RX_RESET_0, 16, 16, 0);

	reg_bits_wr(pma, PMA_RX_DISB_MODE_6, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_6, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 0, 0, 0);

	reg_bits_wr(pma, PMA_RX_DISB_MODE_5, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_6, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_0, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_0, 8, 8, 0);

	reg_bits_wr(pma, PMA_RX_RESET_0, 16, 16, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_7, 0, 0, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_6, 8, 8, 1);
	usleep_range(1000, 1200);

	reg_bits_wr(pma, PMA_RX_FORCE_MODE_6, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_3, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_3, 0, 0, 1);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_5, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_6, 0, 0, 1);
}

struct an7581_eye_sample {
	u32 heo;
	u32 veo;
	u32 el;
	u32 er;
	u32 eu;
	u32 eb;
	u32 pical;
	u8 x_done;
	u8 y_done;
	u8 heo_rdy;
	u8 veo_rdy;
};

static void pma_eye_measure_heo(struct airoha_pon_phy *p,
				struct an7581_eye_sample *out)
{
	void __iomem *pma = p->pon_pma;
	u32 eye_er, eye_el, eye_eu, eye_eb, heo_rdy, veo_rdy;
	int diff, eu_s, eb_s, vdiff;

	reg_bits_wr(pma, PMA_EYE_CNT_0, 9, 0, 0x0aU);
	reg_bits_wr(pma, PMA_EYE_INDEX_2, 19, 0, 0x44cU);

	reg_bits_wr(pma, PMA_RX_DISB_MODE_8, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 8, 8, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_8, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 16, 16, 1);
	usleep_range(5500, 6000);

	reg_bits_wr(pma, PMA_RX_DISB_MODE_2, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_2, 24, 24, 1);
	reg_bits_wr(pma, PMA_EYE_CNT_1, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_7, 24, 24, 1);
	reg_bits_wr(pma, PMA_EYE_CNT_1, 0, 0, 1);

	/* Latch FLL and eye-monitor readback registers. */
	reg_bits_wr(pma, PMA_SS_RX_FLL_6, 0, 0, 1);
	reg_bits_wr(pma, PMA_SS_RX_FLL_6, 8, 8, 1);
	reg_bits_wr(pma, PMA_SS_RX_FLL_6, 16, 16, 1);
	reg_bits_wr(pma, PMA_SS_RX_FLL_6, 24, 24, 1);
	udelay(50);
	reg_bits_wr(pma, PMA_SS_RX_FLL_6, 0, 0, 0);
	reg_bits_wr(pma, PMA_SS_RX_FLL_6, 8, 8, 0);
	reg_bits_wr(pma, PMA_SS_RX_FLL_6, 16, 16, 0);
	reg_bits_wr(pma, PMA_SS_RX_FLL_6, 24, 24, 0);

	reg_bits_wr(pma, PMA_RX_DEBUG_0, 24, 24, 0);
	udelay(100);
	reg_bits_wr(pma, PMA_RX_DEBUG_0, 24, 24, 1);

	out->pical = reg_bits_rd(pma, PMA_RX_TORGS_DBG_2, 22, 16);
	out->x_done = reg_bits_rd(pma, PMA_RX_TORGS_DBG_9, 16, 16);
	out->y_done = reg_bits_rd(pma, PMA_RX_TORGS_DBG_9, 24, 24);
	heo_rdy = reg_bits_rd(pma, PMA_RX_TORGS_DBG_5, 16, 16);
	veo_rdy = reg_bits_rd(pma, PMA_RX_TORGS_DBG_5, 24, 24);
	eye_el = reg_bits_rd(pma, PMA_RX_TORGS_DBG_10, 26, 16);
	eye_er = reg_bits_rd(pma, PMA_RX_TORGS_DBG_10, 10, 0);
	eye_eu = reg_bits_rd(pma, PMA_RX_TORGS_DBG_11, 6, 0);
	eye_eb = reg_bits_rd(pma, PMA_RX_TORGS_DBG_11, 14, 8);

	diff = (int)eye_er - (int)eye_el;
	if (diff < 0)
		diff = -diff;

	eu_s = (eye_eu >= 64U) ? (int)eye_eu - 128 : (int)eye_eu;
	eb_s = (eye_eb >= 64U) ? (int)eye_eb - 128 : (int)eye_eb;
	vdiff = eu_s - eb_s;
	if (vdiff < 0)
		vdiff = -vdiff;

	out->heo = (u32)diff;
	out->veo = (u32)vdiff;
	out->el = eye_el;
	out->er = eye_er;
	out->eu = eye_eu;
	out->eb = eye_eb;
	out->heo_rdy = (u8)heo_rdy;
	out->veo_rdy = (u8)veo_rdy;

	/* Recover CDR LPF if eye scan observed unlock. */
	if (heo_rdy != 1U) {
		reg_bits_wr(pma, PMA_RX_DISB_MODE_0, 24, 24, 0);
		reg_bits_wr(pma, PMA_RX_FORCE_MODE_0, 24, 24, 0);
		usleep_range(500, 600);
		reg_bits_wr(pma, PMA_RX_FORCE_MODE_0, 24, 24, 1);
		usleep_range(500, 600);
	}

	/* Clean up eye_top / PI cal ready state before next scan point. */
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_8, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_3, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_3, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_5, 16, 16, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_6, 0, 0, 0);
}

static void pma_eo_scan_10g(struct airoha_pon_phy *p,
			    const struct an7581_pma_mode_cfg *cfg)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;
	u32 best_rdy_fom = 0, best_rdy_gain = cfg->fe_gain_init, best_rdy_peak = 2;
	u32 best_any_fom = 0, best_any_gain = cfg->fe_gain_init, best_any_peak = 2;
	u32 best_fom, best_gain, best_peak;
	u32 gain, peak;
	bool verbose = (p->pma_recal_cnt < 3U);

	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 0, 0, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 8, 8, 1);

	/* 10G eye window bounds. */
	reg_bits_wr(ana, ANA_CDR_LPF_RATIO, 1, 0, 0);
	reg_bits_wr(pma, PMA_EYE_CNT_0, 31, 24, 0xffU);
	reg_bits_wr(pma, PMA_EYE_INDEX_0, 10, 0, 0x1c0U);
	reg_bits_wr(pma, PMA_EYE_INDEX_0, 26, 16, 0x240U);

	reg_bits_wr(pma, PMA_EYE_CNT_0, 9, 0, 0xf8U);
	reg_bits_wr(pma, PMA_EYE_CNT_0, 16, 16, 0);
	reg_bits_wr(pma, PMA_EYE_CNT_2, 8, 8, 0);
	reg_bits_wr(pma, PMA_EYE_INDEX_1, 16, 0, 0);
	reg_bits_wr(pma, PMA_EYE_INDEX_2, 19, 0, 0xfff8U);
	reg_bits_wr(pma, PMA_EYE_INDEX_3, 0, 0, 0);
	reg_bits_wr(pma, PMA_EYE_INDEX_3, 8, 8, 0);
	reg_bits_wr(pma, PMA_EYE_INDEX_3, 16, 16, 1);
	reg_bits_wr(pma, PMA_EYE_OPEN_0, 7, 0, 4);
	reg_bits_wr(pma, PMA_EYE_OPEN_0, 15, 8, 4);
	reg_bits_wr(pma, PMA_EYE_OPEN_1, 10, 0, 4);
	reg_bits_wr(pma, PMA_EYE_OPEN_1, 23, 16, 4);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_1, 16, 16, 0);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_1, 0, 0, 0);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_1, 8, 8, 0);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_2, 1, 0, 1);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_1, 24, 24, 0);

	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_0, 7, 0, 0x80U);
	reg_bits_wr(pma, PMA_SS_RX_PI_CAL, 10, 8, 4);

	for (gain = 1; gain < 4; gain++) {
		char row[200];
		int pos = 0;

		reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 8, 8, 1);
		reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 1, 0, gain);
		for (peak = 0; peak <= 7; peak++) {
			struct an7581_eye_sample s;

			reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN, 24, 24, 1);
			reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN, 19, 17, peak);
			pma_eye_cal_step(p);
			pma_eye_measure_heo(p, &s);
			if (verbose && pos < (int)sizeof(row) - 24)
				pos += scnprintf(row + pos, sizeof(row) - pos,
						 " p%u:%u/%u(%u%u%u%u)",
						 peak, s.heo, s.veo,
						 s.x_done, s.y_done,
						 s.heo_rdy, s.veo_rdy);
			if (s.heo_rdy && s.heo > best_rdy_fom) {
				best_rdy_fom = s.heo;
				best_rdy_gain = gain;
				best_rdy_peak = peak;
			}
			if (s.x_done && s.heo > best_any_fom) {
				best_any_fom = s.heo;
				best_any_gain = gain;
				best_any_peak = peak;
			}
		}
		if (verbose)
			dev_info(p->dev, "EO g%u:%s\n", gain, row);
	}

	if (best_rdy_fom > 0) {
		best_fom = best_rdy_fom;
		best_gain = best_rdy_gain;
		best_peak = best_rdy_peak;
	} else {
		best_fom = best_any_fom;
		best_gain = best_any_gain;
		best_peak = best_any_peak;
	}

	reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 1, 0, best_gain);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN, 19, 17, best_peak);

	p->pma_leq_gain = best_gain;
	p->pma_leq_peaking = best_peak;
	p->pma_eye_fom = best_fom;
}

static void pma_rx_first_plugin(struct airoha_pon_phy *p,
				const struct an7581_pma_mode_cfg *cfg,
				u32 pdidr)
{
	void __iomem *pma = p->pon_pma;

	pma_rx_preset(p);
	pma_tdc_off(p);
	pma_rx_on(p, cfg, pdidr);
	pma_rx_l2r(p);
	pma_dig_ref_release(p);

	pma_rx_oscal(p);
	pma_rx_pical(p);
	pma_rx_pdos(p);
	pma_rx_feos(p);
	pma_rx_sdcal(p);

	/* Assert RX calibration ready before releasing digital resets. */
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 8, 8, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 8, 8, 0);
	udelay(2);

	pma_dig_reset_release(p);
	pma_rx_l2d(p);
	pma_eo_scan_10g(p, cfg);
	pma_tdc_on(p);

	/* Mark RX data path ready and pulse RX FIFO reset. */
	reg_bits_wr(pma, PMA_RX_SEQ_FORCE_1, 24, 24, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_DISB_1, 24, 24, 0);
	reg_bits_wr(pma, PMA_SW_RST_SET, 0, 0, 0);
	reg_bits_wr(pma, PMA_SW_RST_SET, 0, 0, 1);

	/* Configure BIST defaults and select normal PMA data path. */
	writel(PMA_PRBS31_ALIGN_PAT, pma + PMA_BIST_ALIGN_PAT);
	writel(0x0ff1fd53U, pma + PMA_BIST_PRBS_SEED);
	reg_bits_wr(pma, PMA_BIST_PRBS_FAIL_TH, 15, 0, 1);
	reg_bits_wr(pma, PMA_BIST_CTRL, 4, 0, PMA_PRBS31_PAT_SEL);
	reg_bits_wr(pma, PMA_BIST_POLLUTION, 16, 16, 1);
	reg_bits_wr(pma, PMA_SS_BIST_1, 0, 0, 0);
	reg_bits_wr(pma, PMA_SS_BIST_1, 24, 24, 0);

	reg_bits_wr(pma, PMA_ADD_XPON_MODE_1, 16, 16, 0);
	reg_bits_wr(pma, PMA_ADD_XPON_MODE_1, 8, 8, 0);
}

static void pma_apply_impedance_defaults(struct airoha_pon_phy *p)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;

	/* Default RX/TX R50 termination levels before RX calibration. */
	reg_bits_wr(ana, ANA_RX_SIGDET_NOVTH, 25, 24, PMA_RX_IMP_DEFAULT);
	reg_bits_wr(pma, PMA_SS_TX_CALIB_0, 25, 24, PMA_TX_IMP_DEFAULT);
	reg_bits_wr(pma, PMA_SS_TX_CALIB_1, 25, 24, PMA_TX_IMP_DEFAULT);
	reg_bits_wr(pma, PMA_SS_TX_CALIB_0, 16, 16, 1);
	reg_bits_wr(pma, PMA_SS_TX_CALIB_1, 16, 16, 1);
}

static void pma_apply_param_opt(struct airoha_pon_phy *p,
				const struct an7581_pma_mode_cfg *cfg)
{
	void __iomem *pma = p->pon_pma;
	u32 fir = cfg->high_rate_tx ? PMA_TX_FIR_HIGH_RATE : PMA_TX_FIR_LOW_RATE;

	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 8, 8, 1);

	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 20, 16, (fir >> 24) & 0x1fU);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 5, 0, (fir >> 16) & 0x3fU);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 4, 0, (fir >> 8) & 0x1fU);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 18, 16, fir & 0x07U);

	/* Enable free-run counter for out-of-timeslot TX toggle stability. */
	reg_bits_wr(pma, PMA_MD32_MEM_CLK_CTRL, 1, 0, 3);
	reg_bits_wr(pma, PMA_TX_DLY_CTRL, 30, 28, 1);
}

/*
 * Clean-room AN7581 low-rate PON SerDes bringup for GPON (2.48832G/1.24416G,
 * 2500BASE-X SerDes rate) and 1G-EPON (1.25G/1.25G, 1000BASE-X SerDes rate).
 */
static int pma_bringup_low_rate(struct airoha_pon_phy *p,
				enum airoha_pon_mode mode, u32 pdidr)
{
	void __iomem *ana = p->pon_ana;
	void __iomem *pma = p->pon_pma;
	bool is_gpon = (mode == AIROHA_PON_GPON);
	u32 txpll_ibias = is_gpon ? 0x0aU : 0x0fU;
	u32 txpll_bp = is_gpon ? 0x05U : 0x02U;
	u32 txpll_bwr = is_gpon ? 0x00U : 0x0bU;
	u32 txpll_bwc = is_gpon ? 0x00U : 0x18U;
	u32 txpll_cfix = is_gpon ? 0x00U : 0x03U;
	u32 txpll_pcw = is_gpon ? (BIT(27) | BIT(25)) : BIT(27);
	u32 txpll_vref = is_gpon ? 0x0dU : 0x0bU;
	u32 txpll_vcodiv = is_gpon ? 1U : 0U;
	u32 tx_ckin_div = is_gpon ? 4U : 2U;
	u32 fir_c0b = is_gpon ? 11U : 12U;
	u32 fir_c1 = is_gpon ? 1U : 0U;
	u32 osr = is_gpon ? 1U : 3U;
	u32 beta_dac = is_gpon ? 6U : 8U;
	u32 buf_in_sr = is_gpon ? 6U : 7U;
	u32 phyck_div = is_gpon ? 0x0bU : 0x29U;
	u16 target = is_gpon ? 0xa000U : 0xa3d6U;
	u16 cyclecnt = is_gpon ? 20000U : 32767U;
	int attempt;

	reg_bits_wr(ana, ANA_CMN_EN, 0, 0, 1);

	/* 1. JCPLL bringup (shared 1G/2.5G profile). */
	usleep_range(200, 300);
	reg_bits_wr(ana, ANA_JCPLL_SPARE_H, 15, 8, 0x20U);
	reg_bits_wr(ana, ANA_JCPLL_RST_DLY, 2, 0, 4);
	reg_bits_wr(ana, ANA_JCPLL_RST_DLY, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 16, 16, 0);

	reg_bits_wr(ana, ANA_JCPLL_RST_DLY, 25, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_RST_DLY, 16, 16, 0);
	reg_bits_wr(ana, ANA_JCPLL_SDM_IFM, 24, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_SDM_IFM, 17, 16, 3);
	reg_bits_wr(ana, ANA_JCPLL_SDM_IFM, 9, 8, 0);
	reg_bits_wr(ana, ANA_JCPLL_SDM_IFM, 0, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_SDM_HREN, 0, 0, 0);

	writel(0, ana + ANA_JCPLL_SSC_DELTA);
	reg_bits_wr(ana, ANA_JCPLL_SSC_TRI_EN, 23, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 17, 16, 0);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 10, 8, 0);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 2, 0, 0);

	reg_bits_wr(ana, ANA_JCPLL_IB_EXT_EN, 29, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_IB_EXT_EN, 21, 16, 0x18U);
	reg_bits_wr(ana, ANA_JCPLL_IB_EXT_EN, 8, 8, 0);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BR, 28, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BR, 20, 16, 0x10U);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BR, 12, 8, 0x1fU);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BR, 4, 0, 0x0aU);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BWC, 4, 0, 0);

	reg_bits_wr(ana, ANA_JCPLL_VCODIV, 26, 24, 4);
	reg_bits_wr(ana, ANA_JCPLL_VCODIV, 16, 16, 1);
	reg_bits_wr(ana, ANA_JCPLL_VCODIV, 9, 8, 1);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 10, 8, 0);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 5, 3, 3);
	reg_bits_wr(ana, ANA_JCPLL_VCO_TCLVAR, 2, 0, 3);

	writel(0x25800000U, pma + PMA_FORCE_JCPLL_SDM_PCW);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_VOS, 16, 16, 1);

	reg_bits_wr(ana, ANA_JCPLL_MMD_PREDIV, 24, 24, 0);
	reg_bits_wr(ana, ANA_JCPLL_MMD_PREDIV, 1, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_VCODIV, 1, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_KBAND_KFC, 17, 16, 0);
	reg_bits_wr(ana, ANA_JCPLL_KBAND_KFC, 9, 8, 3);
	reg_bits_wr(ana, ANA_JCPLL_KBAND_KFC, 1, 0, 0);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BWC, 26, 24, 2);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BWC, 23, 16, 0xe4U);
	reg_bits_wr(ana, ANA_JCPLL_LPF_BWC, 8, 8, 0);

	reg_bits_wr(ana, ANA_JCPLL_SPARE_H, 20, 16, 0x10U);
	reg_bits_wr(ana, ANA_JCPLL_SDM_HREN, 28, 24, 5);
	reg_bits_wr(ana, ANA_JCPLL_SDM_HREN, 18, 16, 1);
	reg_bits_wr(ana, ANA_JCPLL_SDM_HREN, 8, 8, 1);
	reg_bits_wr(ana, ANA_JCPLL_TCL_CMP_EN, 26, 24, 1);
	reg_bits_wr(ana, ANA_JCPLL_TCL_CMP_EN, 16, 16, 1);

	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_CKOUT, 0, 0, 1);
	usleep_range(200, 300);

	/* 2. TXPLL bringup for 2500BASE-X (GPON) or 1000BASE-X (1G-EPON). */
	reg_bits_wr(ana, ANA_TXPLL_SSC_PERIOD, 25, 24, 1);
	reg_bits_wr(ana, ANA_TXPLL_SSC_PERIOD, 17, 16, 1);
	reg_bits_wr(ana, ANA_TXPLL_REFIN_INT, 24, 24, 1);
	reg_bits_wr(ana, ANA_TXPLL_REFIN_INT, 18, 16, 4);
	reg_bits_wr(ana, ANA_TXPLL_REFIN_INT, 9, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_REFIN_INT, 0, 0, 1);

	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 16, 16, 0);

	reg_bits_wr(ana, ANA_TXPLL_SDM_DI_EN, 25, 24, 0);
	reg_bits_wr(ana, ANA_TXPLL_SDM_DI_EN, 16, 16, 0);
	reg_bits_wr(ana, ANA_TXPLL_SDM_DI_EN, 9, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_SDM_DI_EN, 0, 0, 0);
	reg_bits_wr(ana, ANA_TXPLL_SDM_ORD, 16, 16, 0);
	reg_bits_wr(ana, ANA_TXPLL_SDM_ORD, 8, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_SDM_ORD, 1, 0, 3);

	writel(0, ana + ANA_TXPLL_SSC_DELTA1);
	reg_bits_wr(ana, ANA_TXPLL_SSC_EN, 16, 16, 0);
	reg_bits_wr(ana, ANA_TXPLL_SSC_EN, 8, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_SSC_EN, 0, 0, 0);
	reg_bits_wr(ana, ANA_TXPLL_SSC_PERIOD, 15, 0, 0);

	reg_bits_wr(ana, ANA_TXPLL_CHP_IBIAS, 5, 0, txpll_ibias);
	reg_bits_wr(ana, ANA_TXPLL_CHP_IBIAS, 13, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_CHP_IBIAS, 28, 24, 0x1fU);
	reg_bits_wr(ana, ANA_TXPLL_CHP_IBIAS, 20, 16, 5);
	reg_bits_wr(ana, ANA_TXPLL_LPF_BP, 20, 16, txpll_bwc);
	reg_bits_wr(ana, ANA_TXPLL_LPF_BP, 12, 8, txpll_bwr);
	reg_bits_wr(ana, ANA_TXPLL_LPF_BP, 4, 0, txpll_bp);

	reg_bits_wr(ana, ANA_TXPLL_TCL_LPF_EN, 25, 24, txpll_cfix);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 29, 27, 0);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 26, 24, 4);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 18, 16, 4);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 10, 8, 7);
	reg_bits_wr(ana, ANA_TXPLL_VCO_HALFLSB, 0, 0, 1);

	reg_bits_wr(pma, PMA_FORCE_TXPLL_SDM_PCW, 30, 0, txpll_pcw);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_IDAC, 24, 24, 1);

	reg_bits_wr(ana, ANA_TXPLL_KBAND_CODE, 7, 0, 0xe4U);
	reg_bits_wr(ana, ANA_TXPLL_LPF_BP, 24, 24, 0);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_KS, 1, 0, 1);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_CODE, 25, 24, 3);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_CODE, 17, 16, 0);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_CODE, 10, 8, 4);

	reg_bits_wr(ana, ANA_TXPLL_KBAND_KS, 8, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_KBAND_KS, 17, 16, 0);
	reg_bits_wr(ana, ANA_TXPLL_TCL_LPF_EN, 17, 16, txpll_vcodiv);

	reg_bits_wr(ana, ANA_TXPLL_TCL_KBAND_VREF, 4, 0, 0x0fU);
	reg_bits_wr(ana, ANA_TXPLL_TCL_AMP_GAIN, 12, 8, txpll_vref);
	reg_bits_wr(ana, ANA_TXPLL_TCL_AMP_GAIN, 2, 0, 3);
	reg_bits_wr(ana, ANA_TXPLL_TCL_LPF_EN, 10, 8, 0);
	reg_bits_wr(ana, ANA_TXPLL_TCL_LPF_EN, 0, 0, 1);
	reg_bits_wr(ana, ANA_TXPLL_SDM_ORD, 24, 24, 1);

	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TXPLL_CKOUT, 0, 0, 1);
	msleep(20);

	/* 3. TX lane bringup. */
	reg_bits_wr(pma, PMA_XPON_TX_RATE_CTRL, 1, 0, 1);
	reg_bits_wr(ana, ANA_TX_CKLDO_EN, 24, 24, 1);
	reg_bits_wr(ana, ANA_TX_CKLDO_EN, 0, 0, 1);
	udelay(2);
	reg_bits_wr(pma, PMA_FORCE_TX_ACJTAG_EN, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_ACJTAG_EN, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_TERM_SEL, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_TERM_SEL, 19, 16, tx_ckin_div);
	reg_bits_wr(pma, PMA_FORCE_TX_TERM_SEL, 8, 8, 0);
	reg_bits_wr(pma, PMA_FORCE_TX_TERM_SEL, 2, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_TX_RATE_CTRL, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_RATE_CTRL, 1, 0, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 20, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C0B, 5, 0, fir_c0b);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 24, 24, 0);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 18, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_TX_FIR_C1, 4, 0, fir_c1);
	reg_bits_wr(pma, PMA_SS_TX_RST_B, 8, 8, 1);
	reg_bits_wr(pma, PMA_SS_TX_RST_B, 0, 0, 1);

	/* 4. RX lane bringup. */
	if (is_gpon)
		reg_bits_wr(pma, PMA_SS_RX_FLL_2, 18, 16, 1);
	reg_bits_wr(pma, PMA_RX_RESERVED_1, 1, 0, 0);
	reg_bits_wr(pma, PMA_SS_RX_FLL_5, 26, 16, 0x400U);
	reg_bits_wr(pma, PMA_SS_RX_FLL_5, 10, 0, 0x3ffU);

	reg_bits_wr(ana, ANA_RX_DAC_D1_BYPASS, 24, 24, 1);
	reg_bits_wr(ana, ANA_RX_DAC_D1_BYPASS, 16, 16, 1);
	reg_bits_wr(ana, ANA_RX_DAC_D1_BYPASS, 8, 8, 1);
	reg_bits_wr(ana, ANA_RX_DAC_D1_BYPASS, 0, 0, 1);
	reg_bits_wr(ana, ANA_RX_FE_PEAK_MSB, 24, 24, 1);
	reg_bits_wr(ana, ANA_RX_FE_VCM_PWDB, 0, 0, 1);
	reg_bits_wr(pma, PMA_LCPLL_PWCTL_1, 0, 0, 1);

	reg_bits_wr(ana, ANA_AEQ_CFORCE, 19, 8, 0x200U);
	reg_bits_wr(ana, ANA_RX_OSCAL_WNDW, 17, 8, 0x3ffU);
	reg_bits_wr(pma, PMA_RX_DISB_MODE_4, 24, 24, 0);
	reg_bits_wr(pma, PMA_RX_EXTRAL_CTRL, 0, 0, 0);
	reg_bits_wr(ana, ANA_CDR_PD_PICAL_INV, 8, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_AEQ_BYPASS, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_AEQ_BYPASS, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_AEQ_RSTB, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_AEQ_RSTB, 16, 16, 1);
	reg_bits_wr(ana, ANA_CDR_PR_MONPR_EN, 28, 24, 0);
	reg_bits_wr(ana, ANA_CDR_PR_MONPR_EN, 2, 0, 4);

	reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 8, 8, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_GAIN, 1, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN, 24, 24, 0);
	reg_bits_wr(pma, PMA_FORCE_JCPLL_SCAN, 19, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_VOS, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_VOS, 5, 0, 0);

	reg_bits_wr(pma, PMA_PLL_TDC_FREQDET_0, 15, 0, 1);
	reg_bits_wr(pma, PMA_PLL_TDC_FREQDET_1, 31, 16, 0xffffU);
	reg_bits_wr(pma, PMA_PLL_TDC_FREQDET_1, 15, 0, 0);
	reg_bits_wr(pma, PMA_PLL_TDC_FREQDET_3, 11, 8, 1);

	reg_bits_wr(ana, ANA_RX_REV_0, 26, 24, 4);
	reg_bits_wr(ana, ANA_RX_REV_0, 22, 20, 4);
	reg_bits_wr(ana, ANA_RX_REV_0, 19, 18, 0);

	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_5, 31, 16, 0x0aU);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_5, 15, 0, 5);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_0, 23, 8, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_0, 2, 0, 1);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_6, 15, 0, 2);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_1, 31, 16, 0x32U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_1, 15, 0, 2);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_4, 31, 16, 0x32U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_4, 15, 0, 2);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_2, 31, 16, 0x32U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_2, 15, 0, 2);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_3, 31, 16, 0x32U);
	reg_bits_wr(pma, PMA_RX_SEQ_CTRL_3, 15, 0, 2);

	reg_bits_wr(pma, PMA_FORCE_AEQ_SPEED, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_AEQ_SPEED, 17, 16, osr);
	reg_bits_wr(ana, ANA_CDR_PD_PICAL_INV, 8, 8, 1);
	reg_bits_wr(ana, ANA_CDR_LPF_RATIO, 26, 8, 0x20000U);
	reg_bits_wr(ana, ANA_CDR_LPF_RATIO, 1, 0, osr);

	reg_bits_wr(ana, ANA_CDR_PR_BETA_DAC, 26, 24, 4);
	reg_bits_wr(ana, ANA_CDR_PR_BETA_DAC, 19, 16, 1);
	reg_bits_wr(ana, ANA_CDR_PR_BETA_DAC, 11, 8, 8);
	reg_bits_wr(ana, ANA_CDR_PR_BETA_DAC, 6, 0, beta_dac);
	reg_bits_wr(ana, ANA_CDR_PR_VREG_IBAND, 25, 24, 0);
	reg_bits_wr(ana, ANA_CDR_PR_VREG_IBAND, 20, 16, beta_dac);
	reg_bits_wr(ana, ANA_CDR_PR_VREG_IBAND, 10, 8, 6);
	reg_bits_wr(ana, ANA_CDR_PR_VREG_IBAND, 2, 0, 6);

	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_2, 12, 8, 1);
	reg_bits_wr(pma, PMA_PHY_EQ_CTRL_2, 1, 0, 3);
	reg_bits_wr(pma, PMA_EYE_CNT_2, 8, 8, 0);
	reg_bits_wr(pma, PMA_EYE_CNT_2, 0, 0, 1);

	reg_bits_wr(pma, PMA_ADD_RX_SYS_EN_0, 1, 0, 1);
	reg_bits_wr(pma, PMA_LCPLL_PWCTL_0, 24, 24, 1);
	usleep_range(500, 600);

	reg_bits_wr(pma, PMA_RX_DISB_MODE_8, 0, 0, 0);
	reg_bits_wr(pma, PMA_RX_FORCE_MODE_9, 0, 0, 1);

	reg_bits_wr(ana, ANA_RX_FE_EQ_HZEN, 0, 0, 0);
	reg_bits_wr(ana, ANA_RX_FE_EQ_HZEN, 24, 24, 1);
	reg_bits_wr(ana, ANA_RX_FE_EQ_HZEN, 16, 16, 1);
	reg_bits_wr(ana, ANA_RX_FE_EQ_HZEN, 8, 8, 1);
	reg_bits_wr(ana, ANA_CDR_PR_MONPR_EN, 19, 19, is_gpon ? 1U : 0U);
	reg_bits_wr(ana, ANA_CDR_PR_MONPR_EN, 18, 16, buf_in_sr);

	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 0, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PD_PWDB, 24, 24, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PD_PWDB, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_CDR_PD_PWDB, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PD_PWDB, 0, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 24, 24, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 8, 8, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 0, 0, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_SCAN_RST_B, 24, 24, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_SCAN_RST_B, 16, 16, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_SCAN_RST_B, 8, 8, 0);
	reg_bits_wr(pma, PMA_FORCE_RX_SCAN_RST_B, 0, 0, 0);
	writel(0, pma + PMA_SS_DA_PWDB_0);

	reg_bits_wr(ana, ANA_RX_SIGDET_NOVTH, 20, 16, 6);
	reg_bits_wr(ana, ANA_RX_SIGDET_NOVTH, 9, 8, 2);
	reg_bits_wr(ana, ANA_RX_DAC_RANGE, 25, 24, 3);
	reg_bits_wr(pma, PMA_SS_DA_PWDB_1, 0, 0, 0);

	reg_bits_wr(ana, ANA_RX_PHYCK_DIV, 24, 24, 0);
	reg_bits_wr(ana, ANA_RX_PHYCK_DIV, 16, 16, 1);
	reg_bits_wr(ana, ANA_RX_PHYCK_DIV, 9, 8, 1);
	reg_bits_wr(ana, ANA_RX_PHYCK_DIV, 7, 0, phyck_div);
	reg_bits_wr(ana, ANA_RX_BUSBIT_SEL, 24, 24, 1);
	reg_bits_wr(ana, ANA_RX_BUSBIT_SEL, 16, 16, 0);
	usleep_range(100, 200);

	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 16, 16, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PR_PIEYE, 0, 0, 1);
	reg_bits_wr(pma, PMA_FORCE_CDR_PD_PWDB, 0, 0, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_FE_PWDB, 0, 0, 1);
	reg_bits_wr(pma, PMA_FORCE_RX_SCAN_RST_B, 16, 16, 1);
	reg_bits_wr(pma, PMA_SS_DA_PWDB_0, 24, 24, 1);
	reg_bits_wr(pma, PMA_SS_DA_PWDB_0, 16, 16, 1);
	reg_bits_wr(pma, PMA_SS_DA_PWDB_0, 8, 8, 1);
	reg_bits_wr(pma, PMA_SS_DA_PWDB_0, 0, 0, 1);
	reg_bits_wr(pma, PMA_SS_DA_PWDB_1, 0, 0, 1);

	pma_apply_impedance_defaults(p);
	usleep_range(100, 200);

	/* 5. Frequency meter window + E1 PRCAL + CDR reset & global reset. */
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_1, 31, 16, cyclecnt);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_1, 15, 0, cyclecnt);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_2, 31, 16, target + 100U);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_2, 15, 0, target - 100U);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_3, 31, 16, target + 100U);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_3, 15, 0, target - 100U);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_4, 15, 12, 3);
	reg_bits_wr(pma, PMA_SS_RX_FREQ_DET_4, 11, 8, 3);

	for (attempt = 0; attempt < 2; attempt++) {
		reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 8, 8, 1);
		reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 0, 0, 0);
		if (pdidr == 1U) {
			pma_dig_ref_release(p);
			pma_pr_cal_wk(p, target);
			reg_bits_wr(pma, PMA_SW_RST_SET, 5, 5, 0);
			usleep_range(100, 200);
		}
		reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 24, 24, 1);
		reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 16, 16, 0);
		usleep_range(700, 1000);
		reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 16, 16, 1);
		usleep_range(100, 200);
		reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 0, 0, 1);
		reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 24, 24, 0);
		reg_bits_wr(pma, PMA_FORCE_CDR_LCK2DATA, 8, 8, 0);

		reg_bits_wr(pma, PMA_SW_RST_SET, 11, 0, BIT(5));
		usleep_range(100, 200);
		reg_bits_wr(pma, PMA_SW_RST_SET, 11, 0, 0xfffU);
		usleep_range(5000, 7000);

		if (reg_bits_rd(pma, PMA_RO_RX_FREQDET, 0, 0))
			break;
	}

	dev_info(p->dev, "AN7581 low-rate PON PMA ready: mode=%u pdidr=0x%x freqdet=0x%08x\n",
		 mode, pdidr, readl(pma + PMA_RO_RX_FREQDET));
	return 0;
}

int airoha_pon_phy_pma_bringup(struct airoha_pon_phy *p,
			       enum airoha_pon_mode mode)
{
	const struct an7581_pma_mode_cfg *cfg;
	u32 pdidr, sta0;

	if (!p->pon_ana || !p->pon_pma || !p->soc->has_758x_pma_pll)
		return 0;

	/* Allow PBUS writes to PON PHY CSRs after any software reset. */
	if (p->scu) {
		u32 pbus = readl(p->scu + AN7581_SCU_PBUS_CTRL);

		if (pbus & AN7581_SCU_PHY_PBUS_DISABLE)
			writel(pbus & ~AN7581_SCU_PHY_PBUS_DISABLE,
			       p->scu + AN7581_SCU_PBUS_CTRL);
	}

	pdidr = an7581_read_pdidr(p);
	p->pdidr = pdidr;

	/* Apply optical frontend electrical polarity to PMA before linkup. */
	if (p->link_cfg_valid) {
		writel(p->link_cfg.pma_xpon_setting0,
		       p->pon_pma + PMA_XPON_SETTING_0);
		writel(p->link_cfg.pma_xpon_setting1,
		       p->pon_pma + PMA_XPON_SETTING_1);
	}

	if (mode == AIROHA_PON_GPON || mode == AIROHA_PON_EPON_1G) {
		int ret = pma_bringup_low_rate(p, mode, pdidr);

		sta0 = readl(p->pon_pma + PMA_XPON_INT_STA_0);
		if (sta0)
			writel(sta0, p->pon_pma + PMA_XPON_INT_STA_0);
		return ret;
	}

	cfg = an7581_pma_mode_lookup(mode);
	if (!cfg)
		return 0;

	pma_dig_reset_hold(p);
	pma_cfg_phy_type(p, cfg);
	pma_link_power_on(p, cfg);
	pma_apply_impedance_defaults(p);
	pma_rx_first_plugin(p, cfg, pdidr);
	pma_apply_param_opt(p, cfg);

	/* Clear latched PMA interrupts. */
	sta0 = readl(p->pon_pma + PMA_XPON_INT_STA_0);
	if (sta0)
		writel(sta0, p->pon_pma + PMA_XPON_INT_STA_0);

	dev_info(p->dev,
		 "AN7581 PON PMA ready: mode=%u pdidr=0x%x leq_gain=%u leq_peak=%u eye_fom=%u\n",
		 mode, pdidr, p->pma_leq_gain, p->pma_leq_peaking,
		 p->pma_eye_fom);
	return 0;
}

int airoha_pon_phy_pma_recal(struct airoha_pon_phy *p,
			     enum airoha_pon_mode mode)
{
	const struct an7581_pma_mode_cfg *cfg;

	if (!p->pon_ana || !p->pon_pma || !p->soc->has_758x_pma_pll)
		return 0;

	if (mode == AIROHA_PON_GPON || mode == AIROHA_PON_EPON_1G)
		return pma_bringup_low_rate(p, mode, an7581_read_pdidr(p));

	cfg = an7581_pma_mode_lookup(mode);
	if (!cfg)
		return 0;

	pma_dig_reset_hold(p);
	pma_rx_first_plugin(p, cfg, an7581_read_pdidr(p));
	pma_apply_param_opt(p, cfg);
	return 0;
}
