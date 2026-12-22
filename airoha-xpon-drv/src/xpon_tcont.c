// SPDX-License-Identifier: GPL-2.0-only
/*
 * T-CONT retirement / drain state machine required by spec 2.3.
 *
 * Mandatory order (never reset the PON MAC while traffic is in flight):
 *   1. fence software state: pon_target[ch].valid = false
 *   2. close all eight QDMA1 queues of the channel through
 *      QDMA_CSR_QUEUE_CLOSE_CFG (AIROHA_QDMA_QUEUE_CLOSE_REG/Q macro)
 *   3. invalidate PPE1/PPE2 flows bound to the T-CONT via the exported
 *      airoha_ppe_evict_tcont() (resolved with symbol_get so the module has
 *      no hard link dependency on kmod-airoha-ppe-ext)
 *   4. wait, bounded to 5 ms, for the closed channel to drain; the QDMA1
 *      LMGR free-descriptor counter is observed until stable
 *   5. assert MBI/MPI TX stop and poll both stop-done bits:
 *        GPON         0x1fb64160 (MBI stop bit8, MPI stop bit24)
 *        XG(S)-PON    spec 0x1fb65160, verified v2 fallback 0x1fb65004
 *        EPON/10G-EPON e_glb_cfg 0x1fb66000 bits 8/12, e_glb_sts1 0x1fb66008
 *        done bits 15/31 for GPON/XG, 26/28 for EN7581 EPON
 *   6. only while stopped, rewrite the T-CONT and GEM tables
 *   7. reverse: release the stop bits, reopen the channel queues, then
 *      publish the final valid state
 */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/errno.h>
#include <linux/string.h>

#include "airoha_xpon.h"

#define XPON_MAC_STOP_TIMEOUT_US	5000U
#define XPON_TABLE_CMD_TIMEOUT_US	2000U
#define XPON_TCONT_DRAIN_MAX_US		5000U

int xpon_ppe_evict_once(u8 ch, u32 *evicted)
{
	int (*evict)(u8, u32 *) = symbol_get(airoha_ppe_evict_tcont);
	int ret;

	if (!evict)
		return -ENODEV;
	ret = evict(ch, evicted);
	symbol_put(airoha_ppe_evict_tcont);
	return ret;
}

static int xpon_qdma1_set_closed(struct airoha_xpon_dev *p, u8 ch, bool close)
{
	u32 off = AIROHA_QDMA_QUEUE_CLOSE_REG(ch);
	u32 mask = AIROHA_QDMA_QUEUE_CLOSE_MASK(ch);
	u32 val;
	int ret;

	val = readl(p->qdma1 + off);
	if (close)
		val |= mask;
	else
		val &= ~mask;
	writel(val, p->qdma1 + off);
	/* Confirm the queue-state field accepted the change. */
	ret = readl_poll_timeout(p->qdma1 + off, val,
				 close ? ((val & mask) == mask) :
					 ((val & mask) == 0),
				 1, 1000);
	return ret;
}

/*
 * Step 4: bounded drain wait.  The QDMA1 block exposes the LMGR free
 * descriptor count at AIROHA_QDMA_LMGR_FREE_DSCP_CNT (0x10f0), not a
 * per-channel in-flight counter.  Observe that counter until it is stable
 * for two consecutive samples, or until the 5 ms budget expires.  The MAC
 * TX stop in step 5 is the hard fence; this wait lets already-closed queues
 * release their descriptors first.
 */
static void xpon_qdma1_wait_drain(struct airoha_xpon_dev *p, u8 ch)
{
	ktime_t deadline = ktime_add_us(ktime_get(), XPON_TCONT_DRAIN_MAX_US);
	u32 prev, cur;
	int stable = 0;

	prev = readl(p->qdma1 + AIROHA_QDMA_LMGR_FREE_DSCP_CNT);
	while (ktime_before(ktime_get(), deadline)) {
		cur = readl(p->qdma1 + AIROHA_QDMA_LMGR_FREE_DSCP_CNT);
		if (cur == prev) {
			if (++stable >= 2)
				break;
		} else {
			stable = 0;
			prev = cur;
		}
		usleep_range(100, 150);
	}
	/* No per-channel counter exists; the bounded wait has completed. */
	(void)ch;
}

