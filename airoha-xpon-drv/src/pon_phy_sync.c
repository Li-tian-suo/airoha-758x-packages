// SPDX-License-Identifier: GPL-2.0-only
/*
 * PON PHY synchronisation and burst-calibration state machine.
 *
 * State flow:
 *   OFF --set_mode--> SYNC_HUNT --sync seen--> SYNCED --burst cal--> BURST_CAL
 *       --calibration committed--> READY --sync lost--> SYNC_HUNT
 *   Any register guard error or exhausted calibration attempts --> ERROR.
 *
 * The status bits used here are the same ones the SDK uses in
 * en7581.c:3299-3327 (XG RX_SYNC_ST bit1), en7581.c:5620-5621 (10G-EPON
 * PCS RX_SYNC_STATUS bit31) and en7581.c:1377 (GEPON PHYRX_STATUS[3:0]).
 */
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <linux/errno.h>
#include <linux/string.h>

#include "airoha_pon_phy.h"

#define AIROHA_PON_PHY_SYNC_POLL_MS	20U
#define AIROHA_PON_PHY_READY_POLL_MS	100U
#define AIROHA_PON_PHY_BURST_MAX	50U

int airoha_pon_phy_read_sync(struct airoha_pon_phy *p, bool *synced, bool *los)
{
	u32 v;
	int ret;

	*synced = false;
	*los = false;

	if (airoha_pon_phy_mode_is_xg(p->mode)) {
		ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XG_DBG_RX_SYNC_ST, &v);
		if (ret)
			return ret;
		*synced = (v & AIROHA_PON_PHY_XG_SYNC_OK_BIT) != 0;
		ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XG_SFP_STA, &v);
		if (ret)
			return ret;
		*los = (v & AIROHA_PON_PHY_XG_SFP_RX_LOS) != 0;
		return 0;
	}

	if (airoha_pon_phy_mode_is_xepon(p->mode)) {
		ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_RX_SYNC_STATUS,
					      &v);
		if (ret)
			return ret;
		*synced = (v & AIROHA_PON_PHY_XEPON_PCS_RX_SYNC_OK) != 0;
		ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_SFP_STATUS,
					      &v);
		if (ret)
			return ret;
		*los = (v & AIROHA_PON_PHY_XEPON_PCS_SFP_RX_LOSS) != 0;
		return 0;
	}

	/* GPON and 1G-EPON share the GEPON CSR block. */
	if (p->mode == AIROHA_PON_GPON || p->mode == AIROHA_PON_EPON_1G) {
		ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_GEPON_PHYRX_STATUS,
					      &v);
		if (ret)
			return ret;
		*synced = (v & AIROHA_PON_PHY_GEPON_PHYRX_SYNC_MASK) ==
			  AIROHA_PON_PHY_GEPON_PHYRX_SYNC_OK;
		ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_GEPON_XPON_STA, &v);
		if (ret)
			return ret;
		*los = (v & AIROHA_PON_PHY_GEPON_XPON_STA_LOS) != 0;
		return 0;
	}

	return -EINVAL;
}

static int airoha_pon_phy_burst_gpon(struct airoha_pon_phy *p, bool *done)
{
	u32 delay, bursts;
	int ret;

	*done = false;
	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_GEPON_RT_DELAY_VALUE,
				      &delay);
	if (ret)
		return ret;
	if (!delay)
		return 0;

	if (delay != p->round_trip_last) {
		p->round_trip_last = delay;
		return 0;
	}

	/* The measured equalisation delay is stable: commit it to the static
	 * register used by the burst scheduler and latch the observation. */
	ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_GEPON_RT_DELAY_STATIC,
				       0xffffU, delay & 0xffffU);
	if (ret)
		return ret;
	p->round_trip_delay = delay & 0xffffU;
	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_GEPON_TX_BURST_CNT,
				      &bursts);
	if (ret)
		return ret;
	p->burst_cycles = bursts;
	*done = true;
	return 0;
}

static int airoha_pon_phy_burst_xg(struct airoha_pon_phy *p, bool *done)
{
	u32 sta, adjust, laser_on;
	int ret;

	*done = false;
	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XG_INT_STA, &sta);
	if (ret)
		return ret;
	if (sta & AIROHA_PON_PHY_XG_INT_TX_BURST_SPACE_ERR) {
		ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XG_TX_BURST_ADJUST,
					      &adjust);
		if (ret)
			return ret;
		if (adjust != 0xffffffffU)
			adjust++;
		ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_TX_BURST_ADJUST,
					       0xffffffffU, adjust);
		if (ret)
			return ret;
		/* Write-one-to-clear the space-error status. */
		ret = airoha_pon_phy_dig_write(p, AIROHA_PON_PHY_XG_INT_STA,
					       AIROHA_PON_PHY_XG_INT_TX_BURST_SPACE_ERR,
					       AIROHA_PON_PHY_XG_INT_TX_BURST_SPACE_ERR);
		if (ret)
			return ret;
		return 0;
	}

	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XG_LASER_ON_LEN,
				      &laser_on);
	if (ret)
		return ret;
	if (!laser_on)
		return 0;
	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XG_TX_BURST_ADJUST,
				      &adjust);
	if (ret)
		return ret;
	p->burst_adjust = adjust;
	p->burst_cycles = laser_on;
	*done = true;
	return 0;
}