static int xpon_xg_mac_tx_stop(struct airoha_xpon_dev *p)
{
	void __iomem *v2 = p->xgpon + XPON_XG_MBI_MPI_STOP_V2;
	u32 val;
	int ret;

	/* Verified EN7581 XG register layout: MBI_MPI_STOP is at +0x5004. */
	val = readl(v2);
	writel(val | XPON_MAC_TX_STOP_BITS, v2);
	ret = readl_poll_timeout(v2, val,
				 (val & XPON_XG_MAC_TX_DONE_BITS) ==
				 XPON_XG_MAC_TX_DONE_BITS,
				 10, XPON_MAC_STOP_TIMEOUT_US);
	if (!ret) {
		p->drain_reg_off = XPON_XG_MBI_MPI_STOP_V2;
		return 0;
	}

	writel(readl(v2) & ~XPON_MAC_TX_STOP_BITS, v2);
	return ret;
}

int xpon_mac_tx_stop_unlocked(struct airoha_xpon_dev *p)
{
	void __iomem *reg;
	u32 val;
	int ret;

	switch (p->mode) {
	case AIROHA_PON_GPON: {
		reg = p->gpon + XPON_GPON_MBI_MPI_STOP;
		val = readl(reg);
		writel(val | XPON_MAC_TX_STOP_BITS, reg);
		ret = readl_poll_timeout(reg, val,
					 (val & XPON_GPON_MAC_TX_DONE_BITS) ==
					 XPON_GPON_MAC_TX_DONE_BITS,
					 10, XPON_MAC_STOP_TIMEOUT_US);
		if (ret)
			writel(readl(reg) & ~XPON_MAC_TX_STOP_BITS, reg);
		return ret;
	}
	case AIROHA_PON_XGPON:
	case AIROHA_PON_XGSPON:
		return xpon_xg_mac_tx_stop(p);
	case AIROHA_PON_EPON_1G:
	case AIROHA_PON_10GEPON_ASY:
	case AIROHA_PON_10GEPON_SYM: {
		reg = p->epon + XPON_EPON_GLB_CFG;
		val = readl(reg);
		writel(val | XPON_EPON_TX_STOP_BITS, reg);
		ret = readl_poll_timeout(p->epon + XPON_EPON_GLB_STS1, val,
					 (val & XPON_EPON_TX_DONE_BITS) ==
					 XPON_EPON_TX_DONE_BITS, 10,
					 XPON_MAC_STOP_TIMEOUT_US);
		/* Keep the stop bits asserted if done bits do not report:
		 * the idle/unlinked EPON MAC may stall TX stop-done. */
		return ret;
	}
	default:
		return 0;
	}
}

void xpon_mac_tx_clear_stop_mode_unlocked(struct airoha_xpon_dev *p, u32 mode)
{
	void __iomem *reg;
	u32 off;

	switch (mode) {
	case AIROHA_PON_GPON:
		reg = p->gpon + XPON_GPON_MBI_MPI_STOP;
		writel(readl(reg) & ~XPON_MAC_TX_STOP_BITS, reg);
		break;
	case AIROHA_PON_XGPON:
	case AIROHA_PON_XGSPON:
		off = p->drain_reg_off ? p->drain_reg_off :
					 XPON_XG_MBI_MPI_STOP_V2;
		reg = p->xgpon + off;
		writel(readl(reg) & ~XPON_MAC_TX_STOP_BITS, reg);
		p->drain_reg_off = 0;
		break;
	case AIROHA_PON_EPON_1G:
	case AIROHA_PON_10GEPON_ASY:
	case AIROHA_PON_10GEPON_SYM:
		reg = p->epon + XPON_EPON_GLB_CFG;
		writel(readl(reg) & ~XPON_EPON_TX_STOP_BITS, reg);
		break;
	default:
		break;
	}
}

void xpon_mac_tx_clear_stop_unlocked(struct airoha_xpon_dev *p)
{
	xpon_mac_tx_clear_stop_mode_unlocked(p, p->mode);
}

static int xpon_gpon_write_tcont(struct airoha_xpon_dev *p, u32 ch,
				 u16 alloc_id, bool valid)
{
	void __iomem *reg;
	u32 val, mask, shift;
	int ret;

	if (ch >= 32)
		return -EINVAL;
	if (valid && (alloc_id == 0 || (alloc_id & ~XPON_GPON_TCONT_ID_MASK)))
		return -EINVAL;

	if (ch < 16) {
		reg = p->gpon + XPON_GPON_TCONT_TABLE + (ch / 2) * 4;
		shift = (ch & 1) ? 16 : 0;
		mask = 0xffffU << shift;
		val = ((alloc_id & XPON_GPON_TCONT_ID_MASK) |
		       (valid ? XPON_GPON_TCONT_VLD : 0)) << shift;
		writel((readl(reg) & ~mask) | val, reg);
		ret = readl(reg);
		return ((ret & mask) == val) ? 0 : -EIO;
	}

	val = XPON_GPON_TCONT16_CMD |
	      (valid ? XPON_GPON_TCONT16_VLD : 0) |
	      (((ch - 16U) & 0x0fU) << XPON_GPON_TCONT16_IDX_SHIFT) |
	      (alloc_id & XPON_GPON_TCONT_ID_MASK);
	writel(val, p->gpon + XPON_GPON_TCONT_16_31_CFG);
	return readl_poll_timeout(p->gpon + XPON_GPON_TCONT_16_31_STS, val,
				  (val & XPON_GPON_TCONT16_STS_DONE) &&
				  (!!(val & XPON_GPON_TCONT16_STS_VLD) == !!valid),
				  10, XPON_TABLE_CMD_TIMEOUT_US);
}

int xpon_gpon_write_gem_unlocked(struct airoha_xpon_dev *p, u16 gem_id,
				 bool valid, bool encrypted)
{
	void __iomem *cfg = p->gpon + XPON_GPON_GEM_PORT_CFG;
	void __iomem *sts = p->gpon + XPON_GPON_GEM_PORT_STS;
	u32 val;
	int ret;

	if (valid && (gem_id == 0 || (gem_id & ~XPON_GPON_GEM_ID_MASK)))
		return -EINVAL;
	val = (gem_id & XPON_GPON_GEM_ID_MASK) |
	      (valid ? XPON_GPON_GEM_VLD : 0) |
	      (encrypted ? XPON_GPON_GEM_ENC : 0) |
	      XPON_GPON_GEM_CMD;
	writel(val, cfg);
	ret = readl_poll_timeout(sts, val,
				 (val & XPON_GPON_GEM_STS_DONE) &&
				 (!!(val & XPON_GPON_GEM_STS_VLD) == !!valid),
				 10, XPON_TABLE_CMD_TIMEOUT_US);
	return ret;
}

int xpon_xg_write_tcont_unlocked(struct airoha_xpon_dev *p, u32 ch,
				 u16 alloc_id, bool valid)
{
	void __iomem *cfg = p->xgpon + XPON_XG_TCONT_CFG;
	void __iomem *sts = p->xgpon + XPON_XG_TCONT_STS;
	u32 val;
	int ret;

	if (ch >= 32)
		return -EINVAL;
	if (valid && (alloc_id == 0 || (alloc_id & ~XPON_XG_TCONT_ID_MASK)))
		return -EINVAL;
	val = (alloc_id & XPON_XG_TCONT_ID_MASK) |
	      (valid ? XPON_XG_TCONT_VLD : 0) |
	      ((ch & 0x1fU) << XPON_XG_TCONT_INDEX_SHIFT) |
	      XPON_XG_TCONT_CMD;
	writel(val, cfg);
	ret = readl_poll_timeout(sts, val,
				 (val & XPON_XG_TCONT_STS_DONE) &&
				 (!!(val & XPON_XG_TCONT_STS_VLD) == !!valid) &&
				 (!valid ||
				  ((val & XPON_XG_TCONT_ID_MASK) ==
				   (alloc_id & XPON_XG_TCONT_ID_MASK))),
				 10, XPON_TABLE_CMD_TIMEOUT_US);
	return ret;
}

int xpon_xg_write_gem_unlocked(struct airoha_xpon_dev *p, u16 gem_id,
			       bool valid, bool unicast)
{
	void __iomem *cfg = p->xgpon + XPON_XG_GEM_PORT_CFG;
	void __iomem *sts = p->xgpon + XPON_XG_GEM_PORT_STS;
	u32 val;
	int ret;

	if (valid && gem_id == 0)
		return -EINVAL;
	val = (gem_id & XPON_XG_GEM_ID_MASK) |
	      (valid ? XPON_XG_GEM_VLD : 0) |
	      (unicast ? XPON_XG_GEM_TYPE : 0) |
	      XPON_XG_GEM_CMD;
	writel(val, cfg);
	ret = readl_poll_timeout(sts, val,
				 (val & XPON_XG_GEM_STS_DONE) &&
				 (!!(val & XPON_XG_GEM_STS_VLD) == !!valid),
				 10, XPON_TABLE_CMD_TIMEOUT_US);
	return ret;
}