static int airoha_pon_phy_burst_xepon(struct airoha_pon_phy *p, bool *done)
{
	u32 start0, start1, end0, end1;
	u64 start, end;
	int ret;

	*done = false;
	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_TX_START_BST0,
				      &start0);
	if (ret)
		return ret;
	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_TX_START_BST1,
				      &start1);
	if (ret)
		return ret;
	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_TX_END_BST0,
				      &end0);
	if (ret)
		return ret;
	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_TX_END_BST1,
				      &end1);
	if (ret)
		return ret;

	start = ((u64)start1 << 32) | start0;
	end = ((u64)end1 << 32) | end0;
	if (!start || end <= start)
		return 0;
	/* Burst window is programmed in PHY time units; latch the span of the
	 * committed start/end pair as the calibration result. */
	p->burst_cycles = (u32)(end - start);
	ret = airoha_pon_phy_dig_read(p, AIROHA_PON_PHY_XEPON_PCS_TX_EN_DLY_SEL,
				      &p->burst_adjust);
	if (ret)
		return ret;
	*done = true;
	return 0;
}

int airoha_pon_phy_burst_step(struct airoha_pon_phy *p, bool *done)
{
	if (airoha_pon_phy_mode_is_xg(p->mode))
		return airoha_pon_phy_burst_xg(p, done);
	if (airoha_pon_phy_mode_is_xepon(p->mode))
		return airoha_pon_phy_burst_xepon(p, done);
	return airoha_pon_phy_burst_gpon(p, done);
}

void airoha_pon_phy_sync_arm(struct airoha_pon_phy *p)
{
	schedule_delayed_work(&p->work, 0);
}

void airoha_pon_phy_sync_work(struct work_struct *work)
{
	struct airoha_pon_phy *p = container_of(to_delayed_work(work),
						struct airoha_pon_phy, work);
	bool synced, los, done = false, reschedule = false;
	unsigned long delay = AIROHA_PON_PHY_SYNC_POLL_MS;
	int ret;

	mutex_lock(&p->lock);
	if (p->state == AIROHA_PON_PHY_STATE_OFF ||
	    p->state == AIROHA_PON_PHY_STATE_ERROR || p->mode == AIROHA_PON_OFF)
		goto out;

	ret = airoha_pon_phy_read_sync(p, &synced, &los);
	if (ret) {
		p->last_error = ret;
		p->state = AIROHA_PON_PHY_STATE_ERROR;
		p->synced = false;
		goto out;
	}
	p->synced = synced;
	p->los = los;

	switch (p->state) {
	case AIROHA_PON_PHY_STATE_SYNC_HUNT:
		if (synced && !los) {
			p->state = AIROHA_PON_PHY_STATE_SYNCED;
			p->burst_attempts = 0;
		} else {
			p->sync_retries++;
		}
		break;
	case AIROHA_PON_PHY_STATE_SYNCED:
		if (!synced || los) {
			p->state = AIROHA_PON_PHY_STATE_SYNC_HUNT;
			p->sync_retries++;
		} else {
			p->state = AIROHA_PON_PHY_STATE_BURST_CAL;
			p->burst_attempts = 0;
			p->round_trip_last = 0;
		}
		break;
	case AIROHA_PON_PHY_STATE_BURST_CAL:
		if (!synced || los) {
			p->state = AIROHA_PON_PHY_STATE_SYNC_HUNT;
			p->sync_retries++;
			break;
		}
		ret = airoha_pon_phy_burst_step(p, &done);
		if (ret) {
			p->last_error = ret;
			p->state = AIROHA_PON_PHY_STATE_ERROR;
			break;
		}
		if (done) {
			p->state = AIROHA_PON_PHY_STATE_READY;
		} else if (++p->burst_attempts >= AIROHA_PON_PHY_BURST_MAX) {
			p->last_error = -ETIMEDOUT;
			p->state = AIROHA_PON_PHY_STATE_ERROR;
		}
		break;
	case AIROHA_PON_PHY_STATE_READY:
		if (!synced || los) {
			p->state = AIROHA_PON_PHY_STATE_SYNC_HUNT;
			p->sync_retries++;
		}
		break;
	default:
		break;
	}

	if (p->state == AIROHA_PON_PHY_STATE_READY)
		delay = AIROHA_PON_PHY_READY_POLL_MS;
	if (p->state != AIROHA_PON_PHY_STATE_ERROR)
		reschedule = true;
out:
	mutex_unlock(&p->lock);
	if (reschedule)
		schedule_delayed_work(&p->work, msecs_to_jiffies(delay));
}