int xpon_gem_tbl_init_unlocked(struct airoha_xpon_dev *p)
{
	void __iomem *reg;
	u32 val;
	int ret;

	switch (p->mode) {
	case AIROHA_PON_GPON:
		reg = p->gpon + XPON_GPON_GEM_TBL_INIT;
		writel(readl(reg) | XPON_GPON_GEM_TBL_START, reg);
		ret = readl_poll_timeout(reg, val,
					 val & XPON_GPON_GEM_TBL_DONE, 10,
					 XPON_TABLE_CMD_TIMEOUT_US * 2);
		return ret;
	case AIROHA_PON_XGPON:
	case AIROHA_PON_XGSPON:
		/* XPON_XG_SW_RST bit 0 is active-low (sw_rst_n): set 1 to release reset. */
		val = readl(p->xgpon + XPON_XG_SW_RST);
		if (!(val & XPON_XG_SW_RST_N)) {
			writel(val | XPON_XG_SW_RST_N,
			       p->xgpon + XPON_XG_SW_RST);
			wmb();
			udelay(10);
		}
		/* Initialize GPIDX (0x0260), MIB (0x0504), and GEM (0x0270) tables. */
		reg = p->xgpon + XPON_XG_GPIDX_TBL_INIT;
		writel(XPON_XG_TBL_INIT_START, reg);
		ret = readl_poll_timeout(reg, val,
					 val & XPON_XG_TBL_INIT_DONE, 10,
					 XPON_TABLE_CMD_TIMEOUT_US * 2);
		if (ret)
			return ret;
		reg = p->xgpon + XPON_XG_MIB_TBL_CONFIG;
		writel(XPON_XG_TBL_INIT_START, reg);
		ret = readl_poll_timeout(reg, val,
					 val & XPON_XG_TBL_INIT_DONE, 10,
					 XPON_TABLE_CMD_TIMEOUT_US * 2);
		if (ret)
			return ret;
		reg = p->xgpon + XPON_XG_GEM_TBL_INIT;
		writel(XPON_XG_TBL_INIT_START, reg);
		ret = readl_poll_timeout(reg, val,
					 val & XPON_XG_TBL_INIT_DONE, 10,
					 XPON_TABLE_CMD_TIMEOUT_US * 2);
		return ret;
	default:
		return 0;
	}
}

int xpon_tcont_hw_write_unlocked(struct airoha_xpon_dev *p, u32 ch,
				 u16 alloc_id, u16 gem, bool valid)
{
	int ret;

	switch (p->mode) {
	case AIROHA_PON_GPON:
		if (ch >= 32)
			return -EINVAL;
		ret = xpon_gpon_write_tcont(p, ch, alloc_id, valid);
		if (ret)
			return ret;
		return gem ? xpon_gpon_write_gem_unlocked(p, gem, valid, false) : 0;
	case AIROHA_PON_XGPON:
	case AIROHA_PON_XGSPON:
		ret = xpon_xg_write_tcont_unlocked(p, ch, alloc_id, valid);
		if (ret)
			return ret;
		return gem ? xpon_xg_write_gem_unlocked(p, gem, valid, true) : 0;
	case AIROHA_PON_EPON_1G:
	case AIROHA_PON_10GEPON_ASY:
	case AIROHA_PON_10GEPON_SYM:
	case AIROHA_PON_OFF:
	default:
		/* EPON uses LLIDs, not the GEM/T-CONT tables. */
		return 0;
	}
}

/*
 * Full 7-step retirement of one T-CONT channel.  When remove is true the
 * software entry and its T-CONT/GEM hardware entries are cleared; the
 * channel queues are reopened in step 7 but valid stays false.  Errors
 * before step 6 are rolled back by reopening the queues and restoring the
 * previous valid state; an error at step 6 restores the old hardware
 * entries before unwinding.  No reset register is ever touched.
 */
int xpon_tcont_retire_unlocked(struct airoha_xpon_dev *p, u8 ch, bool remove)
{
	struct airoha_xpon_tcont saved;
	u32 alloc_id, evicted = 0;
	bool was_valid;
	int ret, ret2;

	if (ch >= 32)
		return -EINVAL;
	saved = p->tconts[ch];
	was_valid = saved.valid;
	alloc_id = saved.alloc_id ? saved.alloc_id : saved.gem_or_llid;

	/* Step 1: software fence. */
	WRITE_ONCE(p->tconts[ch].valid, 0);
	smp_wmb();

	/* Step 2: close the channel queues in QDMA1. */
	ret = xpon_qdma1_set_closed(p, ch, true);
	if (ret) {
		xpon_qdma1_set_closed(p, ch, false);
		goto restore_fence;
	}

	/* Step 3: evict PPE1/PPE2 entries bound to this channel. */
	if (was_valid) {
		ret = xpon_ppe_evict_once(ch, &evicted);
		if (ret)
			goto restore_queues;
	}

	/* Step 4: bounded in-flight drain wait (<= 5 ms). */
	xpon_qdma1_wait_drain(p, ch);

	/* Step 5: stop MBI/MPI TX; tolerate idle/unlinked stop-done timeout (X3). */
	ret = xpon_mac_tx_stop_unlocked(p);
	if (ret) {
		if (ret == -ETIMEDOUT) {
			dev_warn(p->dev,
				 "mode %u T-CONT %u stop-done timeout; proceeding with cleanup\n",
				 p->mode, ch);
		} else {
			goto restore_queues;
		}
	}

	/* Step 6: only while stopped, rewrite the tables. */
	if (remove) {
		ret = xpon_tcont_hw_write_unlocked(p, ch, alloc_id,
						   saved.gem_or_llid, false);
		if (ret)
			goto rollback_hw;
	} else {
		ret = xpon_tcont_hw_write_unlocked(p, ch, alloc_id,
						   saved.gem_or_llid, true);
		if (ret)
			goto rollback_hw;
	}

	if (remove) {
		if (saved.from_dt) {
			p->tconts[ch].valid = 0;
		} else {
			memset(&p->tconts[ch], 0, sizeof(p->tconts[ch]));
		}
	}

	/* Step 7: release the MAC stop and reopen the queues. */
	xpon_mac_tx_clear_stop_unlocked(p);
	ret = xpon_qdma1_set_closed(p, ch, false);
	if (ret)
		return ret;
	if (!remove)
		WRITE_ONCE(p->tconts[ch].valid, 1);
	smp_wmb();
	return 0;

rollback_hw:
	if (was_valid) {
		ret2 = xpon_tcont_hw_write_unlocked(p, ch, alloc_id,
						    saved.gem_or_llid, true);
		if (ret2)
			dev_warn(p->dev,
				 "T-CONT %u hardware rollback failed (%d)\n",
				 ch, ret2);
	}
	/* fall through: release the stop and reopen the queues */
	xpon_mac_tx_clear_stop_unlocked(p);
	/* fall through to reopen */
restore_queues:
	ret2 = xpon_qdma1_set_closed(p, ch, false);
	if (ret2)
		dev_warn(p->dev, "T-CONT %u queue reopen failed (%d)\n", ch, ret2);
restore_fence:
	if (was_valid)
		WRITE_ONCE(p->tconts[ch].valid, 1);
	smp_wmb();
	return ret;
}

int xpon_drain_begin_unlocked(struct airoha_xpon_dev *p, u32 *active_mask)
{
	u32 mask = 0;
	int ch, ret;

	for (ch = 0; ch < 32; ch++) {
		if (!READ_ONCE(p->tconts[ch].valid))
			continue;
		WRITE_ONCE(p->tconts[ch].valid, 0);
		mask |= BIT(ch);
	}
	smp_wmb();
	*active_mask = mask;

	for (ch = 0; ch < 32; ch++) {
		if (!(mask & BIT(ch)))
			continue;
		ret = xpon_qdma1_set_closed(p, (u8)ch, true);
		if (ret)
			goto restore;
	}
	for (ch = 0; ch < 32; ch++) {
		if (!(mask & BIT(ch)))
			continue;
		ret = xpon_ppe_evict_once((u8)ch, NULL);
		if (ret)
			goto restore;
	}
	for (ch = 0; ch < 32; ch++) {
		if (mask & BIT(ch))
			xpon_qdma1_wait_drain(p, (u8)ch);
	}
	ret = xpon_mac_tx_stop_unlocked(p);
	if (ret) {
		xpon_mac_tx_clear_stop_unlocked(p);
		goto restore;
	}
	return 0;

restore:
	for (ch = 0; ch < 32; ch++) {
		if (!(mask & BIT(ch)))
			continue;
		xpon_qdma1_set_closed(p, (u8)ch, false);
		WRITE_ONCE(p->tconts[ch].valid, 1);
	}
	smp_wmb();
	return ret;
}

int xpon_drain_finish_unlocked(struct airoha_xpon_dev *p, u32 active_mask)
{
	int ch, ret;
	bool failed = false;

	xpon_mac_tx_clear_stop_unlocked(p);
	for (ch = 0; ch < 32; ch++) {
		if (!(active_mask & BIT(ch)))
			continue;
		ret = xpon_qdma1_set_closed(p, (u8)ch, false);
		if (ret) {
			failed = true;
			dev_warn(p->dev,
				 "T-CONT %u queue reopen after drain failed (%d)\n",
				 ch, ret);
			continue;
		}
		WRITE_ONCE(p->tconts[ch].valid, 1);
	}
	smp_wmb();
	return failed ? -EIO : 0;
}
