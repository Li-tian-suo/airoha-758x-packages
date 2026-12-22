// SPDX-License-Identifier: GPL-2.0-only
/*
 * kmod-airoha-xpon -- Airoha xPON MAC platform driver (AN7581/AN7583/AN7552).
 *
 * Responsibilities:
 *   - map the 0x1fb60000 xPON MAC block (GPON +0x4000, XG(S)-PON +0x5000,
 *     EPON +0x6000), QDMA1 (0x1fb56000) and SCU (0x1fb00000);
 *   - netdev "pon0" (or DT "airoha,netdev-name"), TX through the host bus
 *     qdma1_tx_xpon() hook, RX accounting via qdma1_rx_register();
 *   - threaded PLOAM/MPCP interrupt handling on the xPON MAC GIC SPI 42
 *     (the platform IRQ comes from DT; binding documents <GIC_SPI 42>);
 *   - active mode, authentication and 32-entry T-CONT tables;
 *   - register the airoha_xpon_dp_ops table for kmod-airoha-ppe-ext;
 *   - the 7-step T-CONT retirement and PLOAM key rotation paths.
 * Hardware access is MMIO only; no user-space raw register writes and no private vendor hooks.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_net.h>
#include <linux/of_device.h>
#include <linux/io.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/interrupt.h>
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/if_vlan.h>
#include <linux/rtnetlink.h>
#include <linux/socket.h>
#include <linux/random.h>
#include <linux/iopoll.h>
#include <linux/delay.h>
#include <linux/rcupdate.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/nvmem-consumer.h>
#include <linux/hex.h>
#include <linux/jiffies.h>
#include <linux/sysfs.h>
#include <linux/bitfield.h>
#include <linux/unaligned.h>

#include "airoha_xpon.h"
#include "airoha_pon_phy.h"
#include "airoha-pon-frontend.h"

static bool epon_recovery = true;
module_param(epon_recovery, bool, 0644);
MODULE_PARM_DESC(epon_recovery,
		 "Enable escalating EPON netdev reopen recovery (default: 1)");

static bool xgpon_mbi_recovery = true;
module_param(xgpon_mbi_recovery, bool, 0644);
MODULE_PARM_DESC(xgpon_mbi_recovery,
		 "Enable XG(S)-PON O5 RX MBI overrun recovery (default: 1)");

static uint xgpon_mbi_err_mask = XPON_XG_INT_FIFO_ERR;
module_param(xgpon_mbi_err_mask, uint, 0644);
MODULE_PARM_DESC(xgpon_mbi_err_mask,
		 "XG(S)-PON INT_STATUS bitmask for RX MBI overrun events (default: 0x8000 FIFO_ERR, 0 = disabled)");

static uint xgpon_mbi_wedge_sec = 10;
module_param(xgpon_mbi_wedge_sec, uint, 0644);
MODULE_PARM_DESC(xgpon_mbi_wedge_sec,
		 "Seconds of stalled RX with recurring MBI overruns before O5 wedge recovery (default: 10)");

static bool xgpon_tx_late_resync = true;
module_param(xgpon_tx_late_resync, bool, 0644);
MODULE_PARM_DESC(xgpon_tx_late_resync,
		 "Enable non-disruptive DBG_RESYNC on XG(S)-PON TX late-start errors in O5 (default: 1)");

static bool xgpon_rx_mbi_drop;
module_param(xgpon_rx_mbi_drop, bool, 0644);
MODULE_PARM_DESC(xgpon_rx_mbi_drop,
		 "Enable XG(S)-PON hardware RX MBI FIFO watermark early-drop (default: 0)");

static uint epon_mac_err_mask = XPON_EPON_INT2_ERR_MASK;
module_param(epon_mac_err_mask, uint, 0644);
MODULE_PARM_DESC(epon_mac_err_mask,
		 "EPON/10G-EPON INT_EN2 error bitmask (default: 0x14f0, 0 = disabled)");

static uint epon_wedge_sec = 10;
module_param(epon_wedge_sec, uint, 0644);
MODULE_PARM_DESC(epon_wedge_sec,
		 "Seconds of stalled RX with recurring EPON/10G-EPON MAC FIFO errors before recovery (default: 10)");

#define XPON_EPON_REOPEN_STRIKE1_JIFFIES	(5UL * HZ)
#define XPON_EPON_REOPEN_RETRY_JIFFIES		(30UL * HZ)
#define XPON_EPON_ERR_WINDOW_JIFFIES		(5UL * HZ)
#define XPON_EPON_ERR_STORM_THRESHOLD		10ULL
#define XPON_EPON_WEDGE_MIN_ERRS		2ULL
#define XPON_EPON_WEDGE_COOLDOWN_JIFFIES	(60UL * HZ)
#define XPON_EPON_HEALTHY_CLEAR_JIFFIES		(30UL * HZ)
#define XPON_XG_MBI_WINDOW_JIFFIES		(5UL * HZ)
#define XPON_XG_MBI_OVERRUN_THRESHOLD		10ULL
#define XPON_XG_MBI_WEDGE_MIN_OVERRUNS		2ULL
#define XPON_XG_MBI_COOLDOWN_JIFFIES		(60UL * HZ)
#define XPON_XG_MBI_HEALTHY_CLEAR_JIFFIES	(30UL * HZ)
#define XPON_XG_TX_RESYNC_COOLDOWN_JIFFIES	(1UL * HZ)

static bool xpon_bus_has_gdm2_recovery(const struct airoha_xpon_dev *p)
{
	return p && p->bus &&
	       p->bus->sizeof_bus >=
	       offsetofend(struct airoha_soc_bus_export,
			   gdm2_get_recovery_stats) &&
	       p->bus->gdm2_mbi_quiesce && p->bus->gdm2_mbi_resume;
}

static bool xpon_mode_is_epon(u32 mode)
{
	return mode == AIROHA_PON_EPON_1G ||
	       mode == AIROHA_PON_10GEPON_ASY ||
	       mode == AIROHA_PON_10GEPON_SYM;
}

static bool xpon_mode_is_xg(u32 mode)
{
	return mode == AIROHA_PON_XGPON || mode == AIROHA_PON_XGSPON;
}

static DEFINE_MUTEX(airoha_xpon_global_lock);
static struct airoha_xpon_dev __rcu *airoha_xpon_global;

static const u32 xpon_mode_wan_sel[AIROHA_PON_10GEPON_SYM + 1] = {
	[AIROHA_PON_OFF] = AIROHA_SCU_WAN_SEL_GPON,
	[AIROHA_PON_GPON] = AIROHA_SCU_WAN_SEL_GPON,
	[AIROHA_PON_XGPON] = AIROHA_SCU_WAN_SEL_XGPON_ASY,
	[AIROHA_PON_XGSPON] = AIROHA_SCU_WAN_SEL_XGSPON_SYM,
	[AIROHA_PON_EPON_1G] = AIROHA_SCU_WAN_SEL_EPON_1G_ALT,
	[AIROHA_PON_10GEPON_ASY] = AIROHA_SCU_WAN_SEL_XEPON_ASY,
	[AIROHA_PON_10GEPON_SYM] = AIROHA_SCU_WAN_SEL_XEPON_SYM,
};

struct airoha_xpon_dev *airoha_xpon_dev_acquire(void)
{
	struct airoha_xpon_dev *p;

	mutex_lock(&airoha_xpon_global_lock);
	p = rcu_dereference_protected(airoha_xpon_global,
				      lockdep_is_held(&airoha_xpon_global_lock));
	return p;
}

void airoha_xpon_dev_release(void)
{
	mutex_unlock(&airoha_xpon_global_lock);
}

static const struct airoha_pon_phy_ops *
xpon_phy_get_ops_pinned(struct device *dev, bool *pinned)
{
	const struct airoha_pon_phy_ops *(*get)(void);
	const struct airoha_pon_phy_ops *ops;

	*pinned = false;
	get = symbol_get(airoha_pon_phy_get_ops);
	if (!get) {
		dev_warn(dev, "airoha-pon-phy provider not loaded\n");
		return NULL;
	}
	ops = get();
	if (!ops) {
		symbol_put(airoha_pon_phy_get_ops);
		return NULL;
	}
	*pinned = true;
	return ops;
}

static void xpon_phy_put_ops_pinned(void)
{
	symbol_put(airoha_pon_phy_get_ops);
}

static struct airoha_pon_frontend *
xpon_frontend_get(struct airoha_xpon_dev *p)
{
	struct airoha_pon_frontend *(*get)(struct device *, const char *);
	struct airoha_pon_frontend *f;

	if (p->frontend)
		return p->frontend;
	get = symbol_get(airoha_pon_frontend_get);
	if (!get)
		return NULL;
	f = get(p->dev, "optical-front-end");
	symbol_put(airoha_pon_frontend_get);
	if (IS_ERR(f))
		return NULL;
	p->frontend = f;
	return f;
}

static void xpon_frontend_put(struct airoha_xpon_dev *p)
{
	void (*put)(struct airoha_pon_frontend *);

	if (!p->frontend)
		return;
	put = symbol_get(airoha_pon_frontend_put);
	if (put) {
		put(p->frontend);
		symbol_put(airoha_pon_frontend_put);
	}
	p->frontend = NULL;
}

static int xpon_frontend_mode(u32 mode, enum airoha_pon_frontend_mode *out)
{
	switch (mode) {
	case AIROHA_PON_GPON:
		*out = AIROHA_PON_FRONTEND_MODE_GPON;
		return 0;
	case AIROHA_PON_XGPON:
		*out = AIROHA_PON_FRONTEND_MODE_XGPON;
		return 0;
	case AIROHA_PON_XGSPON:
		*out = AIROHA_PON_FRONTEND_MODE_XGSPON;
		return 0;
	case AIROHA_PON_EPON_1G:
		*out = AIROHA_PON_FRONTEND_MODE_EPON_1G;
		return 0;
	case AIROHA_PON_10GEPON_ASY:
		*out = AIROHA_PON_FRONTEND_MODE_EPON_10G_1G;
		return 0;
	case AIROHA_PON_10GEPON_SYM:
		*out = AIROHA_PON_FRONTEND_MODE_EPON_10G_10G;
		return 0;
	default:
		return -EINVAL;
	}
}

static u32 xpon_supported_modes_mask_locked(struct airoha_xpon_dev *p)
{
	struct airoha_pon_frontend *f = xpon_frontend_get(p);
	u32 mask = BIT(AIROHA_PON_OFF);
	u32 m;

	if (!f) {
		if (of_property_present(p->dev->of_node, "optical-front-end"))
			return mask;
		return GENMASK(AIROHA_PON_10GEPON_SYM, AIROHA_PON_OFF);
	}

	for (m = AIROHA_PON_GPON; m <= AIROHA_PON_10GEPON_SYM; m++) {
		enum airoha_pon_frontend_mode fm;

		if (!xpon_frontend_mode(m, &fm) &&
		    (f->supported_modes & AIROHA_PON_FRONTEND_MODE_BIT(fm)))
			mask |= BIT(m);
	}
	return mask;
}

static int xpon_frontend_prepare(struct airoha_xpon_dev *p, u32 mode)
{
	struct airoha_pon_frontend *f = xpon_frontend_get(p);
	enum airoha_pon_frontend_mode fm;
	int ret;

	if (!f)
		return -ENODEV;
	ret = xpon_frontend_mode(mode, &fm);
	if (ret)
		return ret;
	if (!(f->supported_modes & AIROHA_PON_FRONTEND_MODE_BIT(fm)))
		return -EOPNOTSUPP;
	if (f->ops->set_tx_enable)
		f->ops->set_tx_enable(f, false);
	if (!f->ops->prepare)
		return -EOPNOTSUPP;
	return f->ops->prepare(f, fm);
}

static void xpon_frontend_unprepare(struct airoha_xpon_dev *p)
{
	struct airoha_pon_frontend *f = xpon_frontend_get(p);

	atomic_set(&p->frontend_parked, 1);
	if (!f)
		return;
	if (f->ops->set_tx_enable)
		f->ops->set_tx_enable(f, false);
	if (f->ops->unprepare)
		f->ops->unprepare(f);
}

int xpon_bosa_telemetry_01uw(struct airoha_xpon_dev *p,
			     struct airoha_bosa_telemetry *out,
			     u32 *tx_power_01uw, u32 *rx_power_01uw)
{
	const struct airoha_bosa_ops *(*get)(void);
	const struct airoha_bosa_ops *ops;
	struct airoha_pon_frontend *f = xpon_frontend_get(p);
	int ret;

	if (tx_power_01uw)
		*tx_power_01uw = 0;
	if (rx_power_01uw)
		*rx_power_01uw = 0;

	if (f && f->ops->get_diagnostics) {
		struct airoha_pon_frontend_diagnostics d;

		ret = f->ops->get_diagnostics(f, &d);
		if (!ret) {
			memset(out, 0, sizeof(*out));
			out->temperature_mc = ((s32)d.temperature * 1000) / 256;
			out->voltage_mv = d.voltage / 10;
			out->bias_ua = (u32)d.tx_bias * 2;
			out->tx_power_uw = DIV_ROUND_CLOSEST((u32)d.tx_power, 10U);
			out->rx_power_uw = DIV_ROUND_CLOSEST((u32)d.rx_power, 10U);
			if (tx_power_01uw)
				*tx_power_01uw = d.tx_power;
			if (rx_power_01uw)
				*rx_power_01uw = d.rx_power;
			out->tx_disable = !d.tx_gate_enabled;
			out->calibration_valid =
				d.calibration == AIROHA_PON_FRONTEND_CALIBRATION_READY ||
				d.calibration == AIROHA_PON_FRONTEND_CALIBRATION_NOT_REQUIRED;
			strscpy(out->vendor, "EN7572", sizeof(out->vendor));
			return 0;
		}
	}
	get = symbol_get(airoha_bosa_get_ops);
	if (!get)
		return -ENODEV;
	ops = get();
	if (!ops || !ops->get_telemetry)
		ret = -ENODEV;
	else
		ret = ops->get_telemetry(out);
	symbol_put(airoha_bosa_get_ops);
	if (!ret) {
		if (tx_power_01uw)
			*tx_power_01uw = out->tx_power_uw * 10U;
		if (rx_power_01uw)
			*rx_power_01uw = out->rx_power_uw * 10U;
	}
	return ret;
}

int xpon_bosa_telemetry(struct airoha_xpon_dev *p, struct airoha_bosa_telemetry *out)
{
	return xpon_bosa_telemetry_01uw(p, out, NULL, NULL);
}

static void xpon_update_leds_locked(struct airoha_xpon_dev *p);
static void xpon_epon_program_mac_unlocked(struct airoha_xpon_dev *p,
					   const u8 mac[ETH_ALEN]);
static void xpon_epon_reset_llid0_unlocked(struct airoha_xpon_dev *p,
					   bool arm_registering);
static void xpon_epon_mac_init_unlocked(struct airoha_xpon_dev *p, u32 mode);

static void xpon_epon_tx_gate_changed(struct airoha_xpon_dev *p, bool disable)
{
	mutex_lock(&p->lock);
	if (!xpon_mode_is_epon(p->mode)) {
		mutex_unlock(&p->lock);
		return;
	}
	if (!disable) {
		p->epon_nack_until = 0;
		atomic_set(&p->epon_nack_active, 0);
		p->epon_disc_retry = 0;
		if (p->line_state != 2) {
			u32 tmout = readl(p->epon + XPON_EPON_MPCP_TMOUT_INTVL);

			writel(tmout | XPON_EPON_MPCP_SYNC_UPD_EN,
			       p->epon + XPON_EPON_MPCP_TMOUT_INTVL);
			xpon_epon_program_mac_unlocked(p, p->netdev ?
						       p->netdev->dev_addr :
						       p->auth.onu_mac);
			xpon_epon_reset_llid0_unlocked(p, true);
		}
	} else {
		if (p->line_state == 2) {
			WRITE_ONCE(p->tconts[0].valid, 0);
			smp_wmb();
			if (p->netdev)
				netif_carrier_off(p->netdev);
			p->onu_id = 0;
			p->line_state = 1;
			p->ploam_state = AIROHA_EPON_LINK_REGISTERING;
			xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN, 0, 0);
		}
		xpon_epon_reset_llid0_unlocked(p, true);
	}
	xpon_update_leds_locked(p);
	mutex_unlock(&p->lock);
}

int xpon_bosa_set_tx_disable(struct airoha_xpon_dev *p, bool disable)
{
	const struct airoha_bosa_ops *(*get)(void);
	const struct airoha_bosa_ops *ops;
	struct airoha_pon_frontend *f = xpon_frontend_get(p);
	int ret;

	if (disable) {
		atomic_set(&p->tx_disable_state, 1);
		cancel_delayed_work(&p->reopen_work);
	}

	if (f) {
		if (!disable) {
			struct airoha_pon_frontend_diagnostics d;

			if (!f->ops->get_diagnostics)
				return -EAGAIN;
			ret = f->ops->get_diagnostics(f, &d);
			if (ret)
				return ret;
			if (d.calibration != AIROHA_PON_FRONTEND_CALIBRATION_READY &&
			    d.calibration != AIROHA_PON_FRONTEND_CALIBRATION_NOT_REQUIRED) {
				dev_warn(p->dev,
					 "refusing TX enable: frontend calibration incomplete (%d)\n",
					 d.calibration);
				return -EAGAIN;
			}
		}
		if (!f->ops->set_tx_enable)
			return -EOPNOTSUPP;
		ret = f->ops->set_tx_enable(f, !disable);
		if (!disable && ret == -EAGAIN) {
			u32 cur_mode = READ_ONCE(p->mode);

			if (cur_mode != AIROHA_PON_OFF &&
			    !xpon_frontend_prepare(p, cur_mode)) {
				atomic_set(&p->frontend_parked, 0);
				ret = f->ops->set_tx_enable(f, true);
			}
		}
		if (!ret) {
			atomic_set(&p->tx_disable_state, disable ? 1 : 0);
			xpon_epon_tx_gate_changed(p, disable);
		}
		return ret;
	}
	if (of_property_present(p->dev->of_node, "optical-front-end"))
		return -EPROBE_DEFER;
	get = symbol_get(airoha_bosa_get_ops);
	if (!get)
		return -ENODEV;
	ops = get();
	if (!ops || !ops->set_tx_disable)
		ret = -ENODEV;
	else
		ret = ops->set_tx_disable(disable);
	symbol_put(airoha_bosa_get_ops);
	if (!ret) {
		atomic_set(&p->tx_disable_state, disable ? 1 : 0);
		xpon_epon_tx_gate_changed(p, disable);
	}
	return ret;
}

/* -------------------------------------------------------------------------
 * Dataplane operations table (RCU readers in kmod-airoha-ppe-ext)
 * ------------------------------------------------------------------------- */
static enum airoha_pon_mode xpon_dp_get_active_mode(void)
{
	struct airoha_xpon_dev *p;
	enum airoha_pon_mode mode;

	rcu_read_lock();
	p = rcu_dereference(airoha_xpon_global);
	mode = p ? READ_ONCE(p->mode) : AIROHA_PON_OFF;
	rcu_read_unlock();
	return mode;
}

static int xpon_dp_resolve_egress(const struct net_device *wan_dev,
				  uint16_t uni_vid, uint8_t dscp,
				  struct airoha_pon_egress_target *out)
{
	struct airoha_xpon_dev *p;
	enum airoha_pon_mode mode;
	int i, start, chosen = -1;

	if (!wan_dev || !out)
		return -EINVAL;

	rcu_read_lock();
	p = rcu_dereference(airoha_xpon_global);
	if (!p || p->netdev != wan_dev) {
		rcu_read_unlock();
		return -ENODEV;
	}
	mode = READ_ONCE(p->mode);
	if (mode == AIROHA_PON_OFF) {
		rcu_read_unlock();
		return -ENETDOWN;
	}
	/* On GPON/XG(S)-PON, slot 0 is the default OMCC T-CONT; prefer 1..31. */
	start = xpon_mode_is_epon(mode) ? 0 : 1;
	for (i = start; i < 32; i++) {
		if (!READ_ONCE(p->tconts[i].valid))
			continue;
		if (READ_ONCE(p->tconts[i].outer_vid) == uni_vid) {
			chosen = i;
			break;
		}
		if (chosen < 0)
			chosen = i;
	}
	if (chosen < 0 && start > 0 && READ_ONCE(p->tconts[0].valid))
		chosen = 0;
	if (chosen < 0) {
		rcu_read_unlock();
		return -ENOENT;
	}
	out->gem_or_llid = READ_ONCE(p->tconts[chosen].gem_or_llid);
	out->tcont_channel = (u8)chosen;
	out->default_qid = READ_ONCE(p->tconts[chosen].default_qid) & 0x7;
	out->ani_vid = READ_ONCE(p->tconts[chosen].outer_vid);
	out->ani_tpid = READ_ONCE(p->tconts[chosen].ani_tpid) ?
			READ_ONCE(p->tconts[chosen].ani_tpid) : 0x8100;
	out->pbit_override = READ_ONCE(p->tconts[chosen].pbit_override);
	out->valid = true;
	rcu_read_unlock();
	(void)dscp;
	return 0;
}

static int xpon_dp_purge_ppe_by_tcont(uint8_t tcont_channel)
{
	if (tcont_channel >= 32)
		return -EINVAL;
	return xpon_ppe_evict_once(tcont_channel, NULL);
}

/* -------------------------------------------------------------------------
 * Snapshots and control operations
 * ------------------------------------------------------------------------- */
int xpon_state_get(struct airoha_xpon_dev *p,
		   struct airoha_xpon_state_snapshot *out)
{
	mutex_lock(&p->lock);
	out->mode = p->mode;
	out->line_state = p->line_state;
	out->ploam_state = p->ploam_state;
	out->supported_modes = xpon_supported_modes_mask_locked(p);
	memset(out->netdev, 0, sizeof(out->netdev));
	if (p->netdev)
		strscpy(out->netdev, p->netdev->name, sizeof(out->netdev));
	mutex_unlock(&p->lock);
	return 0;
}

static void xpon_update_leds_locked(struct airoha_xpon_dev *p)
{
	bool online = (p->line_state == 2 ||
		       p->ploam_state == AIROHA_PLOAM_O5_OPERATION);
	bool reg = (!online &&
		    (p->line_state == 1 ||
		     p->ploam_state == AIROHA_PLOAM_O2_STANDBY ||
		     p->ploam_state == AIROHA_PLOAM_O3_SERIAL ||
		     p->ploam_state == AIROHA_PLOAM_O4_RANGING ||
		     p->ploam_state == AIROHA_PLOAM_O6_POPUP));
	bool los = (p->mode != AIROHA_PON_OFF && !online &&
		    (p->los_active ||
		     p->ploam_state == AIROHA_PLOAM_O7_EMERGENCY));

	if (p->led_online)
		led_trigger_event(p->led_online, online ? LED_FULL : LED_OFF);
	if (p->led_reg)
		led_trigger_event(p->led_reg, reg ? LED_FULL : LED_OFF);
	if (p->led_los)
		led_trigger_event(p->led_los, los ? LED_FULL : LED_OFF);
}

static bool xpon_has_serial(const struct airoha_xpon_dev *p)
{
	const u8 *s = p->auth.serial;

	return s[0] || s[1] || s[2] || s[3] || s[4] || s[5] || s[6] || s[7];
}

static bool xpon_auth_has_data_locked(const struct airoha_xpon_dev *p)
{
	return p->auth.loid[0] || p->auth.password[0] ||
	       p->auth.ploam_password_len > 0 || p->auth.reg_id_len > 0 ||
	       xpon_has_serial(p) || p->auth.reg_id || p->auth.vendor[0] ||
	       p->auth.onu_mac_override;
}

static void xpon_program_sn_unlocked(struct airoha_xpon_dev *p)
{
	const u8 *sn = p->auth.serial;
	u32 vid, vsn;

	if (xpon_mode_is_xg(p->mode)) {
		xpon_xg_program_identity_unlocked(p);
		return;
	}
	if (!xpon_has_serial(p))
		return;
	vid = ((u32)sn[0] << 24) | ((u32)sn[1] << 16) |
	      ((u32)sn[2] << 8) | (u32)sn[3];
	vsn = ((u32)sn[4] << 24) | ((u32)sn[5] << 16) |
	      ((u32)sn[6] << 8) | (u32)sn[7];

	if (p->mode == AIROHA_PON_GPON) {
		writel(vid, p->gpon + XPON_GPON_VENDOR_ID);
		writel(vsn, p->gpon + XPON_GPON_VS_SN);
	}
}

/*
 * Apply runtime pon0 MAC override under rtnl_lock().
 * Lock order across driver: rtnl_lock() -> p->lock (never reversed).
 */
static int xpon_apply_onu_mac(struct airoha_xpon_dev *p,
			      const u8 target_mac[ETH_ALEN])
{
	struct sockaddr_storage ss = { 0 };
	struct net_device *ndev;
	int ret;

	rtnl_lock();
	ndev = p->netdev;
	if (!ndev) {
		rtnl_unlock();
		return -ENODEV;
	}
	ss.ss_family = ndev->type;
	memcpy(ss.__data, target_mac, ETH_ALEN);
	ret = dev_set_mac_address(ndev, &ss, NULL);
	if (!ret) {
		mutex_lock(&p->lock);
		memcpy(p->auth.onu_mac, ndev->dev_addr, ETH_ALEN);
		p->auth.onu_mac_override = p->factory_mac_valid ?
			!ether_addr_equal(ndev->dev_addr, p->factory_mac) : true;
		p->auth.valid = xpon_auth_has_data_locked(p);
		mutex_unlock(&p->lock);
	}
	rtnl_unlock();
	return ret;
}

int xpon_auth_set(struct airoha_xpon_dev *p,
		  const struct airoha_xpon_auth_update *upd)
{
	u8 target_mac[ETH_ALEN];
	bool apply_mac = false;

	if (!p || !upd)
		return -EINVAL;
	if (upd->have_ploam_password &&
	    upd->ploam_password_len > AIROHA_NL_PLOAM_PASSWORD_LEN)
		return -EINVAL;
	if (upd->have_reg_id_bytes &&
	    upd->reg_id_len > AIROHA_NL_REG_ID_LEN)
		return -EINVAL;
	if (upd->have_serial && upd->serial_len > AIROHA_NL_SERIAL_NUMBER_LEN)
		return -EINVAL;
	if (upd->have_onu_mac) {
		if (!upd->onu_mac ||
		    (!is_zero_ether_addr(upd->onu_mac) &&
		     !is_valid_ether_addr(upd->onu_mac)))
			return -EINVAL;
		if (is_zero_ether_addr(upd->onu_mac)) {
			mutex_lock(&p->lock);
			if (p->factory_mac_valid) {
				memcpy(target_mac, p->factory_mac, ETH_ALEN);
				apply_mac = true;
			}
			mutex_unlock(&p->lock);
			if (!apply_mac)
				return -EOPNOTSUPP;
		} else {
			memcpy(target_mac, upd->onu_mac, ETH_ALEN);
			apply_mac = true;
		}
	}

	if (apply_mac) {
		int ret = xpon_apply_onu_mac(p, target_mac);

		if (ret)
			return ret;
	}

	mutex_lock(&p->lock);
	if (upd->loid)
		strscpy(p->auth.loid, upd->loid, sizeof(p->auth.loid));
	if (upd->password)
		strscpy(p->auth.password, upd->password, sizeof(p->auth.password));
	if (upd->have_ploam_password) {
		memset(p->auth.ploam_password, 0,
		       sizeof(p->auth.ploam_password));
		if (upd->ploam_password && upd->ploam_password_len > 0)
			memcpy(p->auth.ploam_password, upd->ploam_password,
			       upd->ploam_password_len);
		p->auth.ploam_password_len = (u8)upd->ploam_password_len;
	}
	if (upd->have_reg_id_bytes) {
		memset(p->auth.reg_id_bytes, 0, sizeof(p->auth.reg_id_bytes));
		if (upd->reg_id_bytes && upd->reg_id_len > 0)
			memcpy(p->auth.reg_id_bytes, upd->reg_id_bytes,
			       upd->reg_id_len);
		p->auth.reg_id_len = (u8)upd->reg_id_len;
		if (xpon_mode_is_xg(p->mode))
			xpon_xg_program_identity_unlocked(p);
	}
	if (upd->have_serial) {
		u8 sn[AIROHA_NL_SERIAL_NUMBER_LEN] = { 0 };

		if (upd->serial && upd->serial_len > 0)
			memcpy(sn, upd->serial, upd->serial_len);
		if (!memchr_inv(sn, 0, sizeof(sn)))
			memcpy(p->auth.serial, p->factory_serial,
			       sizeof(p->auth.serial));
		else
			memcpy(p->auth.serial, sn, sizeof(p->auth.serial));

		if (xpon_mode_is_xg(p->mode)) {
			xpon_xg_program_identity_unlocked(p);
		} else if (xpon_has_serial(p)) {
			xpon_program_sn_unlocked(p);
		} else if (p->mode == AIROHA_PON_GPON) {
			writel(0, p->gpon + XPON_GPON_VENDOR_ID);
			writel(0, p->gpon + XPON_GPON_VS_SN);
		}
	}
	if (upd->have_reg_id)
		p->auth.reg_id = upd->reg_id;
	if (upd->vendor)
		strscpy(p->auth.vendor, upd->vendor, sizeof(p->auth.vendor));
	p->auth.valid = xpon_auth_has_data_locked(p);
	mutex_unlock(&p->lock);
	return 0;
}

int xpon_tcont_bind(struct airoha_xpon_dev *p, u8 ch, u16 alloc_id,
		    u16 gem_or_llid, u16 outer_vid, bool valid)
{
	bool is_itu;
	int ret = 0;

	if (ch >= 32U)
		return -EINVAL;
	mutex_lock(&p->lock);
	is_itu = (p->mode == AIROHA_PON_GPON || xpon_mode_is_xg(p->mode));
	if (!valid) {
		if (is_itu && ch == 0 && p->omci_gem_set &&
		    p->tconts[0].gem_or_llid == p->omci_gem &&
		    gem_or_llid != p->omci_gem) {
			mutex_unlock(&p->lock);
			return 0;
		}
		ret = xpon_tcont_retire_unlocked(p, ch, true);
		mutex_unlock(&p->lock);
		return ret;
	}

	/*
	 * On GPON / XG(S)-PON, hardware T-CONT 0 holds the default OMCC
	 * (alloc_id == onu_id). Map data Alloc-IDs into the existing PLOAM-
	 * assigned slot (1..31) or allocate a free non-zero slot instead of
	 * clobbering OMCC slot 0.
	 */
	if (is_itu && alloc_id != 0) {
		u32 i;
		int match = -1, free_slot = -1;

		for (i = 1; i < 32; i++) {
			if (READ_ONCE(p->tconts[i].valid) &&
			    READ_ONCE(p->tconts[i].alloc_id) == alloc_id) {
				match = (int)i;
				break;
			}
			if (!READ_ONCE(p->tconts[i].valid) && free_slot < 0)
				free_slot = (int)i;
		}
		if (match >= 0) {
			ch = (u8)match;
		} else if (ch == 0 && p->onu_id != 0 &&
			   p->onu_id != XPON_XG_BROADCAST_ONU_ID &&
			   alloc_id != p->onu_id && free_slot >= 0) {
			ch = (u8)free_slot;
		}
	}

	p->tconts[ch].alloc_id = alloc_id;
	p->tconts[ch].gem_or_llid = gem_or_llid;
	p->tconts[ch].outer_vid = outer_vid;
	p->tconts[ch].pbit_override = 0xff;
	p->tconts[ch].ani_tpid = 0x8100;
	if (p->mode != AIROHA_PON_OFF) {
		ret = xpon_tcont_hw_write_unlocked(p, ch, alloc_id,
						   gem_or_llid, true);
	}
	if (!ret) {
		WRITE_ONCE(p->tconts[ch].valid, 1);
		smp_wmb();
	}
	mutex_unlock(&p->lock);
	return ret;
}

extern int airoha_ifc_set_omci_gem(u16 gem);

int xpon_omci_gem_set(struct airoha_xpon_dev *p, u16 gem)
{
	int (*set_fn)(u16);
	int ret = 0;

	if (gem >= 4096U)
		return -EINVAL;
	mutex_lock(&p->lock);
	p->omci_gem = gem;
	p->omci_gem_set = true;
	p->omci_channel = 0;
	if (p->mode == AIROHA_PON_GPON) {
		writel(gem & XPON_GPON_GEM_ID_MASK, p->gpon + XPON_GPON_OMCI_ID);
		ret = xpon_gpon_write_gem_unlocked(p, gem, true, false);
	} else if (xpon_mode_is_xg(p->mode)) {
		ret = xpon_xg_write_gem_unlocked(p, gem, true, true);
	}
	mutex_unlock(&p->lock);

	set_fn = symbol_get(airoha_ifc_set_omci_gem);
	if (set_fn) {
		set_fn(gem);
		symbol_put(airoha_ifc_set_omci_gem);
	}
	return ret;
}

int xpon_auth_get(struct airoha_xpon_dev *p,
		  struct airoha_xpon_auth_snapshot *out)
{
	mutex_lock(&p->lock);
	memset(out, 0, sizeof(*out));
	strscpy(out->loid, p->auth.loid, sizeof(out->loid));
	strscpy(out->password, p->auth.password, sizeof(out->password));
	out->ploam_password_len = min_t(u8, p->auth.ploam_password_len,
					AIROHA_NL_PLOAM_PASSWORD_LEN);
	if (out->ploam_password_len)
		memcpy(out->ploam_password, p->auth.ploam_password,
		       out->ploam_password_len);
	out->reg_id_len = min_t(u8, p->auth.reg_id_len, AIROHA_NL_REG_ID_LEN);
	if (out->reg_id_len)
		memcpy(out->reg_id_bytes, p->auth.reg_id_bytes,
		       out->reg_id_len);
	memcpy(out->serial, p->auth.serial, sizeof(out->serial));
	out->reg_id = p->auth.reg_id;
	strscpy(out->vendor, p->auth.vendor, sizeof(out->vendor));
	memcpy(out->onu_mac, p->auth.onu_mac, sizeof(out->onu_mac));
	memcpy(out->factory_mac, p->factory_mac, sizeof(out->factory_mac));
	out->onu_mac_override = p->auth.onu_mac_override ? 1 : 0;
	out->valid = p->auth.valid ? 1 : 0;
	mutex_unlock(&p->lock);
	return 0;
}

int xpon_tconts_get(struct airoha_xpon_dev *p,
		    struct airoha_xpon_tcont_snapshot *out)
{
	int i;

	mutex_lock(&p->lock);
	for (i = 0; i < 32; i++) {
		out[i].channel = i;
		out[i].gem_or_llid = p->tconts[i].gem_or_llid;
		out[i].outer_vid = p->tconts[i].outer_vid;
		out[i].valid = p->tconts[i].valid ? 1 : 0;
	}
	mutex_unlock(&p->lock);
	return 0;
}

static u64 xpon_fe_read_u64(void __iomem *fe, u32 reg_hi, u32 reg_lo)
{
	u32 hi, lo, hi2;

	do {
		hi = readl(fe + reg_hi);
		lo = readl(fe + reg_lo);
		hi2 = readl(fe + reg_hi);
	} while (hi != hi2);

	return ((u64)hi << 32) | lo;
}

static u64 xpon_mib_update_u64(u64 raw, u64 *base, u64 *last)
{
	if (raw < *last)
		*base += *last;
	*last = raw;
	return *base + raw;
}

static void xpon_mib_update_u32(u32 val, bool primed, u32 *prev, u64 *acc)
{
	if (!primed)
		*acc = val;
	else
		*acc += (u32)(val - *prev);
	*prev = val;
}

static void xpon_collect_stats64(struct airoha_xpon_dev *p,
				 struct net_device *ndev,
				 struct rtnl_link_stats64 *stats)
{
	u64 sw_tx_pkts = ndev ? READ_ONCE(ndev->stats.tx_packets) : 0;
	u64 sw_tx_bytes = ndev ? READ_ONCE(ndev->stats.tx_bytes) : 0;
	u64 sw_rx_pkts = ndev ? READ_ONCE(ndev->stats.rx_packets) : 0;
	u64 sw_rx_bytes = ndev ? READ_ONCE(ndev->stats.rx_bytes) : 0;
	u64 sw_tx_drops = ndev ? READ_ONCE(ndev->stats.tx_dropped) : 0;
	u64 sw_tx_errs = ndev ? READ_ONCE(ndev->stats.tx_errors) : 0;
	void __iomem *fe = (p && p->bus) ? p->bus->fe_base : NULL;

	if (fe) {
		struct airoha_xpon_hw_mib *m = &p->hw_mib;
		u64 hw_tx_pkts, hw_tx_bytes, hw_rx_pkts, hw_rx_bytes;

		spin_lock_bh(&p->mib_lock);
		hw_tx_pkts = xpon_mib_update_u64(
			xpon_fe_read_u64(fe, AIROHA_FE_GDMA2_TX_OK_PKT_H_REG,
					 AIROHA_FE_GDMA2_TX_OK_PKT_L_REG),
			&m->tx_ok_pkts_base, &m->tx_ok_pkts_last);
		hw_tx_bytes = xpon_mib_update_u64(
			xpon_fe_read_u64(fe, AIROHA_FE_GDMA2_TX_OK_BYTE_H_REG,
					 AIROHA_FE_GDMA2_TX_OK_BYTE_L_REG),
			&m->tx_ok_bytes_base, &m->tx_ok_bytes_last);
		hw_rx_pkts = xpon_mib_update_u64(
			xpon_fe_read_u64(fe, AIROHA_FE_GDMA2_RX_OK_PKT_H_REG,
					 AIROHA_FE_GDMA2_RX_OK_PKT_L_REG),
			&m->rx_ok_pkts_base, &m->rx_ok_pkts_last);
		hw_rx_bytes = xpon_mib_update_u64(
			xpon_fe_read_u64(fe, AIROHA_FE_GDMA2_RX_OK_BYTE_H_REG,
					 AIROHA_FE_GDMA2_RX_OK_BYTE_L_REG),
			&m->rx_ok_bytes_base, &m->rx_ok_bytes_last);

		xpon_mib_update_u32(readl(fe + AIROHA_FE_GDMA2_TX_DROP_REG),
				    m->primed, &m->prev_tx_drops, &m->tx_drops);
		xpon_mib_update_u32(readl(fe + AIROHA_FE_GDMA2_RX_DROP_REG),
				    m->primed, &m->prev_rx_drops, &m->rx_drops);
		xpon_mib_update_u32(readl(fe + AIROHA_FE_GDMA2_RX_ERRDROP_REG),
				    m->primed, &m->prev_rx_errors, &m->rx_errors);
		xpon_mib_update_u32(readl(fe + AIROHA_FE_GDMA2_RX_OVDROPCNT_REG),
				    m->primed, &m->prev_rx_over_errors,
				    &m->rx_over_errors);
		xpon_mib_update_u32(readl(fe + AIROHA_FE_GDMA2_RX_CRC_ERR_REG),
				    m->primed, &m->prev_rx_crc_errors,
				    &m->rx_crc_errors);
		xpon_mib_update_u32(readl(fe + AIROHA_FE_GDMA2_RX_MC_REG),
				    m->primed, &m->prev_rx_multicast,
				    &m->rx_multicast);
		m->primed = true;

		stats->tx_packets = max(hw_tx_pkts, sw_tx_pkts);
		stats->tx_bytes = max(hw_tx_bytes, sw_tx_bytes);
		stats->rx_packets = max(hw_rx_pkts, sw_rx_pkts);
		stats->rx_bytes = max(hw_rx_bytes, sw_rx_bytes);
		stats->tx_dropped = m->tx_drops + sw_tx_drops;
		stats->tx_errors = sw_tx_errs;
		stats->rx_dropped = m->rx_drops;
		stats->rx_errors = m->rx_errors;
		stats->rx_over_errors = m->rx_over_errors;
		stats->rx_crc_errors = m->rx_crc_errors;
		stats->multicast = m->rx_multicast;
		spin_unlock_bh(&p->mib_lock);
		return;
	}

	stats->tx_packets = sw_tx_pkts;
	stats->tx_bytes = sw_tx_bytes;
	stats->rx_packets = sw_rx_pkts;
	stats->rx_bytes = sw_rx_bytes;
	stats->tx_dropped = sw_tx_drops;
	stats->tx_errors = sw_tx_errs;
}

int xpon_stats_get(struct airoha_xpon_dev *p,
		   struct airoha_xpon_stats_snapshot *out)
{
	struct rtnl_link_stats64 st;

	memset(out, 0, sizeof(*out));
	if (!p->netdev)
		return 0;
	memset(&st, 0, sizeof(st));
	xpon_collect_stats64(p, p->netdev, &st);
	out->tx_packets = st.tx_packets;
	out->tx_bytes = st.tx_bytes;
	out->rx_packets = st.rx_packets;
	out->rx_bytes = st.rx_bytes;
	return 0;
}

/* -------------------------------------------------------------------------
 * MAC interrupt setup and PLOAM / MPCP handling
 * ------------------------------------------------------------------------- */
static void xpon_irq_program(struct airoha_xpon_dev *p,
			     enum airoha_pon_mode mode, bool enable)
{
	u32 en;

	switch (mode) {
	case AIROHA_PON_GPON:
		en = XPON_INT_PLOAMD_RECV | XPON_INT_PLOAMU_SEND |
		     XPON_INT_AES_KEY_SWITCH_DONE;
		writel(enable ? 0xffffffffU : 0, p->gpon + XPON_GPON_INT_STATUS);
		writel(enable ? en : 0, p->gpon + XPON_GPON_INT_ENABLE);
		break;
	case AIROHA_PON_XGPON:
	case AIROHA_PON_XGSPON: {
		u32 err_mask = READ_ONCE(xgpon_mbi_recovery) ?
			       READ_ONCE(xgpon_mbi_err_mask) : 0U;

		/*
		 * Keep AES_KEY_SWITCH_DONE (bit 7) and KEY_CAL_DONE (bit 20)
		 * masked out of INT_ENABLE so polled hardware completions in
		 * xpon_xgpon.c are never raced by the IRQ handler.
		 */
		en = XPON_XG_INT_ACTIVATION_MASK | err_mask;
		if (READ_ONCE(xgpon_tx_late_resync))
			en |= XPON_XG_INT_TX_ERR;
		if (enable) {
			writel(READ_ONCE(xgpon_rx_mbi_drop) ?
			       XPON_XG_RX_MBI_FIFO_DROP_BIT : 0U,
			       p->xgpon + XPON_XG_RX_MBI_FIFO_DROP_EN);
			writel(0xffffffffU, p->xgpon + XPON_XG_FIFO_ERR_STS);
			writel(0xffffffffU, p->xgpon + XPON_XG_TX_ERR_STS);
			writel(0xffffffffU, p->xgpon + XPON_XG_RX_ERR_STS);
			writel(0xffffffffU, p->xgpon + XPON_XG_DBG_BWM_CHK_STS);
		}
		writel(enable ? (en | XPON_XG_INT_BWM_ERR | XPON_XG_INT_RX_ERR) : 0,
		       p->xgpon + XPON_XG_INT_STATUS);
		writel(enable ? en : 0, p->xgpon + XPON_XG_INT_ENABLE);
		break;
	}
	case AIROHA_PON_EPON_1G:
	case AIROHA_PON_10GEPON_ASY:
	case AIROHA_PON_10GEPON_SYM: {
		u32 en2 = READ_ONCE(epon_recovery) ?
			  (READ_ONCE(epon_mac_err_mask) & XPON_EPON_INT2_ERR_MASK) : 0U;

		en = XPON_EPON_INT_DISCOVERY_GATE |
		     XPON_EPON_INT_LLID0_REGISTER |
		     XPON_EPON_INT_MPCP_TIMEOUT |
		     XPON_EPON_INT_REG_REQ_DONE |
		     XPON_EPON_INT_REG_ACK_DONE;
		if (READ_ONCE(epon_recovery))
			en |= XPON_EPON_INT_ERR_MASK;
		atomic_set(&p->epon_irq_pending, 0);
		atomic_set(&p->epon_irq2_pending, 0);
		atomic_set(&p->epon_exc_pending, 0);
		if (enable) {
			writel(0xffffffffU, p->epon + XPON_EPON_EXC_STS);
			writel(0xffffffffU, p->epon + XPON_EPON_INT_STS2);
		}
		writel(enable ? 0xffffffffU : 0, p->epon + XPON_EPON_INT_STATUS);
		writel(enable ? en2 : 0, p->epon + XPON_EPON_INT_EN2);
		writel(enable ? en : 0, p->epon + XPON_EPON_INT_EN);
		break;
	}
	default:
		break;
	}
}

static int xpon_ploam_assign_locked(struct airoha_xpon_dev *p, u16 alloc_id)
{
	u32 ch, start, limit;
	int ret;

	limit = (p->mode == AIROHA_PON_GPON) ? 16 : 32;
	start = (p->onu_id && alloc_id != p->onu_id) ? 1 : 0;
	for (ch = start; ch < limit; ch++) {
		if (READ_ONCE(p->tconts[ch].valid) &&
		    READ_ONCE(p->tconts[ch].alloc_id) == alloc_id)
			return 0; /* already assigned */
	}
	for (ch = start; ch < limit; ch++) {
		if (!READ_ONCE(p->tconts[ch].valid))
			break;
	}
	if (ch == limit)
		return -ENOSPC;

	ret = xpon_tcont_hw_write_unlocked(p, ch, alloc_id, 0, true);
	if (ret)
		return ret;

	memset(&p->tconts[ch], 0, sizeof(p->tconts[ch]));
	p->tconts[ch].alloc_id = alloc_id;
	p->tconts[ch].gem_or_llid = 0;
	p->tconts[ch].default_qid = 0;
	p->tconts[ch].pbit_override = 0xff;
	p->tconts[ch].ani_tpid = 0x8100;
	WRITE_ONCE(p->tconts[ch].valid, 1);
	smp_wmb();

	if (p->line_state != 2) {
		p->line_state = 2;
		p->ploam_state = AIROHA_PLOAM_O5_OPERATION; /* O5 operational */
		if (p->netdev)
			netif_carrier_on(p->netdev);
		xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_UP, ch,
				   alloc_id);
	}
	return 0;
}

static int xpon_ploam_deassign_locked(struct airoha_xpon_dev *p, u16 alloc_id)
{
	int ch, ret;

	for (ch = 0; ch < 32; ch++) {
		if (!READ_ONCE(p->tconts[ch].valid) ||
		    READ_ONCE(p->tconts[ch].alloc_id) != alloc_id)
			continue;
		ret = xpon_tcont_retire_unlocked(p, (u8)ch, true);
		if (ret)
			return ret;
		xpon_netlink_event(p, AIROHA_XPON_EVENT_TCONT_RETIRED, ch,
				   alloc_id);
		return 0;
	}
	return -ENOENT;
}

/*
 * Push an upstream ITU-T G.984.3 GPON PLOAM message (3 words / 12 bytes)
 * into the GPON PLOAMU hardware TX FIFO. Caller holds p->lock.
 */
static int xpon_gpon_ploamu_send_locked(struct airoha_xpon_dev *p,
					const u8 buf[12])
{
	u32 avail = readl(p->gpon + XPON_GPON_PLOAMU_FIFO) &
		    XPON_PLOAMU_FIFO_AVAIL_MASK;
	u32 i;

	if (avail < 3U)
		return -ENOSPC;

	for (i = 0; i < 3U; i++)
		writel(get_unaligned_be32(buf + i * 4),
		       p->gpon + XPON_GPON_PLOAMU_WDATA);
	wmb();
	return 0;
}

static void xpon_gpon_ploamu_tx_sn_locked(struct airoha_xpon_dev *p)
{
	u8 m[12] = { 0 };
	u16 rnd;

	if (!xpon_has_serial(p))
		return;
	get_random_bytes(&rnd, sizeof(rnd));

	/* ITU-T G.984.3 Serial_Number_ONU (0x01): broadcast ONU-ID 0xff */
	m[0] = 0xff;
	m[1] = XPON_PLOAMU_MSG_SERIAL_NUMBER;
	memcpy(&m[2], p->auth.serial, 8);
	m[10] = (rnd >> 8) & 0xff;
	m[11] = (rnd & 0xfc) | 0x01;
	xpon_gpon_ploamu_send_locked(p, m);
}

static void xpon_gpon_ploamu_tx_pwd_locked(struct airoha_xpon_dev *p)
{
	u8 m[12] = { 0 };
	size_t plen = min_t(size_t, p->auth.ploam_password_len,
			    AIROHA_NL_PLOAM_PASSWORD_LEN);

	/* ITU-T G.984.3 Password (0x02): 10-byte password field */
	m[0] = p->onu_id & 0xff;
	m[1] = XPON_PLOAMU_MSG_REGISTRATION;
	if (plen > 0)
		memcpy(&m[2], p->auth.ploam_password, plen);
	xpon_gpon_ploamu_send_locked(p, m);
}

static void xpon_gpon_ploamu_tx_ack_locked(struct airoha_xpon_dev *p,
					   u8 dm_id, const u8 *dm_raw)
{
	u8 m[12] = { 0 };

	m[0] = p->onu_id & 0xff;
	m[1] = XPON_PLOAMU_MSG_ACKNOWLEDGE;
	m[2] = dm_id;
	if (dm_raw)
		memcpy(&m[3], &dm_raw[2], 9U);
	xpon_gpon_ploamu_send_locked(p, m);
}

static void xpon_gpon_ploamu_tx_key_locked(struct airoha_xpon_dev *p)
{
	u32 key[4];
	u8 raw_key[16];
	u8 m[12] = { 0 };
	int i;

	get_random_bytes(key, sizeof(key));
	for (i = 0; i < 4; i++) {
		put_unaligned_be32(key[i], raw_key + i * 4);
		writel(key[i], p->gpon + XPON_GPON_AES_SHADOW_KEY0 + i * 4U);
	}
	wmb();

	/* G.984.3 Encryption_Key (0x05) carries 128-bit key across frag 0 & 1 */
	m[0] = p->onu_id & 0xff;
	m[1] = XPON_PLOAMU_MSG_KEY_REPORT;
	m[2] = p->ploam_seq;
	m[3] = 0;
	memcpy(&m[4], &raw_key[0], 8U);
	xpon_gpon_ploamu_send_locked(p, m);

	m[3] = 1;
	memcpy(&m[4], &raw_key[8], 8U);
	xpon_gpon_ploamu_send_locked(p, m);
	p->ploam_seq++;
	memzero_explicit(key, sizeof(key));
	memzero_explicit(raw_key, sizeof(raw_key));
}

static void xpon_handle_gpon_ploam(struct airoha_xpon_dev *p)
{
	int msg;

	for (msg = 0; msg < 16; msg++) {
		u8 b[12];
		u32 status, i;
		u16 alloc_id;
		u8 dst_onu, msg_id, type;

		status = readl(p->gpon + XPON_GPON_PLOAMD_FIFO);
		if ((status & XPON_PLOAMD_FIFO_USED_MASK) < 3U)
			break;
		for (i = 0; i < 3U; i++)
			put_unaligned_be32(readl(p->gpon + XPON_GPON_PLOAMD_RDATA),
					   b + i * 4);

		dst_onu = b[0];
		msg_id = b[1];
		alloc_id = ((u16)b[2] << 4) | ((b[3] >> 4) & 0x0f);
		type = b[4];
		if (dst_onu != 0xffU && dst_onu != (p->onu_id & 0xffU))
			continue;

		switch (msg_id) {
		case XPON_PLOAM_MSG_OVERHEAD_PROFILE: {
			const struct airoha_pon_phy_ops *phy_ops;
			bool pinned = false;
			u32 pre = ((u32)b[2] << 24) | ((u32)b[3] << 16) |
				  ((u32)b[4] << 8) | (u32)b[5];
			u32 del = ((u32)b[6] << 16) | ((u32)b[7] << 8) |
				  (u32)b[8];

			phy_ops = xpon_phy_get_ops_pinned(p->dev, &pinned);
			if (phy_ops && phy_ops->set_gpon_overhead)
				phy_ops->set_gpon_overhead(pre, del, 0);
			if (pinned)
				xpon_phy_put_ops_pinned();

			if (p->line_state == 0) {
				if (xpon_has_serial(p)) {
					if (p->ploam_state < AIROHA_PLOAM_O3_SERIAL)
						p->ploam_state = AIROHA_PLOAM_O3_SERIAL;
					xpon_gpon_ploamu_tx_sn_locked(p);
				} else if (p->ploam_state < AIROHA_PLOAM_O2_STANDBY) {
					p->ploam_state = AIROHA_PLOAM_O2_STANDBY;
				}
			}
			break;
		}
		case XPON_PLOAM_MSG_ASSIGN_ONU_ID:
			if (xpon_has_serial(p) &&
			    memcmp(&b[3], p->auth.serial, 8) != 0)
				break;
			writel(b[2] | XPON_GPON_ONU_ID_VLD,
			       p->gpon + XPON_GPON_ONU_ID);
			p->onu_id = b[2];
			p->line_state = 1; /* O4 ranging */
			p->ploam_state = AIROHA_PLOAM_O4_RANGING;
			break;
		case XPON_PLOAM_MSG_REQ_REGISTRATION:
			xpon_gpon_ploamu_tx_pwd_locked(p);
			break;
		case XPON_PLOAM_MSG_RANGING_TIME:
			if (p->line_state < 2) {
				p->line_state = 2; /* O5 operational */
				if (p->netdev)
					netif_carrier_on(p->netdev);
				xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_UP,
						   0, p->onu_id);
			}
			p->ploam_state = AIROHA_PLOAM_O5_OPERATION;
			break;
		case XPON_PLOAM_MSG_ASSIGN_ALLOC_ID:
			if (type == XPON_PLOAM_ALLOC_ASSIGN) {
				if (xpon_ploam_assign_locked(p, alloc_id))
					dev_warn(p->dev,
						 "GPON Assign_Alloc-ID %u failed\n",
						 alloc_id);
			} else if (type == XPON_PLOAM_ALLOC_DEASSIGN) {
				if (xpon_ploam_deassign_locked(p, alloc_id))
					dev_warn(p->dev,
						 "GPON Deassign_Alloc-ID %u failed\n",
						 alloc_id);
			}
			xpon_gpon_ploamu_tx_ack_locked(p, msg_id, b);
			break;
		case XPON_PLOAM_MSG_CFG_PORT_ID: {
			bool act = !!(b[2] & 0x01U);
			u16 port_id = ((u16)b[3] << 4) | ((b[4] >> 4) & 0x0fU);

			if (act)
				writel(port_id & XPON_GPON_GEM_ID_MASK,
				       p->gpon + XPON_GPON_OMCI_ID);
			xpon_gpon_write_gem_unlocked(p, port_id, act, false);
			p->omci_gem = act ? port_id : 0;
			p->omci_gem_set = act;
			p->omci_channel = 0;
			if (act) {
				memset(&p->tconts[0], 0, sizeof(p->tconts[0]));
				p->tconts[0].alloc_id = p->onu_id;
				p->tconts[0].gem_or_llid = port_id;
				p->tconts[0].pbit_override = 0xff;
				p->tconts[0].ani_tpid = 0x8100;
				WRITE_ONCE(p->tconts[0].valid, 1);
				smp_wmb();
			}
			xpon_gpon_ploamu_tx_ack_locked(p, msg_id, b);
			break;
		}
		case XPON_PLOAM_MSG_ENC_PORT_ID: {
			if (!(b[2] & 0x02U)) {
				bool enc = !!(b[2] & 0x01U);
				u16 port_id = ((u16)b[3] << 4) |
					      ((b[4] >> 4) & 0x0fU);

				xpon_gpon_write_gem_unlocked(p, port_id, true,
							     enc);
			}
			xpon_gpon_ploamu_tx_ack_locked(p, msg_id, b);
			break;
		}
		case XPON_PLOAM_MSG_KEY_SWITCH_TIME:
			writel(readl(p->gpon + XPON_GPON_AES_KEY_SWITCH) | BIT(0),
			       p->gpon + XPON_GPON_AES_KEY_SWITCH);
			xpon_gpon_ploamu_tx_ack_locked(p, msg_id, b);
			break;
		case XPON_PLOAM_MSG_KEY_CONTROL:
			xpon_gpon_ploamu_tx_key_locked(p);
			break;
		case XPON_PLOAM_MSG_DISABLE_SN:
			if (b[2] != 0xffU)
				break;
			if (xpon_has_serial(p) &&
			    memcmp(&b[3], p->auth.serial, 8) != 0)
				break;
			if (p->line_state == 2)
				xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN,
						   msg_id, 0);
			p->line_state = 0;
			p->ploam_state = AIROHA_PLOAM_O7_EMERGENCY;
			p->onu_id = 0;
			if (p->netdev)
				netif_carrier_off(p->netdev);
			writel(0, p->gpon + XPON_GPON_ONU_ID);
			break;
		case XPON_PLOAM_MSG_DEACTIVATE_ONU:
			if (p->line_state == 2)
				xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN,
						   msg_id, 0);
			p->line_state = 0;
			p->ploam_state = AIROHA_PLOAM_O1_INITIAL;
			p->onu_id = 0;
			if (p->netdev)
				netif_carrier_off(p->netdev);
			writel(0, p->gpon + XPON_GPON_ONU_ID);
			break;
		default:
			break;
		}
	}
}

static void xpon_epon_program_mac_unlocked(struct airoha_xpon_dev *p,
					   const u8 mac[ETH_ALEN])
{
	u32 val, lo, hi;

	if (!p->epon || !mac || !is_valid_ether_addr(mac))
		return;

	lo = ((u32)mac[2] << 24) | ((u32)mac[3] << 16) |
	     ((u32)mac[4] << 8) | (u32)mac[5];
	hi = ((u32)mac[0] << 8) | (u32)mac[1];

	readl_poll_timeout_atomic(p->epon + XPON_EPON_MAC_ADDR_CFG, val,
				  !(val & XPON_EPON_MAC_CFG_BUSY), 1, 1000);
	writel(lo, p->epon + XPON_EPON_MAC_ADDR_VALUE);
	writel(XPON_EPON_MAC_CFG_WRITE, p->epon + XPON_EPON_MAC_ADDR_CFG);
	readl_poll_timeout_atomic(p->epon + XPON_EPON_MAC_ADDR_CFG, val,
				  !(val & XPON_EPON_MAC_CFG_BUSY), 1, 1000);

	writel(hi, p->epon + XPON_EPON_MAC_ADDR_VALUE);
	writel(XPON_EPON_MAC_CFG_WRITE | XPON_EPON_MAC_CFG_DW1,
	       p->epon + XPON_EPON_MAC_ADDR_CFG);
	readl_poll_timeout_atomic(p->epon + XPON_EPON_MAC_ADDR_CFG, val,
				  !(val & XPON_EPON_MAC_CFG_BUSY), 1, 1000);
}

static void xpon_epon_set_llid0_state_unlocked(struct airoha_xpon_dev *p,
					       u32 state)
{
	u32 sts;

	sts = readl(p->epon + XPON_EPON_LLID0_DSCVRY_STS);
	sts = (sts & ~XPON_EPON_LLID_STS_STATE_MASK) |
	      ((state & 0x3U) << XPON_EPON_LLID_STS_STATE_SHIFT);
	writel(sts, p->epon + XPON_EPON_LLID0_DSCVRY_STS);
	atomic_set(&p->epon_reg_state, (int)state);
}

static void xpon_epon_reset_llid0_unlocked(struct airoha_xpon_dev *p,
					   bool arm_registering)
{
	xpon_epon_set_llid0_state_unlocked(p, XPON_EPON_LLID_STATE_UNREG);
	if (arm_registering)
		xpon_epon_set_llid0_state_unlocked(p, XPON_EPON_LLID_STATE_REGING);
}

/*
 * Clean-room EN7581 EPON / 10G-EPON MAC reset and parameter initialization.
 * Caller holds p->lock; PHY/PCS must already be configured for @mode.
 */
static void xpon_epon_mac_init_unlocked(struct airoha_xpon_dev *p, u32 mode)
{
	const u8 *mac = (p->netdev && is_valid_ether_addr(p->netdev->dev_addr)) ?
			p->netdev->dev_addr : p->auth.onu_mac;
	u32 v;

	/* 1. Pulse SCU PON MAC reset, hold EPON logic reset while loading timing. */
	v = readl(p->scu + XPON_SCU_RSTCTRL1);
	writel(v | XPON_SCU_PON_MAC_RST, p->scu + XPON_SCU_RSTCTRL1);
	udelay(2);
	writel(v & ~XPON_SCU_PON_MAC_RST, p->scu + XPON_SCU_RSTCTRL1);
	udelay(2);

	v = readl(p->scu + XPON_SCU_SSR3);
	writel(v | XPON_SCU_EPON_LOGIC_RST, p->scu + XPON_SCU_SSR3);
	udelay(2);

	writel(0x0000fff6U, p->epon + XPON_EPON_TRX_ADJ_TIME1);
	writel(mode == AIROHA_PON_EPON_1G ? 0x00000018U : 0x00000006U,
	       p->epon + XPON_EPON_TRX_ADJ_TIME2);
	writel(XPON_EPON_TXFETCH_CFG_DEFAULT, p->epon + XPON_EPON_TXFETCH_CFG);

	/* 2. Release EPON logic reset. */
	v = readl(p->scu + XPON_SCU_SSR3);
	writel(v & ~XPON_SCU_EPON_LOGIC_RST, p->scu + XPON_SCU_SSR3);
	udelay(2);

	/* 3. Global burst mode, 10G/1G upstream rate selector, reporting & RTT. */
	v = readl(p->epon + XPON_EPON_GLB_CFG);
	v &= ~(XPON_EPON_TX_STOP_BITS | XPON_EPON_RX_STOP_BITS);
	v |= XPON_EPON_GLB_DISCV_BURST_EN;
	writel(v, p->epon + XPON_EPON_GLB_CFG);

	v = readl(p->epon + XPON_EPON_GLB_CFG2);
	if (mode == AIROHA_PON_10GEPON_SYM)
		v |= XPON_EPON_GLB2_U10G_TXMODE;
	else
		v &= ~XPON_EPON_GLB2_U10G_TXMODE;
	writel(v, p->epon + XPON_EPON_GLB_CFG2);

	writel(0x0000ffffU, p->epon + XPON_EPON_RPT_BMAP);
	writel(0x00000001U, p->epon + XPON_EPON_RPT_CFG);
	writel(XPON_EPON_MPCP_SYNC_UPD_EN | XPON_EPON_MPCP_TMOUT_1S,
	       p->epon + XPON_EPON_MPCP_TMOUT_INTVL);

	v = readl(p->epon + XPON_EPON_TX_CAL_CNST);
	v = (v & ~XPON_EPON_TX_CAL_OVRHD_MASK) | 8U;
	writel(v, p->epon + XPON_EPON_TX_CAL_CNST);

	if (mode == AIROHA_PON_10GEPON_ASY || mode == AIROHA_PON_10GEPON_SYM) {
		v = readl(p->epon + XPON_EPON_TRX_ADJ_TIME4);
		v = (v & ~XPON_EPON_TRX_ADJ4_D10G_MASK) |
		    (XPON_EPON_TRX_ADJ4_D10G_VAL << XPON_EPON_TRX_ADJ4_D10G_SHIFT);
		writel(v, p->epon + XPON_EPON_TRX_ADJ_TIME4);
	}
	if (mode == AIROHA_PON_10GEPON_SYM) {
		v = readl(p->epon + XPON_EPON_TRX_ADJ_TIME3);
		v = (v & ~XPON_EPON_TRX_ADJ3_U10G_MASK) | XPON_EPON_TRX_ADJ3_U10G_VAL;
		writel(v, p->epon + XPON_EPON_TRX_ADJ_TIME3);
	}

	/* 4. Program ONU MAC into LLID0 table and arm MPCP discovery state. */
	xpon_epon_program_mac_unlocked(p, mac);

	p->epon_sync_time = XPON_EPON_SYNC_TIME_DEFAULT;
	p->epon_disc_retry = 0;
	p->epon_nack_until = 0;
	atomic_set(&p->epon_nack_active, 0);
	atomic_set(&p->epon_unanswered_reqs, 0);
	p->epon_burst_wedge = false;
	xpon_epon_reset_llid0_unlocked(p, true);

	dev_info(p->dev,
		 "EPON/10G-EPON MAC initialized (mode=%u mac=%pM glb_cfg=0x%08x glb_cfg2=0x%08x llid0_sts=0x%08x)\n",
		 mode, mac,
		 readl(p->epon + XPON_EPON_GLB_CFG),
		 readl(p->epon + XPON_EPON_GLB_CFG2),
		 readl(p->epon + XPON_EPON_LLID0_DSCVRY_STS));
}

static void xpon_epon_drop_link_unlocked(struct airoha_xpon_dev *p, u32 reason)
{
	bool was_up = (p->line_state == 2);

	WRITE_ONCE(p->tconts[0].valid, 0);
	smp_wmb();
	if (p->netdev)
		netif_carrier_off(p->netdev);
	p->onu_id = 0;
	p->line_state = 1;
	p->ploam_state = AIROHA_EPON_LINK_REGISTERING;
	p->epon_disc_retry = 0;
	writel(readl(p->epon + XPON_EPON_MPCP_TMOUT_INTVL) |
	       XPON_EPON_MPCP_SYNC_UPD_EN,
	       p->epon + XPON_EPON_MPCP_TMOUT_INTVL);
	xpon_epon_reset_llid0_unlocked(p, true);
	if (was_up)
		xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN, reason, 0);
}

static void xpon_handle_epon(struct airoha_xpon_dev *p, u32 status, u32 status2,
			     u32 exc_sts)
{
	u32 err1 = status & XPON_EPON_INT_ERR_MASK;
	u32 err2 = status2 & XPON_EPON_INT2_ERR_MASK;

	if (status & XPON_EPON_INT_DISCOVERY_GATE) {
		if (p->line_state == 0) {
			p->line_state = 1;
			p->ploam_state = AIROHA_EPON_LINK_REGISTERING;
		}
	}

	if (status & XPON_EPON_INT_REG_REQ_DONE) {
		/* Lock sync_time once REGISTER_REQ burst has been transmitted. */
		u32 tmout = readl(p->epon + XPON_EPON_MPCP_TMOUT_INTVL);

		if (tmout & XPON_EPON_MPCP_SYNC_UPD_EN)
			writel(tmout & ~XPON_EPON_MPCP_SYNC_UPD_EN,
			       p->epon + XPON_EPON_MPCP_TMOUT_INTVL);
	}

	if (status & XPON_EPON_INT_LLID0_REGISTER) {
		u32 sts = readl(p->epon + XPON_EPON_LLID0_DSCVRY_STS);
		u32 flag = (sts & XPON_EPON_LLID_STS_FLAG_MASK) >>
			   XPON_EPON_LLID_STS_FLAG_SHIFT;
		bool valid = !!(sts & XPON_EPON_LLID_STS_VALID);
		u16 llid = (u16)(sts & XPON_EPON_LLID_STS_VAL_MASK);

		/* Any OLT MPCP REGISTER/DEREG/NACK proves bursts reached the OLT. */
		atomic_set(&p->epon_unanswered_reqs, 0);
		p->epon_burst_wedge = false;

		if ((flag == XPON_EPON_REG_FLAG_ACK ||
		     flag == XPON_EPON_REG_FLAG_REREG) && valid) {
			p->onu_id = llid;
			p->epon_reg_acks++;
			writel(XPON_EPON_DSCVRY_CMD_REG_ACK |
			       XPON_EPON_DSCVRY_CMD_DONE |
			       XPON_EPON_DSCVRY_ACK_FLAG,
			       p->epon + XPON_EPON_LLID_DSCVRY_CTRL);
			dev_info_ratelimited(p->dev,
				"EPON/10G-EPON MPCP REGISTER(flag=%u) -> llid=0x%04x, sent REGISTER_ACK\n",
				flag, llid);
		} else if (flag == XPON_EPON_REG_FLAG_DEREG) {
			p->epon_dereg_cnt++;
			dev_info_ratelimited(p->dev,
				"EPON/10G-EPON MPCP DEREGISTER from OLT (sts=0x%08x)\n",
				sts);
			xpon_epon_drop_link_unlocked(p, XPON_EPON_EXC_DEREGISTER);
		} else if (flag == XPON_EPON_REG_FLAG_NACK) {
			p->epon_nack_cnt++;
			p->epon_nack_until = jiffies + 60 * HZ;
			atomic_set(&p->epon_nack_active, 1);
			dev_warn_ratelimited(p->dev,
				"EPON/10G-EPON MPCP REGISTER NACK from OLT (sts=0x%08x); backing off 60s\n",
				sts);
			xpon_epon_drop_link_unlocked(p, XPON_EPON_EXC_REG_NACK);
		}
	}

	if (status & XPON_EPON_INT_REG_ACK_DONE) {
		u32 sts = readl(p->epon + XPON_EPON_LLID0_DSCVRY_STS);
		u16 llid = (u16)(sts & XPON_EPON_LLID_STS_VAL_MASK);

		if (sts & XPON_EPON_LLID_STS_VALID) {
			atomic_set(&p->epon_unanswered_reqs, 0);
			p->epon_burst_wedge = false;
			xpon_epon_set_llid0_state_unlocked(
				p, XPON_EPON_LLID_STATE_REGED);
			p->onu_id = llid;
			p->ploam_state = AIROHA_EPON_LINK_OPERATIONAL;
			p->epon_reopen_strikes = 0;
			p->epon_reopen_armed = false;
			p->epon_force_reinit = false;
			p->epon_stall_since = 0;

			memset(&p->tconts[0], 0, sizeof(p->tconts[0]));
			p->tconts[0].alloc_id = llid;
			p->tconts[0].gem_or_llid = llid;
			p->tconts[0].pbit_override = 0xff;
			p->tconts[0].ani_tpid = 0x8100;
			WRITE_ONCE(p->tconts[0].valid, 1);
			smp_wmb();

			if (p->netdev)
				netif_carrier_on(p->netdev);
			if (p->line_state != 2) {
				p->line_state = 2;
				xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_UP,
						   0, llid);
			}
			dev_info(p->dev,
				 "EPON/10G-EPON MPCP REGISTERED: llid=0x%04x (%u) onu_mac=%pM sync_time=0x%x\n",
				 llid, llid,
				 p->netdev ? p->netdev->dev_addr : p->auth.onu_mac,
				 p->epon_sync_time);
		}
	}

	if ((status & XPON_EPON_INT_MPCP_TIMEOUT) ||
	    ((status2 & XPON_EPON_INT2_RX_RGST_EXC) &&
	     (exc_sts & (XPON_EPON_EXC_DEREGISTER | XPON_EPON_EXC_REG_NACK)))) {
		u32 reason = (status & XPON_EPON_INT_MPCP_TIMEOUT) ?
			     XPON_EPON_INT_MPCP_TIMEOUT :
			     (exc_sts & (XPON_EPON_EXC_DEREGISTER |
					 XPON_EPON_EXC_REG_NACK));

		if (status & XPON_EPON_INT_MPCP_TIMEOUT) {
			p->epon_mpcp_tmo_cnt++;
			if (atomic_read(&p->epon_reg_state) ==
			    XPON_EPON_LLID_STATE_REGED)
				writel(XPON_EPON_DSCVRY_CMD_DEREG |
				       XPON_EPON_DSCVRY_REQ_FLAG,
				       p->epon + XPON_EPON_LLID_DSCVRY_CTRL);
		}
		if ((status2 & XPON_EPON_INT2_RX_RGST_EXC) &&
		    (exc_sts & XPON_EPON_EXC_REG_NACK)) {
			p->epon_nack_cnt++;
			p->epon_nack_until = jiffies + 60 * HZ;
			atomic_set(&p->epon_nack_active, 1);
		}
		xpon_epon_drop_link_unlocked(p, reason);
	}

	if (err1 || err2) {
		u32 rxfifo_depth = readl(p->epon + XPON_EPON_RXFIFO_DEPTH_STAT);

		p->epon_mac_errs++;
		p->epon_int_err_latched |= err1;
		p->epon_int2_err_latched |= err2;
		p->epon_exc_latched |= exc_sts;
		p->epon_last_int2_err = err2;
		if ((err1 & (XPON_EPON_INT_GNT_BUF_OVRN | XPON_EPON_INT_TXFIFO_UDRN)) ||
		    (err2 & XPON_EPON_INT2_WEDGE_MASK)) {
			p->epon_fifo_overruns++;
			p->epon_err_seen = true;
			p->epon_healthy_since = 0;
		}
		dev_warn_ratelimited(p->dev,
			"EPON/10G-EPON MAC error: int=0x%08x int2=0x%08x exc=0x%08x rxfifo=0x%08x mac_errs=%llu fifo_ovrn=%llu\n",
			status, status2, exc_sts, rxfifo_depth,
			p->epon_mac_errs, p->epon_fifo_overruns);
	}
}

static void xpon_xg_tx_resync_unlocked(struct airoha_xpon_dev *p)
{
	void __iomem *stop_reg = p->xgpon + XPON_XG_MBI_MPI_STOP_V2;
	unsigned long now = jiffies;
	u32 prof_vld, val;

	if (p->xg_last_tx_resync &&
	    time_before(now, p->xg_last_tx_resync +
			     XPON_XG_TX_RESYNC_COOLDOWN_JIFFIES))
		return;

	prof_vld = readl(p->xgpon + XPON_XG_US_PROF_VLD);
	writel(prof_vld & ~XPON_XG_US_PROF_VLD_MASK,
	       p->xgpon + XPON_XG_US_PROF_VLD);

	val = readl(stop_reg);
	writel(val | XPON_MBI_TX_STOP, stop_reg);
	readl_poll_timeout(stop_reg, val, val & XPON_XG_MBI_TX_STOP_DONE,
			   10, 2000);

	val = readl(stop_reg);
	writel(val | XPON_MPI_TX_STOP, stop_reg);
	readl_poll_timeout(stop_reg, val, val & XPON_MPI_TX_STOP_DONE,
			   10, 2000);

	writel(p->xg_eqd, p->xgpon + XPON_XG_EQD);
	val = readl(p->xgpon + XPON_XG_DBG_RESYNC);
	writel(val | XPON_XG_DBG_RESYNC_EN | XPON_XG_DBG_RESYNC_START,
	       p->xgpon + XPON_XG_DBG_RESYNC);
	readl_poll_timeout(p->xgpon + XPON_XG_DBG_RESYNC, val,
			   val & XPON_XG_DBG_TX_SYNC_RDY, 10, 2000);

	val = readl(stop_reg);
	writel(val & ~XPON_MPI_TX_STOP, stop_reg);
	readl_poll_timeout(p->xgpon + XPON_XG_DBG_RESYNC, val,
			   val & XPON_XG_DBG_TX_SYNC_RDY, 5, 200);

	val = readl(stop_reg);
	writel(val & ~XPON_MBI_TX_STOP, stop_reg);
	writel(prof_vld, p->xgpon + XPON_XG_US_PROF_VLD);
	wmb();

	p->xg_tx_resyncs++;
	p->xg_last_tx_resync = now;
	dev_warn_ratelimited(p->dev,
		"XG(S)-PON TX late-start detected; executed non-disruptive TX resync (count=%u)\n",
		p->xg_tx_resyncs);
}

/*
 * Fast hard-IRQ top half: answers EPON / 10G-EPON MPCP Discovery Gates inside
 * the tight OLT discovery grant window without sleeping, while forwarding all
 * state transitions, errors, and GPON / XG(S)-PON interrupts to the thread.
 */
static irqreturn_t xpon_irq_hard_fn(int irq, void *data)
{
	struct airoha_xpon_dev *p = data;
	u32 mode = READ_ONCE(p->mode);
	u32 st, st2, exc = 0;
	bool wake_thread;

	if (!xpon_mode_is_epon(mode))
		return IRQ_WAKE_THREAD;

	st2 = readl(p->epon + XPON_EPON_INT_STS2);
	st = readl(p->epon + XPON_EPON_INT_STATUS);
	if (!st && !st2)
		return IRQ_NONE;

	if ((st & XPON_EPON_INT_ERR_MASK) || (st2 & XPON_EPON_INT2_ERR_MASK)) {
		exc = readl(p->epon + XPON_EPON_EXC_STS);
		if (exc)
			writel(exc, p->epon + XPON_EPON_EXC_STS);
	}
	if (st2)
		writel(st2, p->epon + XPON_EPON_INT_STS2);
	if (st)
		writel(st, p->epon + XPON_EPON_INT_STATUS);

	if (st & XPON_EPON_INT_DISCOVERY_GATE) {
		atomic64_inc(&p->epon_disc_gates);

		if (atomic_read(&p->tx_disable_state) == 0 &&
		    atomic_read(&p->frontend_parked) == 0 &&
		    atomic_read(&p->epon_reg_state) != XPON_EPON_LLID_STATE_REGED &&
		    !(st & XPON_EPON_INT_REG_REQ_DONE) &&
		    atomic_read(&p->epon_nack_active) == 0) {
			/* Answer 3 Discovery Gates, skip every 4th to reduce collision. */
			if ((++p->epon_disc_retry & 3U) != 0U) {
				u16 raw_sync = readl(p->epon + XPON_EPON_SYNC_TIME) & 0xffffU;
				u16 eff = raw_sync ?
					  min_t(u16, raw_sync, XPON_EPON_SYNC_TIME_MAX) :
					  (p->epon_sync_time ? p->epon_sync_time :
					   XPON_EPON_SYNC_TIME_DEFAULT);
				u32 dscv;

				if (eff != raw_sync)
					writel(eff, p->epon + XPON_EPON_SYNC_TIME);
				p->epon_sync_time = eff;
				writel(0x002ffff1U + ((u32)eff << 16),
				       p->epon + XPON_EPON_TRX_ADJ_TIME1);

				dscv = readl(p->epon + XPON_EPON_LLID0_DSCVRY_STS);
				if (((dscv & XPON_EPON_LLID_STS_STATE_MASK) >>
				     XPON_EPON_LLID_STS_STATE_SHIFT) !=
				    XPON_EPON_LLID_STATE_REGING) {
					dscv = (dscv & ~XPON_EPON_LLID_STS_STATE_MASK) |
					       (XPON_EPON_LLID_STATE_REGING <<
						XPON_EPON_LLID_STS_STATE_SHIFT);
					writel(dscv, p->epon + XPON_EPON_LLID0_DSCVRY_STS);
				}
				atomic_set(&p->epon_reg_state, XPON_EPON_LLID_STATE_REGING);
				writel(XPON_EPON_DSCVRY_CMD_REG_REQ,
				       p->epon + XPON_EPON_LLID_DSCVRY_CTRL);
				atomic64_inc(&p->epon_reg_reqs);
				atomic_inc(&p->epon_unanswered_reqs);
			}
		}
	}

	wake_thread = !!(st & ~XPON_EPON_INT_DISCOVERY_GATE) ||
		      !!st2 || !!exc ||
		      ((st & XPON_EPON_INT_DISCOVERY_GATE) &&
		       READ_ONCE(p->line_state) == 0);
	if (wake_thread) {
		atomic_or((int)st, &p->epon_irq_pending);
		atomic_or((int)st2, &p->epon_irq2_pending);
		atomic_or((int)exc, &p->epon_exc_pending);
		return IRQ_WAKE_THREAD;
	}
	return IRQ_HANDLED;
}

static irqreturn_t xpon_irq_thread_fn(int irq, void *data)
{
	struct airoha_xpon_dev *p = data;
	bool handled = false;
	u32 st;

	mutex_lock(&p->lock);
	switch (p->mode) {
	case AIROHA_PON_GPON:
		st = readl(p->gpon + XPON_GPON_INT_STATUS);
		if (st) {
			handled = true;
			writel(st, p->gpon + XPON_GPON_INT_STATUS);
			if (st & XPON_INT_PLOAMD_RECV)
				xpon_handle_gpon_ploam(p);
		}
		break;
	case AIROHA_PON_XGPON:
	case AIROHA_PON_XGSPON: {
		u32 en = readl(p->xgpon + XPON_XG_INT_ENABLE);
		u32 ev;

		st = readl(p->xgpon + XPON_XG_INT_STATUS);
		ev = st & en;
		if (ev) {
			u32 err_mask = READ_ONCE(xgpon_mbi_err_mask);
			u32 fifo_sts = 0, tx_err = 0, rx_err = 0;
			bool mbi_overrun = false;

			handled = true;
			if (ev & XPON_XG_INT_SN_REQ)
				p->xg_sn_req_cnt++;
			if (ev & XPON_XG_INT_SN_SENT)
				p->xg_sn_sent_cnt++;
			if (ev & XPON_XG_INT_RNG_REQ)
				p->xg_rng_req_cnt++;
			if (ev & XPON_XG_INT_REG_SENT)
				p->xg_reg_sent_cnt++;

			if (ev & (XPON_XG_INT_BWM_ERR | XPON_XG_INT_FIFO_ERR |
				  XPON_XG_INT_TX_ERR | XPON_XG_INT_RX_ERR)) {
				fifo_sts = readl(p->xgpon + XPON_XG_FIFO_ERR_STS);
				tx_err = readl(p->xgpon + XPON_XG_TX_ERR_STS);
				rx_err = readl(p->xgpon + XPON_XG_RX_ERR_STS);
				/* Clear sub-status W1C bits before clearing top INT_STATUS. */
				if (fifo_sts)
					writel(fifo_sts, p->xgpon + XPON_XG_FIFO_ERR_STS);
				if (tx_err)
					writel(tx_err, p->xgpon + XPON_XG_TX_ERR_STS);
				if (rx_err)
					writel(rx_err, p->xgpon + XPON_XG_RX_ERR_STS);
				writel(0xffffffffU, p->xgpon + XPON_XG_DBG_BWM_CHK_STS);
				p->xg_mac_err_count++;
				p->xg_fifo_err_latched |= fifo_sts;
				p->xg_last_fifo_err = fifo_sts;
				if (fifo_sts & XPON_XG_FIFO_ERR_RX_MBI_MASK)
					mbi_overrun = true;
			}
			/* Clear only enabled W1C bits; leave polled bits (7/20) untouched. */
			writel(ev, p->xgpon + XPON_XG_INT_STATUS);
			if (mbi_overrun &&
			    (readl(p->xgpon + XPON_XG_FIFO_ERR_STS) &
			     XPON_XG_FIFO_ERR_RX_MBI_MASK)) {
				/* Persistent level-asserted RX MBI overrun: mask FIFO_ERR
				 * until the recovery watchdog resets the pipeline. */
				writel(en & ~XPON_XG_INT_FIFO_ERR,
				       p->xgpon + XPON_XG_INT_ENABLE);
				if (!p->xg_fifo_err_masked) {
					p->xg_fifo_err_masked = true;
					p->xg_fifo_err_storms++;
					dev_warn_ratelimited(p->dev,
						"XG(S)-PON persistent MBI overrun IRQ storm; masking FIFO_ERR for watchdog recovery\n");
				}
			}
			if (!mbi_overrun && err_mask &&
			    (ev & (err_mask & ~XPON_XG_INT_FIFO_ERR)))
				mbi_overrun = true;
			if (mbi_overrun) {
				p->xg_mbi_overruns++;
				p->xg_mbi_overrun_seen = true;
				p->xg_mbi_healthy_since = 0;
			}
			if (ev & (XPON_XG_INT_BWM_ERR | XPON_XG_INT_FIFO_ERR |
				  XPON_XG_INT_TX_ERR | XPON_XG_INT_RX_ERR)) {
				dev_warn_ratelimited(p->dev,
					"XG(S)-PON MAC error: int=0x%08x fifo=0x%08x tx=0x%08x rx=0x%08x mbi_overruns=%llu\n",
					ev, fifo_sts, tx_err, rx_err,
					p->xg_mbi_overruns);
			}
			if (READ_ONCE(xgpon_tx_late_resync) &&
			    p->ploam_state == AIROHA_PLOAM_O5_OPERATION &&
			    (tx_err & XPON_XG_TX_ERR_LATE_START))
				xpon_xg_tx_resync_unlocked(p);
			if (ev & XPON_INT_PLOAMD_RECV)
				xpon_xg_handle_ploamd_unlocked(p);
		}
		break;
	}
	case AIROHA_PON_EPON_1G:
	case AIROHA_PON_10GEPON_ASY:
	case AIROHA_PON_10GEPON_SYM: {
		u32 st2 = (u32)atomic_xchg(&p->epon_irq2_pending, 0);
		u32 exc = (u32)atomic_xchg(&p->epon_exc_pending, 0);

		st = (u32)atomic_xchg(&p->epon_irq_pending, 0);
		if (st || st2 || exc) {
			handled = true;
			xpon_handle_epon(p, st, st2, exc);
		}
		break;
	}
	default:
		break;
	}
	if (handled)
		xpon_update_leds_locked(p);
	mutex_unlock(&p->lock);
	return handled ? IRQ_HANDLED : IRQ_NONE;
}

/* -------------------------------------------------------------------------
 * Mode switching
 * ------------------------------------------------------------------------- */
int xpon_set_mode(struct airoha_xpon_dev *p, u32 mode)
{
	const struct airoha_pon_phy_ops *phy_ops;
	bool phy_pinned = false;
	u32 v, old_mode, old_wan_conf;
	bool wan_changed;
	int ch, ret = 0;

	if (mode > AIROHA_PON_10GEPON_SYM)
		return -EINVAL;

	phy_ops = xpon_phy_get_ops_pinned(p->dev, &phy_pinned);
	if (!phy_ops)
		return -ENODEV;

	mutex_lock(&p->lock);
	old_mode = p->mode;
	if (mode == old_mode && mode != AIROHA_PON_OFF) {
		mutex_unlock(&p->lock);
		xpon_phy_put_ops_pinned();
		return 0;
	}
	if (mode != AIROHA_PON_OFF &&
	    !(xpon_supported_modes_mask_locked(p) & BIT(mode))) {
		dev_warn(p->dev,
			 "line mode %u not supported by optical frontend\n",
			 mode);
		ret = -EOPNOTSUPP;
		goto out_unlock;
	}

	/* Close the optical gate before the MAC/PHY mode changes. */
	if (old_mode != AIROHA_PON_OFF)
		xpon_frontend_unprepare(p);

	/* Step 1-7 for every active T-CONT before touching mode registers. */
	for (ch = 0; ch < 32; ch++) {
		if (!READ_ONCE(p->tconts[ch].valid))
			continue;
		ret = xpon_tcont_retire_unlocked(p, (u8)ch, true);
		if (ret) {
			dev_err(p->dev,
				"T-CONT %d retirement failed during mode switch (%d)\n",
				ch, ret);
			goto out_unlock;
		}
	}

	/* Keep the old MAC TX stopped across the PHY reprogramming. */
	if (old_mode != AIROHA_PON_OFF) {
		ret = xpon_mac_tx_stop_unlocked(p);
		if (ret && ret != -ETIMEDOUT) {
			dev_err(p->dev, "MAC TX stop before mode switch failed (%d)\n",
				ret);
			goto out_unlock;
		}
		if (ret)
			dev_warn(p->dev,
				 "mode %u stop-done not acknowledged (%d); continuing mode switch\n",
				 old_mode, ret);
		xpon_irq_program(p, old_mode, false);
	}

	/* Prepare optical frontend (RX TIA/PGA + DCL, TX stays gated off) and
	 * propagate electrical link polarity to PON PHY before SerDes bringup. */
	if (mode != AIROHA_PON_OFF) {
		struct airoha_pon_frontend *f = xpon_frontend_get(p);
		enum airoha_pon_frontend_mode fm;

		ret = xpon_frontend_prepare(p, mode);
		if (ret && p->frontend) {
			dev_err(p->dev,
				"optical frontend prepare(%u) failed (%d); aborting mode switch\n",
				mode, ret);
			atomic_set(&p->frontend_parked, 1);
			if (old_mode != AIROHA_PON_OFF) {
				p->mode = old_mode;
				xpon_mac_tx_clear_stop_unlocked(p);
				xpon_irq_program(p, old_mode, true);
			}
			goto out_unlock;
		}
		if (ret) {
			if (!of_property_present(p->dev->of_node, "optical-front-end"))
				atomic_set(&p->frontend_parked, 0);
			dev_warn(p->dev,
				 "optical frontend prepare(%u) unavailable (%d)\n",
				 mode, ret);
		} else {
			atomic_set(&p->frontend_parked, 0);
			dev_info(p->dev, "optical frontend prepared for mode %u\n",
				 mode);
		}

		if (f && f->ops->get_link_config && phy_ops->set_link_config &&
		    !xpon_frontend_mode(mode, &fm)) {
			struct airoha_pon_frontend_link_config fe_cfg;

			if (!f->ops->get_link_config(f, fm, &fe_cfg)) {
				struct airoha_pon_phy_link_cfg phy_cfg = {
					.gepon_xpon_setting = fe_cfg.gepon_xpon_setting,
					.xgpon_sfp_valid_level = fe_cfg.xgpon_sfp_valid_level,
					.xepon_sfp_status = fe_cfg.xepon_sfp_status,
					.pma_xpon_setting0 = fe_cfg.pma_xpon_setting0,
					.pma_xpon_setting1 = fe_cfg.pma_xpon_setting1,
				};

				phy_ops->set_link_config(&phy_cfg);
			}
		}
	}

	/* SCU WAN mux selector (low byte of WAN_CONF, verified values in
	 * airoha_hw_extra.h:47-56).  Leaving the mux alone when powering off
	 * keeps the previous selection observable. */
	old_wan_conf = readl(p->scu + AIROHA_SCU_WAN_CONF_REG);
	wan_changed = false;
	if (mode != AIROHA_PON_OFF) {
		v = (old_wan_conf & ~AIROHA_SCU_WAN_SEL_MASK) |
		    xpon_mode_wan_sel[mode];
		writel(v, p->scu + AIROHA_SCU_WAN_CONF_REG);
		wan_changed = true;
	}

	ret = phy_ops->set_mode ? phy_ops->set_mode(mode) : -EOPNOTSUPP;
	if (ret) {
		dev_err(p->dev, "PON PHY set_mode(%u) failed (%d)\n", mode, ret);
		if (mode != AIROHA_PON_OFF)
			xpon_frontend_unprepare(p);
		if (wan_changed)
			writel(old_wan_conf, p->scu + AIROHA_SCU_WAN_CONF_REG);
		if (old_mode != AIROHA_PON_OFF) {
			if (phy_ops->set_mode)
				phy_ops->set_mode(old_mode);
			p->mode = old_mode;
			xpon_mac_tx_clear_stop_unlocked(p);
			xpon_irq_program(p, old_mode, true);
		} else {
			p->mode = AIROHA_PON_OFF;
		}
		p->line_state = 0;
		p->ploam_state = 0;
		goto out_unlock;
	}

	if (old_mode != AIROHA_PON_OFF)
		xpon_mac_tx_clear_stop_mode_unlocked(p, old_mode);
	WRITE_ONCE(p->mode, mode);
	p->line_state = 0;
	p->onu_id = 0;
	if (p->netdev)
		netif_carrier_off(p->netdev);
	p->ploam_state = (mode == AIROHA_PON_OFF || xpon_mode_is_epon(mode)) ?
			 AIROHA_PLOAM_OFF : AIROHA_PLOAM_O1_INITIAL;
	p->epon_reopen_strikes = 0;
	p->epon_reopen_armed = false;
	p->epon_force_reinit = false;
	p->epon_stall_since = 0;
	p->epon_window_start = 0;
	p->epon_window_base = p->epon_fifo_overruns;
	p->epon_err_seen = false;
	p->epon_wedge_since = 0;
	p->epon_healthy_since = 0;
	p->epon_wedge_consec_fails = 0;
	p->xg_mbi_window_start = 0;
	p->xg_mbi_window_base = p->xg_mbi_overruns;
	p->xg_mbi_overrun_seen = false;
	p->xg_mbi_stall_since = 0;
	p->xg_mbi_healthy_since = 0;
	p->xg_mbi_consec_fails = 0;
	cancel_delayed_work(&p->reopen_work);
	if (mode != AIROHA_PON_OFF) {
		/* Initialize the newly selected MAC engine, tables, then arm IRQs. */
		if (xpon_mode_is_epon(mode)) {
			xpon_epon_mac_init_unlocked(p, mode);
		} else if (xpon_mode_is_xg(mode)) {
			xpon_xg_mac_init_unlocked(p, mode);
		} else {
			xpon_mac_tx_clear_stop_unlocked(p);
			xpon_program_sn_unlocked(p);
		}
		ret = xpon_gem_tbl_init_unlocked(p);
		if (ret)
			dev_warn(p->dev,
				 "GEM table init in mode %u failed (%d)\n",
				 mode, ret);
		xpon_irq_program(p, mode, true);
		/* Program DT-configured T-CONTs into the new engine's tables. */
		for (ch = 0; ch < 32; ch++) {
			u16 alloc, gem;

			if (!READ_ONCE(p->tconts[ch].valid) &&
			    !READ_ONCE(p->tconts[ch].from_dt))
				continue;
			gem = READ_ONCE(p->tconts[ch].gem_or_llid);
			alloc = READ_ONCE(p->tconts[ch].alloc_id) ?: gem;
			ret = xpon_tcont_hw_write_unlocked(p, ch, alloc, gem,
							   true);
			if (ret)
				dev_warn(p->dev,
					 "T-CONT %d table write in mode %u deferred (%d)\n",
					 ch, mode, ret);
			else
				WRITE_ONCE(p->tconts[ch].valid, 1);
		}
		ret = 0;
		mod_delayed_work(system_wq, &p->recover_work, HZ);
	}
	xpon_update_leds_locked(p);
	xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN, mode, old_mode);

out_unlock:
	mutex_unlock(&p->lock);
	if (phy_pinned)
		xpon_phy_put_ops_pinned();
	return ret;
}

/* -------------------------------------------------------------------------
 * PLOAM key rotation (all traffic drained first)
 * ------------------------------------------------------------------------- */
int xpon_key_rotate(struct airoha_xpon_dev *p, u32 requested_slot,
		    u32 *new_slot)
{
	u32 active = 0, key[4], slot, val;
	void __iomem *base;
	int ret;

	mutex_lock(&p->lock);
	if (p->mode != AIROHA_PON_GPON && p->mode != AIROHA_PON_XGPON &&
	    p->mode != AIROHA_PON_XGSPON) {
		ret = -EOPNOTSUPP;
		goto out;
	}

	ret = xpon_drain_begin_unlocked(p, &active);
	if (ret) {
		dev_err(p->dev, "drain before key rotation failed (%d)\n", ret);
		goto out;
	}

	get_random_bytes(key, sizeof(key));

	if (p->mode == AIROHA_PON_GPON) {
		int i;

		for (i = 0; i < 4; i++)
			writel(key[i], p->gpon + XPON_GPON_AES_SHADOW_KEY0 +
				       i * 4);
		wmb();
		val = readl(p->gpon + XPON_GPON_AES_KEY_SWITCH);
		writel(val | BIT(0), p->gpon + XPON_GPON_AES_KEY_SWITCH);
		ret = readl_poll_timeout(p->gpon + XPON_GPON_AES_KEY_SWITCH,
					 val, val & BIT(31), 10, 5000);
		if (!ret) {
			p->active_key_slot ^= 1;
			slot = p->active_key_slot;
		}
	} else {
		int i;

		if (requested_slot < 2 && requested_slot != p->active_key_slot)
			slot = requested_slot;
		else
			slot = p->active_key_slot ^ 1;

		base = p->xgpon;
		for (i = 0; i < 4; i++) {
			writel(key[i], base + XPON_XG_AES_UC_IDX0_KEY0 +
				       slot * 0x10 + i * 4);
			writel(key[i], base + XPON_XG_AES_BC_IDX0_KEY0 +
				       slot * 0x10 + i * 4);
		}
		wmb();
		val = readl(base + XPON_XG_AES_KEY_VLD);
		val |= (slot ? XPON_XG_AES_UC_IDX1_VLD :
			       XPON_XG_AES_UC_IDX0_VLD) |
		       (slot ? XPON_XG_AES_BC_IDX1_VLD :
			       XPON_XG_AES_BC_IDX0_VLD);
		writel(val, base + XPON_XG_AES_KEY_VLD);
		writel(XPON_XG_AES_KEY_VALID | (slot ? XPON_XG_AES_KEY_IDX : 0),
		       base + XPON_XG_AES_KEY_CTRL);
		ret = readl_poll_timeout(base + XPON_XG_INT_STATUS, val,
					 val & XPON_INT_AES_KEY_SWITCH_DONE,
					 10, 5000);
		if (!ret) {
			writel(XPON_INT_AES_KEY_SWITCH_DONE,
			       base + XPON_XG_INT_STATUS);
			p->active_key_slot = slot;
		}
	}

	if (ret) {
		dev_err(p->dev, "PLOAM key switch failed (%d)\n", ret);
		xpon_drain_finish_unlocked(p, active);
		goto out;
	}
	ret = xpon_drain_finish_unlocked(p, active);
	if (!ret) {
		*new_slot = p->active_key_slot;
		xpon_netlink_event(p, AIROHA_XPON_EVENT_KEY_ROTATED,
				   p->active_key_slot, 0);
	}
out:
	mutex_unlock(&p->lock);
	return ret;
}

/* -------------------------------------------------------------------------
 * Netdevice
 * ------------------------------------------------------------------------- */
static const struct airoha_xpon_tcont *
xpon_find_tcont_locked_read(struct airoha_xpon_dev *p, u16 vid, bool oam,
			    u32 *ch_out)
{
	u32 mode = READ_ONCE(p->mode);
	u32 ch, start;

	if (oam) {
		ch = p->omci_channel;
		if (ch < 32 && READ_ONCE(p->tconts[ch].valid)) {
			*ch_out = ch;
			return &p->tconts[ch];
		}
		for (ch = 0; ch < 32; ch++) {
			if (READ_ONCE(p->tconts[ch].valid)) {
				*ch_out = ch;
				return &p->tconts[ch];
			}
		}
		return NULL;
	}
	/* On GPON/XG(S)-PON, T-CONT 0 is OMCC; prefer data slots 1..31 first. */
	start = xpon_mode_is_epon(mode) ? 0 : 1;
	for (ch = start; ch < 32; ch++) {
		if (READ_ONCE(p->tconts[ch].valid) &&
		    READ_ONCE(p->tconts[ch].outer_vid) == vid) {
			*ch_out = ch;
			return &p->tconts[ch];
		}
	}
	for (ch = start; ch < 32; ch++) {
		if (READ_ONCE(p->tconts[ch].valid)) {
			*ch_out = ch;
			return &p->tconts[ch];
		}
	}
	if (start > 0 && READ_ONCE(p->tconts[0].valid)) {
		*ch_out = 0;
		return &p->tconts[0];
	}
	return NULL;
}

static __be16 xpon_skb_ethertype(struct sk_buff *skb)
{
	__be16 buf;
	__be16 *proto;

	if (skb->len >= ETH_HLEN) {
		proto = skb_header_pointer(skb, ETH_ALEN * 2, sizeof(buf), &buf);
		if (proto)
			return *proto;
	}
	return skb->protocol;
}

static u16 xpon_skb_vid(struct sk_buff *skb)
{
	__be16 buf;
	__be16 *tci;

	if (skb_vlan_tag_present(skb))
		return skb_vlan_tag_get(skb) & 0xfff;
	if (skb->protocol == htons(ETH_P_8021Q) && skb->len >= ETH_HLEN + 4) {
		tci = skb_header_pointer(skb, ETH_HLEN, sizeof(buf), &buf);
		if (tci)
			return ntohs(*tci) & 0xfff;
	}
	return 0;
}

static netdev_tx_t xpon_netdev_start_xmit(struct sk_buff *skb,
					  struct net_device *ndev)
{
	struct airoha_xpon_netdev_priv *priv = netdev_priv(ndev);
	struct airoha_xpon_dev *p = priv->xpon;
	const struct airoha_xpon_tcont *t;
	u32 ch = 0, vid, mode;
	unsigned int len = skb->len;
	__be16 etype;
	u16 gem;
	u8 qid;
	bool is_epon, is_omci, oam, nodrop;
	int ret;

	if (!p || !p->bus || !p->bus->qdma1_tx_xpon)
		goto drop;

	mode = READ_ONCE(p->mode);
	is_epon = xpon_mode_is_epon(mode);

	etype = xpon_skb_ethertype(skb);
	is_omci = (etype == htons(XPON_OMCI_ETHERTYPE));
	oam = is_omci || (is_epon &&
			  etype == htons(XPON_EPON_OAM_ETHERTYPE));
	nodrop = oam || (etype == htons(XPON_PPPOE_DISC_ETHERTYPE));
	vid = xpon_skb_vid(skb);
	t = xpon_find_tcont_locked_read(p, vid, oam, &ch);
	if (!t)
		goto drop;

	/*
	 * EPON selects LLID by QDMA channel index (SP_TAG must stay 0) and
	 * requires Ethernet frames (including short PPPoE PADI) padded to 60B.
	 * GPON / XG(S)-PON carries raw OMCI PDUs (Ethernet 0x88e5 stripped)
	 * on OMCC T-CONT 0 and pads short Ethernet data frames to ETH_ZLEN.
	 */
	if (is_epon) {
		if (skb->len < ETH_ZLEN) {
			if (skb_put_padto(skb, ETH_ZLEN)) {
				ndev->stats.tx_dropped++;
				return NETDEV_TX_OK;
			}
			len = skb->len;
		}
		gem = 0;
		qid = READ_ONCE(t->default_qid) & 0x7;
	} else if (is_omci) {
		u32 target_len;
		u8 dev_id;

		if (skb->len < ETH_HLEN + 14U)
			goto drop;
		skb_pull(skb, ETH_HLEN);
		if (!pskb_may_pull(skb, 10U))
			goto drop;
		dev_id = skb->data[3];
		if (dev_id == 0x0aU) {
			/* XG(S)-PON HW_US_OMCI_MIC appends the 4-byte MIC. */
			target_len = xpon_mode_is_xg(mode) ? 44U : 48U;
		} else if (dev_id == 0x0bU) {
			u32 content_len = get_unaligned_be16(skb->data + 8);

			target_len = 10U + content_len +
				     (xpon_mode_is_xg(mode) ? 0U : 4U);
			if (target_len > 1980U)
				goto drop;
		} else {
			goto drop;
		}
		if (skb->len < target_len)
			goto drop;
		if (skb->len > target_len && pskb_trim(skb, target_len))
			goto drop;

		len = skb->len;
		ch = 0;
		gem = READ_ONCE(p->omci_gem_set) ? READ_ONCE(p->omci_gem) :
						   READ_ONCE(p->onu_id);
		qid = READ_ONCE(t->default_qid) & 0x7;
		if (xpon_mode_is_xg(mode) &&
		    (readl(p->xgpon + XPON_XG_CUR_KIDX) & XPON_XG_CUR_OIK_IDX))
			qid |= BIT(7);
	} else {
		if (skb->len < ETH_ZLEN) {
			if (skb_put_padto(skb, ETH_ZLEN)) {
				ndev->stats.tx_dropped++;
				return NETDEV_TX_OK;
			}
			len = skb->len;
		}
		gem = READ_ONCE(t->gem_or_llid);
		qid = READ_ONCE(t->default_qid) & 0x7;
	}
	/*
	 * The host bus hook qdma1_tx_xpon() CONSUMES the skb on every path
	 * (frees it on error, keeps it in the TX ring on success).  From this
	 * call onward the skb must never be touched or freed again.
	 */
	ret = p->bus->qdma1_tx_xpon(skb, gem, (u8)ch, qid, oam, nodrop);
	if (ret) {
		ndev->stats.tx_dropped++;
		return NETDEV_TX_OK;
	}
	ndev->stats.tx_packets++;
	ndev->stats.tx_bytes += len;
	return NETDEV_TX_OK;

drop:
	/* Preliminary drops before the hook: this module still owns the skb. */
	dev_kfree_skb_any(skb);
	ndev->stats.tx_dropped++;
	return NETDEV_TX_OK;
}

static int xpon_netdev_open(struct net_device *ndev)
{
	struct airoha_xpon_netdev_priv *priv = netdev_priv(ndev);
	struct airoha_xpon_dev *p = priv ? priv->xpon : NULL;

	if (p && !atomic_read(&p->reopen_holding)) {
		WRITE_ONCE(p->epon_admin_up, true);
		mutex_lock(&p->lock);
		p->epon_reopen_strikes = 0;
		p->epon_reopen_armed = false;
		p->epon_stall_since = 0;
		mutex_unlock(&p->lock);
	}
	netif_start_queue(ndev);
	return 0;
}

static int xpon_netdev_stop(struct net_device *ndev)
{
	struct airoha_xpon_netdev_priv *priv = netdev_priv(ndev);
	struct airoha_xpon_dev *p = priv ? priv->xpon : NULL;

	netif_stop_queue(ndev);
	if (p && !atomic_read(&p->reopen_holding)) {
		WRITE_ONCE(p->epon_admin_up, false);
		cancel_delayed_work(&p->reopen_work);
		mutex_lock(&p->lock);
		p->epon_reopen_armed = false;
		p->epon_reopen_strikes = 0;
		p->epon_stall_since = 0;
		mutex_unlock(&p->lock);
	}
	return 0;
}

static void xpon_netdev_tx_timeout(struct net_device *ndev,
				   unsigned int txqueue)
{
	struct airoha_xpon_netdev_priv *priv = netdev_priv(ndev);
	struct airoha_xpon_dev *p = priv ? priv->xpon : NULL;
	struct netdev_queue *txq = netdev_get_tx_queue(ndev, txqueue);

	if (p)
		atomic64_inc(&p->tx_timeouts);
	ndev->stats.tx_errors++;
	if (txq) {
		netdev_tx_reset_queue(txq);
		netif_tx_wake_queue(txq);
	} else {
		netif_wake_queue(ndev);
	}
	if (net_ratelimit())
		netdev_warn(ndev, "TX timeout on queue %u; queue reset and woken\n",
			    txqueue);
}

static void xpon_netdev_get_stats64(struct net_device *ndev,
				    struct rtnl_link_stats64 *stats)
{
	struct airoha_xpon_netdev_priv *priv = netdev_priv(ndev);
	struct airoha_xpon_dev *p = priv ? priv->xpon : NULL;

	xpon_collect_stats64(p, ndev, stats);
}

static int xpon_netdev_set_mac_address(struct net_device *ndev, void *addr)
{
	struct airoha_xpon_netdev_priv *priv = netdev_priv(ndev);
	struct airoha_xpon_dev *p = priv ? priv->xpon : NULL;
	int ret;

	ret = eth_mac_addr(ndev, addr);
	if (ret)
		return ret;

	if (p && p->bus && p->bus->set_xpon_mac_addr)
		p->bus->set_xpon_mac_addr(ndev->dev_addr);

	if (p) {
		mutex_lock(&p->lock);
		memcpy(p->auth.onu_mac, ndev->dev_addr, ETH_ALEN);
		p->auth.onu_mac_override = p->factory_mac_valid ?
			!ether_addr_equal(ndev->dev_addr, p->factory_mac) : true;
		p->auth.valid = xpon_auth_has_data_locked(p);
		if (xpon_mode_is_epon(p->mode))
			xpon_epon_program_mac_unlocked(p, ndev->dev_addr);
		mutex_unlock(&p->lock);
	}

	return 0;
}

static int xpon_netdev_setup_tc(struct net_device *ndev,
				enum tc_setup_type type, void *type_data)
{
	struct airoha_xpon_netdev_priv *priv = netdev_priv(ndev);
	struct airoha_xpon_dev *p = priv ? priv->xpon : NULL;

	if (!p || !p->bus || !p->bus->ppe_setup_tc)
		return -EOPNOTSUPP;

	return p->bus->ppe_setup_tc(ndev, (int)type, type_data);
}

static const struct net_device_ops xpon_netdev_ops = {
	.ndo_open = xpon_netdev_open,
	.ndo_stop = xpon_netdev_stop,
	.ndo_start_xmit = xpon_netdev_start_xmit,
	.ndo_tx_timeout = xpon_netdev_tx_timeout,
	.ndo_get_stats64 = xpon_netdev_get_stats64,
	.ndo_set_mac_address = xpon_netdev_set_mac_address,
	.ndo_setup_tc = xpon_netdev_setup_tc,
};

static void xpon_netdev_setup(struct net_device *ndev)
{
	ether_setup(ndev);
	ndev->netdev_ops = &xpon_netdev_ops;
	ndev->priv_flags |= IFF_NO_QUEUE | IFF_LIVE_ADDR_CHANGE;
	/* Keep NETIF_F_GRO togglable via ethtool -K pon0 gro on, but leave it
	 * disabled by default to avoid PPPoE IPv6 flowtable stalls. */
	ndev->hw_features |= NETIF_F_HW_TC | NETIF_F_GRO;
	ndev->features |= NETIF_F_HW_TC;
	ndev->features &= ~NETIF_F_GRO;
	ndev->watchdog_timeo = 5 * HZ;
	ndev->needs_free_netdev = true;
	ndev->min_mtu = ETH_MIN_MTU;
	ndev->max_mtu = 2048;
}

static void xpon_rx_cb(struct sk_buff *skb, u32 meta0, u32 meta1, void *ctx)
{
	struct airoha_xpon_dev *p = ctx;
	u32 mode;

	if (!p || !p->netdev)
		return;
	WRITE_ONCE(p->netdev->stats.rx_packets,
		   READ_ONCE(p->netdev->stats.rx_packets) + 1);
	WRITE_ONCE(p->netdev->stats.rx_bytes,
		   READ_ONCE(p->netdev->stats.rx_bytes) + skb->len);

	/*
	 * In GPON / XG(S)-PON modes, AN7581 QDMA1 delivers raw OMCI PDUs
	 * without an Ethernet header; airoha_eth ran eth_type_trans() on the
	 * first 14 bytes before notifying us. Wrap raw OMCI PDUs in a synthetic
	 * 0x88e5 Ethernet header so airoha-omcid's AF_PACKET socket receives
	 * them intact. EPON / 10G-EPON frames are never modified.
	 */
	mode = READ_ONCE(p->mode);
	if (mode != AIROHA_PON_OFF && !xpon_mode_is_epon(mode) &&
	    skb_mac_header_was_set(skb) &&
	    (skb->data - skb_mac_header(skb)) == ETH_HLEN) {
		bool is_oam = !!(meta0 & BIT(8));
		u16 rx_gem = (u16)((meta0 >> 14) & 0xffffU);
		u16 omcc = READ_ONCE(p->omci_gem_set) ?
			   READ_ONCE(p->omci_gem) : READ_ONCE(p->onu_id);

		if (is_oam ||
		    (omcc && omcc != XPON_XG_BROADCAST_ONU_ID &&
		     rx_gem == omcc)) {
			const u8 *raw = skb_mac_header(skb);

			if ((skb_headlen(skb) + ETH_HLEN) >= 14U &&
			    (raw[3] == 0x0aU || raw[3] == 0x0bU) &&
			    !(raw[12] == 0x88U && raw[13] == 0xe5U) &&
			    skb_headroom(skb) >= (2U * ETH_HLEN)) {
				struct ethhdr *eth;

				skb_push(skb, ETH_HLEN);
				eth = skb_push(skb, ETH_HLEN);
				ether_addr_copy(eth->h_dest,
						p->netdev->dev_addr);
				eth_zero_addr(eth->h_source);
				eth->h_proto = htons(XPON_OMCI_ETHERTYPE);
				skb->protocol = eth_type_trans(skb, p->netdev);
				skb->ip_summed = CHECKSUM_UNNECESSARY;
			}
		}
	}
	(void)meta1;
}

/* -------------------------------------------------------------------------
 * DT parsing and probe / remove
 * ------------------------------------------------------------------------- */
static void xpon_parse_dt_serial(struct airoha_xpon_dev *p)
{
	struct nvmem_cell *cell;
	size_t len = 0;
	u8 *buf;

	cell = nvmem_cell_get(p->dev, "pon-serial");
	if (IS_ERR(cell))
		return;
	buf = nvmem_cell_read(cell, &len);
	nvmem_cell_put(cell);
	if (IS_ERR(buf))
		return;

	mutex_lock(&p->lock);
	if (len == 12 && !hex2bin(&p->auth.serial[4], (const char *)buf + 4, 4)) {
		memcpy(p->auth.serial, buf, 4);
		memcpy(p->auth.vendor, buf, 4);
		p->auth.vendor[4] = '\0';
		p->auth.valid = true;
	} else if (len == AIROHA_NL_SERIAL_NUMBER_LEN) {
		memcpy(p->auth.serial, buf, AIROHA_NL_SERIAL_NUMBER_LEN);
		memcpy(p->auth.vendor, buf, 4);
		p->auth.vendor[4] = '\0';
		p->auth.valid = true;
	}
	mutex_unlock(&p->lock);
	kfree(buf);
}

static void xpon_parse_dt_tconts(struct airoha_xpon_dev *p)
{
	struct device_node *np = p->dev->of_node;
	const char *prop = "airoha,tcont-table";
	u32 v;
	int count, rec;

	p->omci_channel = 0xff;
	p->omci_gem_set = false;
	if (!of_property_read_u32(np, "airoha,omci-channel", &v)) {
		if (v < 32)
			p->omci_channel = (u8)v;
	}
	if (!of_property_read_u32(np, "airoha,omci-gem", &v)) {
		p->omci_gem = v & 0xffff;
		p->omci_gem_set = true;
	}

	count = of_property_count_elems_of_size(np, prop, sizeof(u32));
	if (count <= 0 || count % 4)
		return;
	for (rec = 0; rec < count / 4; rec++) {
		u32 ch, gem, vid, flags;

		if (of_property_read_u32_index(np, prop, rec * 4 + 0, &ch) ||
		    of_property_read_u32_index(np, prop, rec * 4 + 1, &gem) ||
		    of_property_read_u32_index(np, prop, rec * 4 + 2, &vid) ||
		    of_property_read_u32_index(np, prop, rec * 4 + 3, &flags))
			continue;
		if (ch >= 32 || gem > 0xffff || vid > 0xfff || !(flags & 1))
			continue;
		memset(&p->tconts[ch], 0, sizeof(p->tconts[ch]));
		p->tconts[ch].from_dt = true;
		p->tconts[ch].alloc_id = (u16)gem;
		p->tconts[ch].gem_or_llid = (u16)gem;
		p->tconts[ch].outer_vid = (u16)vid;
		p->tconts[ch].default_qid = (flags >> 8) & 0x7;
		p->tconts[ch].pbit_override = (flags & 0x80) ?
					      ((flags >> 4) & 0x7) : 0xff;
		p->tconts[ch].ani_tpid = 0x8100;
		WRITE_ONCE(p->tconts[ch].valid, 1);
	}
	smp_wmb();
}

static bool xpon_epon_recovery_allowed_locked(const struct airoha_xpon_dev *p)
{
	if (!READ_ONCE(epon_recovery))
		return false;
	if (p->mode == AIROHA_PON_OFF || !xpon_mode_is_epon(p->mode))
		return false;
	if (atomic_read(&p->tx_disable_state) != 0)
		return false;
	if (atomic_read(&p->frontend_parked) != 0)
		return false;
	if (!READ_ONCE(p->epon_admin_up) || !p->netdev)
		return false;
	if (p->los_active)
		return false;
	return p->line_state != 2;
}

static void xpon_epon_cycle_frontend(struct airoha_xpon_dev *p, u32 mode)
{
	struct airoha_pon_frontend *f = xpon_frontend_get(p);
	enum airoha_pon_frontend_mode fm;
	int ret;

	if (!f || mode == AIROHA_PON_OFF || !xpon_mode_is_epon(mode))
		return;
	if (atomic_read(&p->tx_disable_state) != 0 ||
	    atomic_read(&p->frontend_parked) != 0)
		return;

	if (f->ops->set_tx_enable)
		f->ops->set_tx_enable(f, false);
	msleep(200);

	if (f->ops->reset) {
		ret = xpon_frontend_mode(mode, &fm);
		if (ret) {
			atomic_set(&p->frontend_parked, 1);
			return;
		}
		ret = f->ops->reset(f);
		if (ret) {
			dev_warn(p->dev,
				 "EPON recovery frontend reset failed (%d); keeping TX parked\n",
				 ret);
			atomic_set(&p->frontend_parked, 1);
			return;
		}
		if (f->ops->prepare) {
			ret = f->ops->prepare(f, fm);
			if (ret) {
				dev_warn(p->dev,
					 "EPON recovery frontend prepare(%u) failed (%d); keeping TX parked\n",
					 mode, ret);
				atomic_set(&p->frontend_parked, 1);
				return;
			}
		}
	}

	/* Re-verify laser safety before re-enabling the burst gate. */
	if (READ_ONCE(p->mode) != mode ||
	    atomic_read(&p->tx_disable_state) != 0 ||
	    atomic_read(&p->frontend_parked) != 0 ||
	    !READ_ONCE(p->epon_admin_up))
		return;

	if (f->ops->set_tx_enable) {
		ret = f->ops->set_tx_enable(f, true);
		if (ret) {
			dev_warn(p->dev,
				 "EPON recovery frontend TX re-enable failed (%d)\n",
				 ret);
			return;
		}
	}
	mutex_lock(&p->lock);
	p->epon_fe_reset_count++;
	mutex_unlock(&p->lock);
}

static int xpon_epon_pipe_flush_unlocked(struct airoha_xpon_dev *p);

static void xpon_reopen_work(struct work_struct *work)
{
	struct airoha_xpon_dev *p = container_of(to_delayed_work(work),
						 struct airoha_xpon_dev,
						 reopen_work);
	struct net_device *ndev;
	u32 mode, strikes;
	bool proceed, force_reinit, burst_wedge;

	/* Never hold p->lock across rtnl_lock()/dev_close()/dev_open()/msleep()
	 * to avoid ABBA deadlock with threaded IRQ / synchronize_irq(). */
	mutex_lock(&p->reopen_lock);

	mutex_lock(&p->lock);
	p->epon_reopen_armed = false;
	force_reinit = p->epon_force_reinit;
	p->epon_force_reinit = false;
	burst_wedge = p->epon_burst_wedge;
	p->epon_burst_wedge = false;
	atomic_set(&p->epon_unanswered_reqs, 0);
	proceed = xpon_epon_recovery_allowed_locked(p);
	ndev = p->netdev;
	mode = p->mode;
	if (proceed) {
		p->epon_reopen_strikes++;
		p->epon_reopen_count++;
		if (burst_wedge)
			p->epon_burst_wedge_recoveries++;
		strikes = p->epon_reopen_strikes;
	} else {
		strikes = 0;
	}
	mutex_unlock(&p->lock);

	if (!proceed || !ndev) {
		mutex_unlock(&p->reopen_lock);
		return;
	}

	dev_warn(p->dev,
		 "EPON/10G-EPON recovery reopen strike %u (mode=%u netdev=%s force_reinit=%d burst_wedge=%d)\n",
		 strikes, mode, ndev->name, force_reinit ? 1 : 0,
		 burst_wedge ? 1 : 0);

	atomic_set(&p->reopen_holding, 1);

	rtnl_lock();
	if (ndev->flags & IFF_UP)
		dev_close(ndev);
	rtnl_unlock();

	msleep(1000);

	mutex_lock(&p->lock);
	proceed = xpon_epon_recovery_allowed_locked(p) && p->mode == mode;
	mutex_unlock(&p->lock);

	if (!proceed) {
		atomic_set(&p->reopen_holding, 0);
		mutex_unlock(&p->reopen_lock);
		return;
	}

	if (burst_wedge && strikes < 3U) {
		/* Staged cold-boot burst wedge recovery (strikes 1..2):
		 * stop RX/TX pipelines, re-prepare optical frontend, re-init EPON MAC,
		 * and re-arm TX burst gate without full frontend power reset yet. */
		mutex_lock(&p->lock);
		if (p->mode == mode && xpon_mode_is_epon(mode)) {
			xpon_epon_pipe_flush_unlocked(p);
			if (atomic_read(&p->tx_disable_state) == 0 &&
			    !xpon_frontend_prepare(p, mode)) {
				struct airoha_pon_frontend *f = xpon_frontend_get(p);

				atomic_set(&p->frontend_parked, 0);
				if (f && f->ops->set_tx_enable)
					f->ops->set_tx_enable(f, true);
			}
			xpon_epon_mac_init_unlocked(p, mode);
			xpon_irq_program(p, mode, true);
		}
		mutex_unlock(&p->lock);
	} else if (force_reinit || (strikes >= 3U && (strikes % 3U) == 0U)) {
		bool phy_pinned = false;
		const struct airoha_pon_phy_ops *phy_ops = NULL;

		if (force_reinit) {
			phy_ops = xpon_phy_get_ops_pinned(p->dev, &phy_pinned);
			if (phy_ops && phy_ops->set_mode) {
				mutex_lock(&p->lock);
				if (p->mode == mode) {
					bool gdm2_held = false;

					xpon_irq_program(p, mode, false);
					if (xpon_bus_has_gdm2_recovery(p)) {
						p->bus->gdm2_mbi_quiesce(true);
						gdm2_held = true;
					}
					phy_ops->set_mode(mode);
					if (xpon_mode_is_epon(mode))
						xpon_epon_mac_init_unlocked(p, mode);
					if (gdm2_held)
						p->bus->gdm2_mbi_resume();
					xpon_irq_program(p, mode, true);
				}
				mutex_unlock(&p->lock);
			}
			if (phy_pinned)
				xpon_phy_put_ops_pinned();
		}
		xpon_epon_cycle_frontend(p, mode);
	}

	mutex_lock(&p->lock);
	proceed = xpon_epon_recovery_allowed_locked(p) && p->mode == mode;
	mutex_unlock(&p->lock);

	if (proceed) {
		rtnl_lock();
		dev_open(ndev, NULL);
		rtnl_unlock();
	}

	atomic_set(&p->reopen_holding, 0);
	mutex_unlock(&p->reopen_lock);
}

static int xpon_xg_mbi_soft_reset_unlocked(struct airoha_xpon_dev *p,
					   bool force_rerange)
{
	void __iomem *stop_reg = p->xgpon + XPON_XG_MBI_MPI_STOP_V2;
	u32 active = 0, val;
	bool drained, gdm2_held = false;
	int ch, ret;

	ret = xpon_drain_begin_unlocked(p, &active);
	if (ret && ret != -ETIMEDOUT) {
		dev_warn(p->dev,
			 "XG MBI recovery drain failed (%d); aborting\n", ret);
		return ret;
	}
	drained = (ret == 0);
	if (!drained) {
		/* TX stop timed out on a wedged MAC; drain already rolled back
		 * queues, so fence software T-CONT TX across the SW_RST pulse. */
		for (ch = 0; ch < 32; ch++) {
			if (active & BIT(ch))
				WRITE_ONCE(p->tconts[ch].valid, 0);
		}
		smp_wmb();
	}

	/* Also stop RX MBI/MPI and quiesce+retire FE GDM2/CDM2 channels so any
	 * wedged MBI handshake or PSE/GDM2 packet is cleared before MAC reset. */
	xpon_irq_program(p, p->mode, false);
	val = readl(stop_reg);
	writel(val | XPON_MBI_RX_STOP | XPON_MPI_RX_STOP, stop_reg);
	readl_poll_timeout(stop_reg, val,
			   (val & (XPON_MBI_RX_STOP_DONE | XPON_MPI_RX_STOP_DONE)) ==
			   (XPON_MBI_RX_STOP_DONE | XPON_MPI_RX_STOP_DONE),
			   10, 5000);
	if (xpon_bus_has_gdm2_recovery(p)) {
		p->bus->gdm2_mbi_quiesce(true);
		gdm2_held = true;
	}

	/* Pulse XG MAC soft-reset (active-low) without touching SCU or PHY RX. */
	val = readl(p->xgpon + XPON_XG_SW_RST);
	writel(val & ~XPON_XG_SW_RST_N, p->xgpon + XPON_XG_SW_RST);
	wmb();
	udelay(10);
	writel(val | XPON_XG_SW_RST_N, p->xgpon + XPON_XG_SW_RST);
	wmb();
	udelay(10);

	if (force_rerange) {
		/* Stage 2 escalation: full MAC epoch reset to O2/3 so OLT forces
		 * clean re-ranging and OMCI re-provisions the datapath. */
		if (p->line_state == 2)
			xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN,
					   XPON_XG_INT_FIFO_ERR, 0);
		if (p->netdev)
			netif_carrier_off(p->netdev);
		p->line_state = 0;
		xpon_xg_mac_init_unlocked(p, p->mode);
		ret = xpon_gem_tbl_init_unlocked(p);
		if (ret)
			dev_warn(p->dev, "XG MBI recovery GEM init failed (%d)\n",
				 ret);
		for (ch = 0; ch < 32; ch++) {
			if (!(active & BIT(ch)))
				continue;
			if (READ_ONCE(p->tconts[ch].from_dt)) {
				u16 gem = READ_ONCE(p->tconts[ch].gem_or_llid);
				u16 alloc = READ_ONCE(p->tconts[ch].alloc_id) ?: gem;

				xpon_tcont_hw_write_unlocked(p, ch, alloc, gem,
							     true);
			}
		}
		if (gdm2_held)
			p->bus->gdm2_mbi_resume();
		writel(readl(stop_reg) & ~(XPON_MBI_RX_STOP | XPON_MPI_RX_STOP),
		       stop_reg);
		xpon_irq_program(p, p->mode, true);
		if (drained)
			xpon_drain_finish_unlocked(p, active);
		/* Retire non-DT dynamic T-CONTs after queue reopen so OLT/OMCI
		 * can cleanly re-allocate them after re-ranging. */
		for (ch = 0; ch < 32; ch++) {
			if (!(active & BIT(ch)))
				continue;
			if (!READ_ONCE(p->tconts[ch].from_dt))
				memset(&p->tconts[ch], 0, sizeof(p->tconts[ch]));
			else if (!drained)
				WRITE_ONCE(p->tconts[ch].valid, 1);
		}
		smp_wmb();
		p->xg_mbi_reranges++;
	} else {
		/* Stage 1: bounded MAC epoch soft-reset preserving O5 state. */
		ret = xpon_gem_tbl_init_unlocked(p);
		if (ret)
			dev_warn(p->dev, "XG MBI recovery GEM init failed (%d)\n",
				 ret);
		val = readl(p->xgpon + XPON_XG_RSP_TIME);
		val = (val & ~XPON_XG_RSP_TIME_MASK) |
		      (p->mode == AIROHA_PON_XGSPON ? XPON_XG_RSP_TIME_XGSPON :
						      XPON_XG_RSP_TIME_XGPON);
		writel(val, p->xgpon + XPON_XG_RSP_TIME);
		writel(readl(p->xgpon + XPON_XG_O23_O4_PLOAMU_CTRL) &
		       ~XPON_XG_O23_O4_SW_REPLY,
		       p->xgpon + XPON_XG_O23_O4_PLOAMU_CTRL);
		writel(readl(p->xgpon + XPON_XG_DBG_CAP_SETTING) |
		       XPON_XG_DBG_O52_IDLE_ONLY |
		       XPON_XG_DBG_HW_US_OMCI_MIC |
		       XPON_XG_DBG_HW_DS_OMCI_MIC,
		       p->xgpon + XPON_XG_DBG_CAP_SETTING);
		xpon_xg_program_identity_unlocked(p);
		if (p->onu_id && p->onu_id != XPON_XG_BROADCAST_ONU_ID) {
			writel((p->onu_id & XPON_XG_ONU_ID_MASK) |
			       XPON_XG_ONU_ID_VLD,
			       p->xgpon + XPON_XG_ONU_ID);
			xpon_xg_write_gem_unlocked(p, p->onu_id, true, true);
		}
		writel(p->xg_eqd, p->xgpon + XPON_XG_EQD);
		xpon_xg_set_onu_state_unlocked(p, XPON_XG_ACT_ST_O5);
		for (ch = 1; ch < 32; ch++) {
			u16 alloc, gem;

			if (!(active & BIT(ch)))
				continue;
			gem = READ_ONCE(p->tconts[ch].gem_or_llid);
			alloc = READ_ONCE(p->tconts[ch].alloc_id) ?: gem;
			xpon_tcont_hw_write_unlocked(p, ch, alloc, gem, true);
		}
		if (gdm2_held)
			p->bus->gdm2_mbi_resume();
		writel(readl(stop_reg) & ~(XPON_MBI_RX_STOP | XPON_MPI_RX_STOP),
		       stop_reg);
		xpon_irq_program(p, p->mode, true);
		if (drained) {
			xpon_drain_finish_unlocked(p, active);
		} else {
			for (ch = 0; ch < 32; ch++) {
				if (active & BIT(ch))
					WRITE_ONCE(p->tconts[ch].valid, 1);
			}
			smp_wmb();
		}
		p->xg_mbi_resets++;
	}

	p->xg_mbi_last_reset = jiffies;
	p->xg_mbi_overrun_seen = false;
	p->xg_fifo_err_masked = false;
	p->xg_mbi_stall_since = 0;
	p->xg_mbi_window_start = jiffies;
	p->xg_mbi_window_base = p->xg_mbi_overruns;
	p->xg_mbi_healthy_since = 0;
	return 0;
}

static void xpon_xg_mbi_monitor_locked(struct airoha_xpon_dev *p)
{
	unsigned long now = jiffies;
	unsigned long wedge_jiffies;
	u64 rx_pkts, storm_delta = 0;
	bool storm_trigger = false;
	bool wedge_trigger = false;
	bool escalate;

	if (!READ_ONCE(xgpon_mbi_recovery) ||
	    !xpon_mode_is_xg(p->mode) ||
	    p->ploam_state != AIROHA_PLOAM_O5_OPERATION ||
	    atomic_read(&p->tx_disable_state) != 0) {
		p->xg_mbi_window_start = 0;
		p->xg_mbi_window_base = p->xg_mbi_overruns;
		p->xg_mbi_overrun_seen = false;
		p->xg_mbi_stall_since = 0;
		p->xg_mbi_healthy_since = 0;
		return;
	}

	{
		struct rtnl_link_stats64 st = {};

		xpon_collect_stats64(p, p->netdev, &st);
		rx_pkts = st.rx_packets;
	}

	/* Track sustained healthy RX to clear prior escalation strikes. */
	if (p->xg_mbi_consec_fails > 0 && !p->xg_mbi_overrun_seen) {
		if (!p->xg_mbi_healthy_since) {
			p->xg_mbi_healthy_since = now;
			p->xg_mbi_stall_rx_base = rx_pkts;
		} else if (rx_pkts != p->xg_mbi_stall_rx_base &&
			   time_after_eq(now, p->xg_mbi_healthy_since +
					      XPON_XG_MBI_HEALTHY_CLEAR_JIFFIES)) {
			p->xg_mbi_consec_fails = 0;
			p->xg_mbi_healthy_since = 0;
		}
	}

	/* If FIFO_ERR was masked due to persistent hardware-level overrun storm,
	 * keep feeding overrun samples so the wedge/storm watchdog completes. */
	if (p->xg_fifo_err_masked) {
		u32 fifo_now = readl(p->xgpon + XPON_XG_FIFO_ERR_STS);

		if (fifo_now & XPON_XG_FIFO_ERR_RX_MBI_MASK) {
			p->xg_mbi_overruns++;
			p->xg_mbi_overrun_seen = true;
			p->xg_last_fifo_err = fifo_now;
		}
	}

	/* Trigger A: high-rate RX MBI overrun storm (>=10 over 5s). */
	if (!p->xg_mbi_window_start) {
		p->xg_mbi_window_start = now;
		p->xg_mbi_window_base = p->xg_mbi_overruns;
	} else if (time_after_eq(now, p->xg_mbi_window_start +
				      XPON_XG_MBI_WINDOW_JIFFIES)) {
		storm_delta = p->xg_mbi_overruns - p->xg_mbi_window_base;
		p->xg_mbi_window_start = now;
		p->xg_mbi_window_base = p->xg_mbi_overruns;
		if (storm_delta >= XPON_XG_MBI_OVERRUN_THRESHOLD)
			storm_trigger = true;
	}

	/* Trigger B: slow-drip RX MBI wedge (recurring overruns while pon0 RX
	 * stays completely frozen for xgpon_mbi_wedge_sec seconds). */
	wedge_jiffies = max_t(unsigned long, READ_ONCE(xgpon_mbi_wedge_sec), 3U) * HZ;
	if (p->xg_mbi_overrun_seen) {
		if (!p->xg_mbi_stall_since) {
			p->xg_mbi_stall_since = now;
			p->xg_mbi_stall_rx_base = rx_pkts;
			p->xg_mbi_stall_overrun_base = p->xg_mbi_overruns;
		} else if (rx_pkts != p->xg_mbi_stall_rx_base) {
			/* RX frames are still flowing; transient overrun cleared. */
			p->xg_mbi_overrun_seen = false;
			p->xg_mbi_stall_since = 0;
		} else if (time_after_eq(now, p->xg_mbi_stall_since + wedge_jiffies)) {
			u64 stall_overruns = p->xg_mbi_overruns -
					     p->xg_mbi_stall_overrun_base;
			if (stall_overruns >= XPON_XG_MBI_WEDGE_MIN_OVERRUNS) {
				wedge_trigger = true;
			} else {
				/* Overruns stopped; no ongoing wedge. */
				p->xg_mbi_overrun_seen = false;
				p->xg_mbi_stall_since = 0;
			}
		}
	}

	if (!storm_trigger && !wedge_trigger)
		return;

	if (p->xg_mbi_last_reset &&
	    time_before(now, p->xg_mbi_last_reset + XPON_XG_MBI_COOLDOWN_JIFFIES))
		return;

	escalate = (p->xg_mbi_consec_fails > 0);
	p->xg_mbi_consec_fails++;
	dev_warn(p->dev,
		 "XG(S)-PON O5 RX MBI %s (storm_delta=%llu total=%llu fifo=0x%08x); executing %s\n",
		 wedge_trigger ? "wedge" : "overrun storm",
		 storm_delta, p->xg_mbi_overruns, p->xg_last_fifo_err,
		 escalate ? "stage-2 forced re-ranging (O1)" :
			    "stage-1 bounded MAC soft-reset");
	xpon_xg_mbi_soft_reset_unlocked(p, escalate);
}

static int xpon_epon_pipe_flush_unlocked(struct airoha_xpon_dev *p)
{
	u32 active = 0, val;
	bool drained;
	int ch, ret;

	ret = xpon_drain_begin_unlocked(p, &active);
	if (ret && ret != -ETIMEDOUT) {
		dev_warn(p->dev,
			 "EPON/10G-EPON MAC pipe flush drain failed (%d)\n", ret);
		return ret;
	}
	drained = (ret == 0);
	if (!drained) {
		for (ch = 0; ch < 32; ch++) {
			if (active & BIT(ch))
				WRITE_ONCE(p->tconts[ch].valid, 0);
		}
		smp_wmb();
	}

	/* Stop both RX and TX MBI/MPI pipelines so wedged EPON FIFOs flush cleanly. */
	xpon_irq_program(p, p->mode, false);
	val = readl(p->epon + XPON_EPON_GLB_CFG);
	writel(val | XPON_EPON_RX_STOP_BITS | XPON_EPON_TX_STOP_BITS,
	       p->epon + XPON_EPON_GLB_CFG);
	readl_poll_timeout(p->epon + XPON_EPON_GLB_STS1, val,
			   (val & (XPON_EPON_RX_DONE_BITS | XPON_EPON_TX_DONE_BITS)) ==
			   (XPON_EPON_RX_DONE_BITS | XPON_EPON_TX_DONE_BITS),
			   10, 5000);
	if (xpon_bus_has_gdm2_recovery(p))
		p->bus->gdm2_mbi_quiesce(true);
	udelay(50);

	/* Clear latched exception/interrupt bits, ensure TX fetch timing, and release. */
	if (!readl(p->epon + XPON_EPON_TXFETCH_CFG))
		writel(XPON_EPON_TXFETCH_CFG_DEFAULT,
		       p->epon + XPON_EPON_TXFETCH_CFG);
	writel(0xffffffffU, p->epon + XPON_EPON_EXC_STS);
	writel(0xffffffffU, p->epon + XPON_EPON_INT_STS2);
	writel(0xffffffffU, p->epon + XPON_EPON_INT_STATUS);
	if (xpon_bus_has_gdm2_recovery(p))
		p->bus->gdm2_mbi_resume();
	val = readl(p->epon + XPON_EPON_GLB_CFG);
	writel(val & ~(XPON_EPON_RX_STOP_BITS | XPON_EPON_TX_STOP_BITS),
	       p->epon + XPON_EPON_GLB_CFG);
	wmb();

	xpon_irq_program(p, p->mode, true);
	if (drained) {
		xpon_drain_finish_unlocked(p, active);
	} else {
		for (ch = 0; ch < 32; ch++) {
			if (active & BIT(ch))
				WRITE_ONCE(p->tconts[ch].valid, 1);
		}
		smp_wmb();
	}

	p->epon_mac_resets++;
	p->epon_last_mac_reset = jiffies;
	p->epon_err_seen = false;
	p->epon_wedge_since = 0;
	p->epon_window_start = jiffies;
	p->epon_window_base = p->epon_fifo_overruns;
	p->epon_healthy_since = 0;
	return 0;
}

static void xpon_epon_mac_monitor_locked(struct airoha_xpon_dev *p)
{
	unsigned long now = jiffies;
	unsigned long wedge_jiffies;
	u64 rx_pkts, storm_delta = 0;
	bool storm_trigger = false;
	bool wedge_trigger = false;
	bool escalate;

	if (!READ_ONCE(epon_recovery) ||
	    !xpon_mode_is_epon(p->mode) ||
	    p->line_state != 2 ||
	    atomic_read(&p->tx_disable_state) != 0 ||
	    atomic_read(&p->frontend_parked) != 0 ||
	    p->los_active) {
		p->epon_window_start = 0;
		p->epon_window_base = p->epon_fifo_overruns;
		p->epon_err_seen = false;
		p->epon_wedge_since = 0;
		p->epon_healthy_since = 0;
		return;
	}

	{
		struct rtnl_link_stats64 st = {};

		xpon_collect_stats64(p, p->netdev, &st);
		rx_pkts = st.rx_packets;
	}

	if (p->epon_wedge_consec_fails > 0 && !p->epon_err_seen) {
		if (!p->epon_healthy_since) {
			p->epon_healthy_since = now;
			p->epon_wedge_rx_base = rx_pkts;
		} else if (rx_pkts != p->epon_wedge_rx_base &&
			   time_after_eq(now, p->epon_healthy_since +
					      XPON_EPON_HEALTHY_CLEAR_JIFFIES)) {
			p->epon_wedge_consec_fails = 0;
			p->epon_healthy_since = 0;
		}
	}

	/* Trigger A: high-rate EPON/10G-EPON MAC FIFO error storm (>=10 over 5s). */
	if (!p->epon_window_start) {
		p->epon_window_start = now;
		p->epon_window_base = p->epon_fifo_overruns;
	} else if (time_after_eq(now, p->epon_window_start +
				      XPON_EPON_ERR_WINDOW_JIFFIES)) {
		storm_delta = p->epon_fifo_overruns - p->epon_window_base;
		p->epon_window_start = now;
		p->epon_window_base = p->epon_fifo_overruns;
		if (storm_delta >= XPON_EPON_ERR_STORM_THRESHOLD)
			storm_trigger = true;
	}

	/* Trigger B: slow-drip registered RX wedge (recurring FIFO/burst errors
	 * while pon0 RX stays frozen for epon_wedge_sec seconds). */
	wedge_jiffies = max_t(unsigned long, READ_ONCE(epon_wedge_sec), 3U) * HZ;
	if (p->epon_err_seen) {
		if (!p->epon_wedge_since) {
			p->epon_wedge_since = now;
			p->epon_wedge_rx_base = rx_pkts;
			p->epon_wedge_err_base = p->epon_fifo_overruns;
		} else if (rx_pkts != p->epon_wedge_rx_base) {
			p->epon_err_seen = false;
			p->epon_wedge_since = 0;
		} else if (time_after_eq(now, p->epon_wedge_since + wedge_jiffies)) {
			u64 stall_errs = p->epon_fifo_overruns -
					 p->epon_wedge_err_base;
			if (stall_errs >= XPON_EPON_WEDGE_MIN_ERRS) {
				wedge_trigger = true;
			} else {
				p->epon_err_seen = false;
				p->epon_wedge_since = 0;
			}
		}
	}

	if (!storm_trigger && !wedge_trigger)
		return;

	if (p->epon_last_mac_reset &&
	    time_before(now, p->epon_last_mac_reset + XPON_EPON_WEDGE_COOLDOWN_JIFFIES))
		return;

	escalate = (p->epon_wedge_consec_fails > 0);
	p->epon_wedge_consec_fails++;
	if (!escalate) {
		dev_warn(p->dev,
			 "EPON/10G-EPON registered MAC %s (storm_delta=%llu total=%llu int2=0x%08x); executing stage-1 MBI/MPI pipe flush\n",
			 wedge_trigger ? "wedge" : "error storm",
			 storm_delta, p->epon_fifo_overruns,
			 p->epon_last_int2_err);
		xpon_epon_pipe_flush_unlocked(p);
	} else {
		dev_warn(p->dev,
			 "EPON/10G-EPON persistent MAC %s (total=%llu int2=0x%08x); escalating to stage-2 PCS + frontend + netdev re-init\n",
			 wedge_trigger ? "wedge" : "error storm",
			 p->epon_fifo_overruns, p->epon_last_int2_err);
		xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN,
				   p->epon_last_int2_err ? p->epon_last_int2_err :
							   XPON_EPON_INT2_RXFIFO_OVRN,
				   0);
		p->onu_id = 0;
		p->line_state = 1;
		p->ploam_state = AIROHA_EPON_LINK_REGISTERING;
		p->epon_last_mac_reset = now;
		p->epon_err_seen = false;
		p->epon_wedge_since = 0;
		p->epon_window_start = now;
		p->epon_window_base = p->epon_fifo_overruns;
		p->epon_force_reinit = true;
		if (!p->epon_reopen_armed) {
			p->epon_reopen_armed = true;
			schedule_delayed_work(&p->reopen_work, HZ / 2);
		}
	}
}

static void xpon_recover_work(struct work_struct *work)
{
	struct airoha_xpon_dev *p = container_of(to_delayed_work(work),
						 struct airoha_xpon_dev,
						 recover_work);
	struct airoha_bosa_telemetry bt;
	bool los = false;

	mutex_lock(&p->lock);
	if (p->mode != AIROHA_PON_OFF) {
		struct airoha_pon_frontend *f = xpon_frontend_get(p);
		struct airoha_pon_frontend_signal_status sig = { 0 };

		if (f && f->ops->get_signal_status &&
		    !f->ops->get_signal_status(f, &sig) && sig.signal_valid)
			los = !sig.signal_present;
		else if (!xpon_bosa_telemetry(p, &bt))
			los = bt.rx_power_uw < 1U;
		p->los_active = los;
		xpon_update_leds_locked(p);

		if (xpon_mode_is_epon(p->mode)) {
			if (atomic_read(&p->epon_nack_active) &&
			    time_after_eq(jiffies, p->epon_nack_until)) {
				atomic_set(&p->epon_nack_active, 0);
				p->epon_nack_until = 0;
				dev_info(p->dev,
					 "EPON/10G-EPON NACK backoff expired; resuming discovery\n");
			}
			xpon_epon_mac_monitor_locked(p);
			if (xpon_epon_recovery_allowed_locked(p)) {
				int silent_reqs = atomic_read(&p->epon_unanswered_reqs);

				if (!p->epon_stall_since)
					p->epon_stall_since = jiffies;
				if (silent_reqs >= 3 && !p->epon_burst_wedge) {
					p->epon_burst_wedge = true;
					dev_warn(p->dev,
						 "EPON/10G-EPON %d consecutive unanswered REGISTER_REQ bursts (dscv_ctrl=0x%08x); triggering staged burst-path recovery\n",
						 silent_reqs,
						 readl(p->epon + XPON_EPON_LLID_DSCVRY_CTRL));
					p->epon_reopen_armed = true;
					mod_delayed_work(system_wq, &p->reopen_work, HZ / 4);
				} else if (!p->epon_reopen_armed) {
					unsigned long delay =
						(p->epon_reopen_strikes == 0) ?
						XPON_EPON_REOPEN_STRIKE1_JIFFIES :
						XPON_EPON_REOPEN_RETRY_JIFFIES;

					p->epon_reopen_armed = true;
					schedule_delayed_work(&p->reopen_work, delay);
				}
			} else {
				p->epon_stall_since = 0;
				if (p->line_state == 2)
					p->epon_reopen_strikes = 0;
				if (p->epon_reopen_armed) {
					p->epon_reopen_armed = false;
					cancel_delayed_work(&p->reopen_work);
				}
			}
		} else {
			p->epon_stall_since = 0;
			p->epon_reopen_strikes = 0;
			if (p->epon_reopen_armed) {
				p->epon_reopen_armed = false;
				cancel_delayed_work(&p->reopen_work);
			}
			xpon_xg_mbi_monitor_locked(p);
		}

		schedule_delayed_work(&p->recover_work, HZ);
	} else {
		p->los_active = false;
		p->epon_stall_since = 0;
		p->epon_reopen_strikes = 0;
		if (p->epon_reopen_armed) {
			p->epon_reopen_armed = false;
			cancel_delayed_work(&p->reopen_work);
		}
		xpon_update_leds_locked(p);
	}
	mutex_unlock(&p->lock);
}

/* -------------------------------------------------------------------------
 * Read-only sysfs recovery & state telemetry
 * ------------------------------------------------------------------------- */
static ssize_t ploam_state_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u32 val;

	mutex_lock(&p->lock);
	val = p->ploam_state;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t epon_reopen_count_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u32 val;

	mutex_lock(&p->lock);
	val = p->epon_reopen_count;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t epon_reopen_strikes_show(struct device *dev,
					struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u32 val;

	mutex_lock(&p->lock);
	val = p->epon_reopen_strikes;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t epon_fe_reset_count_show(struct device *dev,
					struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u32 val;

	mutex_lock(&p->lock);
	val = p->epon_fe_reset_count;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t xgpon_mbi_overruns_show(struct device *dev,
				       struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u64 val;

	mutex_lock(&p->lock);
	val = p->xg_mbi_overruns;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "%llu\n", val);
}

static ssize_t xgpon_mbi_resets_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u32 val;

	mutex_lock(&p->lock);
	val = p->xg_mbi_resets;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t xgpon_mbi_reranges_show(struct device *dev,
				       struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u32 val;

	mutex_lock(&p->lock);
	val = p->xg_mbi_reranges;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t xgpon_tx_resyncs_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u32 val;

	mutex_lock(&p->lock);
	val = p->xg_tx_resyncs;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t xgpon_fifo_err_latched_show(struct device *dev,
					   struct device_attribute *attr,
					   char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u32 val;

	mutex_lock(&p->lock);
	val = p->xg_fifo_err_latched;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "0x%08x\n", val);
}

static ssize_t epon_mac_errs_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u64 val;

	mutex_lock(&p->lock);
	val = p->epon_mac_errs;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "%llu\n", val);
}

static ssize_t epon_int2_err_latched_show(struct device *dev,
					  struct device_attribute *attr,
					  char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u32 val;

	mutex_lock(&p->lock);
	val = p->epon_int2_err_latched;
	mutex_unlock(&p->lock);
	return sysfs_emit(buf, "0x%08x\n", val);
}

static ssize_t tx_timeouts_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%lld\n", (long long)atomic64_read(&p->tx_timeouts));
}

static ssize_t omci_msk_store(struct device *dev,
			      struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	u8 key[16];
	size_t len = count;
	int ret;

	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' ||
			   buf[len - 1] == ' '))
		len--;
	if (len != 32 || hex2bin(key, buf, sizeof(key)))
		return -EINVAL;

	mutex_lock(&p->lock);
	ret = xpon_xg_install_omci_msk_unlocked(p, key);
	mutex_unlock(&p->lock);
	memzero_explicit(key, sizeof(key));
	return ret ? ret : (ssize_t)count;
}

static ssize_t recovery_status_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	struct airoha_gdm2_recovery_stats gdm2 = { 0 };
	bool has_gdm2 = false;
	ssize_t n;

	if (xpon_bus_has_gdm2_recovery(p) && p->bus->gdm2_get_recovery_stats)
		has_gdm2 = (p->bus->gdm2_get_recovery_stats(&gdm2) == 0);

	mutex_lock(&p->lock);
	n = sysfs_emit(buf,
		       "mode=%u line_state=%u ploam_state=%u onu_id=%u tx_disable=%d parked=%d "
		       "epon_recovery=%d epon_reopens=%u epon_strikes=%u epon_fe_resets=%u epon_burst_wedge_rec=%u "
		       "epon_mac_errs=%llu epon_fifo_ovrn=%llu epon_mac_resets=%u epon_int2_latched=0x%08x "
		       "epon_llid0_sts=0x%08x epon_disc_gates=%lld epon_reg_reqs=%lld epon_reg_acks=%llu "
		       "epon_dereg=%llu epon_nack=%llu epon_mpcp_tmo=%llu epon_sync_time=0x%x "
		       "epon_rx_mpcp=%u epon_rx_gate=%u epon_tx_mpcp=%u epon_rx_oam=%u epon_tx_uceth=%u "
		       "epon_txmbi_eth=%u epon_txmpi_eth=%u epon_tx_mceth=%u epon_txmbi_err=%u "
		       "xg_mbi_recovery=%d xg_mbi_overruns=%llu xg_mbi_resets=%u xg_mbi_reranges=%u "
		       "xg_tx_resyncs=%u xg_mac_errs=%llu xg_fifo_latched=0x%08x xg_fifo_masked=%d xg_fifo_storms=%u "
		       "xg_eqd=0x%08x xg_prof=%d xg_keys=%d xg_kidx=0x%08x "
		       "xg_ploamd_ok=%llu xg_ploamd_rej=%llu xg_sn_req=%llu xg_sn_sent=%llu "
		       "xg_rng_req=%llu xg_reg_sent=%llu xg_key_ctrl=%llu xg_key_rpt=%llu tx_timeouts=%lld",
		       p->mode, p->line_state, p->ploam_state, p->onu_id,
		       atomic_read(&p->tx_disable_state),
		       atomic_read(&p->frontend_parked),
		       READ_ONCE(epon_recovery) ? 1 : 0,
		       p->epon_reopen_count, p->epon_reopen_strikes,
		       p->epon_fe_reset_count, p->epon_burst_wedge_recoveries,
		       p->epon_mac_errs, p->epon_fifo_overruns,
		       p->epon_mac_resets, p->epon_int2_err_latched,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_LLID0_DSCVRY_STS) : 0U,
		       (long long)atomic64_read(&p->epon_disc_gates),
		       (long long)atomic64_read(&p->epon_reg_reqs),
		       p->epon_reg_acks, p->epon_dereg_cnt, p->epon_nack_cnt,
		       p->epon_mpcp_tmo_cnt, p->epon_sync_time,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_RXMPI_MPCP_CNT) : 0U,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_RXMPI_GATE_CNT) : 0U,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_TXMPI_MPCP_CNT) : 0U,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_RXMPI_OAM_CNT) : 0U,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_TXMPI_UCETH_CNT) : 0U,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_TXMBI_ETH_CNT) : 0U,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_TXMPI_ETH_CNT) : 0U,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_TXMPI_MCETH_CNT) : 0U,
		       xpon_mode_is_epon(p->mode) ? readl(p->epon + XPON_EPON_TXMBI_ERR_CNT) : 0U,
		       READ_ONCE(xgpon_mbi_recovery) ? 1 : 0,
		       p->xg_mbi_overruns, p->xg_mbi_resets,
		       p->xg_mbi_reranges, p->xg_tx_resyncs,
		       p->xg_mac_err_count, p->xg_fifo_err_latched,
		       p->xg_fifo_err_masked ? 1 : 0, p->xg_fifo_err_storms,
		       p->xg_eqd, p->xg_profile_ready ? 1 : 0,
		       p->xg_keys_ready ? 1 : 0,
		       xpon_mode_is_xg(p->mode) ? readl(p->xgpon + XPON_XG_CUR_KIDX) : 0U,
		       p->xg_ploamd_ok, p->xg_ploamd_rej,
		       p->xg_sn_req_cnt, p->xg_sn_sent_cnt,
		       p->xg_rng_req_cnt, p->xg_reg_sent_cnt,
		       p->xg_key_ctrl_cnt, p->xg_key_rpt_cnt,
		       (long long)atomic64_read(&p->tx_timeouts));
	mutex_unlock(&p->lock);

	if (has_gdm2)
		n += sysfs_emit_at(buf, n,
				   " gdm2_p2_iq=%u gdm2_mbi_terms=%u gdm2_retires=%u "
				   "gdm2_pse_resets=%u gdm2_iq_stalls=%u gdm2_iq_wdog=%u\n",
				   gdm2.p2_iq_pcnt, gdm2.mbi_terminates,
				   gdm2.chn_retires, gdm2.pse_soft_resets,
				   gdm2.iq_stall_events, gdm2.watchdog_enabled);
	else
		n += sysfs_emit_at(buf, n, "\n");

	return n;
}

static DEVICE_ATTR_WO(omci_msk);
static DEVICE_ATTR_RO(ploam_state);
static DEVICE_ATTR_RO(epon_reopen_count);
static DEVICE_ATTR_RO(epon_reopen_strikes);
static DEVICE_ATTR_RO(epon_fe_reset_count);
static DEVICE_ATTR_RO(epon_mac_errs);
static DEVICE_ATTR_RO(epon_int2_err_latched);
static DEVICE_ATTR_RO(xgpon_mbi_overruns);
static DEVICE_ATTR_RO(xgpon_mbi_resets);
static DEVICE_ATTR_RO(xgpon_mbi_reranges);
static DEVICE_ATTR_RO(xgpon_tx_resyncs);
static DEVICE_ATTR_RO(xgpon_fifo_err_latched);
static DEVICE_ATTR_RO(tx_timeouts);
static DEVICE_ATTR_RO(recovery_status);

static struct attribute *xpon_recovery_attrs[] = {
	&dev_attr_omci_msk.attr,
	&dev_attr_ploam_state.attr,
	&dev_attr_epon_reopen_count.attr,
	&dev_attr_epon_reopen_strikes.attr,
	&dev_attr_epon_fe_reset_count.attr,
	&dev_attr_epon_mac_errs.attr,
	&dev_attr_epon_int2_err_latched.attr,
	&dev_attr_xgpon_mbi_overruns.attr,
	&dev_attr_xgpon_mbi_resets.attr,
	&dev_attr_xgpon_mbi_reranges.attr,
	&dev_attr_xgpon_tx_resyncs.attr,
	&dev_attr_xgpon_fifo_err_latched.attr,
	&dev_attr_tx_timeouts.attr,
	&dev_attr_recovery_status.attr,
	NULL,
};

static const struct attribute_group xpon_recovery_group = {
	.attrs = xpon_recovery_attrs,
};

static int xpon_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct net_device *ndev;
	struct airoha_xpon_netdev_priv *priv;
	struct airoha_xpon_dev *p;
	struct resource *res;
	const char *name = "pon0";
	u8 mac_addr[ETH_ALEN];
	int ret;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->dev = dev;
	mutex_init(&p->lock);
	spin_lock_init(&p->mib_lock);
	mutex_init(&p->reopen_lock);
	INIT_DELAYED_WORK(&p->recover_work, xpon_recover_work);
	INIT_DELAYED_WORK(&p->reopen_work, xpon_reopen_work);
	atomic_set(&p->reopen_holding, 0);
	atomic_set(&p->tx_disable_state, 1); /* Laser-safe boot default */
	atomic_set(&p->frontend_parked, 1);
	atomic64_set(&p->tx_timeouts, 0);
	p->mode = AIROHA_PON_OFF;
	p->ploam_state = AIROHA_PLOAM_OFF;
	p->omci_channel = 0xff;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	p->mac_base = devm_ioremap(dev, res ? res->start : AIROHA_XPON_TOP_BASE,
				   0x8000);
	p->qdma1 = devm_ioremap(dev, AIROHA_QDMA1_WAN_BASE, 0x2000);
	p->scu = devm_ioremap(dev, AIROHA_SCU_BASE, 0x1000);
	if (!p->mac_base || !p->qdma1 || !p->scu) {
		dev_err(dev, "failed to map xPON MAC/QDMA1/SCU windows\n");
		return -ENOMEM;
	}
	p->gpon = p->mac_base + 0x4000;
	p->xgpon = p->mac_base + 0x5000;
	p->epon = p->mac_base + 0x6000;

	p->irq = platform_get_irq(pdev, 0);
	if (p->irq < 0) {
		dev_err(dev, "missing xPON MAC IRQ (DT GIC SPI 42): %d\n",
			p->irq);
		return p->irq;
	}

	if (of_find_property(dev->of_node, "airoha,netdev-name", NULL)) {
		if (!of_property_read_string(dev->of_node, "airoha,netdev-name",
					     &name) && dev_valid_name(name) &&
		    !strchr(name, '%'))
			;
		else
			name = "pon0";
	}
	ndev = alloc_netdev(sizeof(*priv), name, NET_NAME_UNKNOWN,
			    xpon_netdev_setup);
	if (!ndev)
		return -ENOMEM;
	priv = netdev_priv(ndev);
	priv->xpon = p;
	p->netdev = ndev;
	SET_NETDEV_DEV(ndev, dev);

	if (!of_get_mac_address(dev->of_node, mac_addr) &&
	    is_valid_ether_addr(mac_addr))
		eth_hw_addr_set(ndev, mac_addr);
	else
		eth_hw_addr_random(ndev);

	memcpy(p->factory_mac, ndev->dev_addr, ETH_ALEN);
	p->factory_mac_valid = true;
	memcpy(p->auth.onu_mac, ndev->dev_addr, ETH_ALEN);
	p->auth.onu_mac_override = false;

	xpon_parse_dt_tconts(p);
	xpon_parse_dt_serial(p);
	memcpy(p->factory_serial, p->auth.serial, sizeof(p->factory_serial));

	ret = register_netdev(ndev);
	if (ret) {
		dev_err(dev, "register_netdev(%s) failed: %d\n", ndev->name, ret);
		free_netdev(ndev);
		p->netdev = NULL;
		return ret;
	}
	netif_carrier_off(ndev);

	ret = devm_request_threaded_irq(dev, p->irq, xpon_irq_hard_fn,
					xpon_irq_thread_fn,
					IRQF_ONESHOT, "airoha-xpon", p);
	if (ret) {
		dev_err(dev, "request_threaded_irq(%d) failed: %d\n", p->irq,
			ret);
		unregister_netdev(ndev);
		p->netdev = NULL;
		return ret;
	}

	p->bus = airoha_soc_bus_get();
	if (p->bus && p->bus->set_xpon_mac_addr)
		p->bus->set_xpon_mac_addr(ndev->dev_addr);
	if (p->bus && p->bus->qdma1_rx_register) {
		ret = p->bus->qdma1_rx_register(xpon_rx_cb, p);
		if (!ret)
			p->rx_registered = true;
		else
			dev_warn(dev, "qdma1_rx_register failed: %d\n", ret);
	}

	p->dp_ops.abi_version = AIROHA_XPON_DP_ABI_V1;
	p->dp_ops.xpon_netdev = ndev;
	p->dp_ops.get_active_mode = xpon_dp_get_active_mode;
	p->dp_ops.resolve_egress = xpon_dp_resolve_egress;
	p->dp_ops.purge_ppe_by_tcont = xpon_dp_purge_ppe_by_tcont;
	ret = airoha_register_xpon_dp_ops(&p->dp_ops);
	if (!ret) {
		p->ops_registered = true;
	} else if (ret == -ENODEV) {
		dev_info(dev,
			 "host xPON dp_ops registry unavailable; standalone mode (netlink still active)\n");
	} else {
		dev_warn(dev, "airoha_register_xpon_dp_ops failed: %d\n", ret);
	}

	platform_set_drvdata(pdev, p);
	ret = devm_device_add_group(dev, &xpon_recovery_group);
	if (ret)
		dev_warn(dev, "sysfs recovery group registration failed: %d\n",
			 ret);

	led_trigger_register_simple("pon0-online", &p->led_online);
	led_trigger_register_simple("pon0-registration", &p->led_reg);
	led_trigger_register_simple("pon0-los", &p->led_los);

	mutex_lock(&airoha_xpon_global_lock);
	rcu_assign_pointer(airoha_xpon_global, p);
	mutex_unlock(&airoha_xpon_global_lock);

	schedule_delayed_work(&p->recover_work, HZ);

	dev_info(dev,
		 "xPON MAC ready: netdev=%s irq=%d mac=0x%lx qdma1=0x%lx\n",
		 ndev->name, p->irq, res ? (unsigned long)res->start :
		 (unsigned long)AIROHA_XPON_TOP_BASE,
		 (unsigned long)AIROHA_QDMA1_WAN_BASE);
	return 0;
}

static void xpon_remove(struct platform_device *pdev)
{
	struct airoha_xpon_dev *p = platform_get_drvdata(pdev);
	struct net_device *ndev = p->netdev;
	int ch;

	cancel_delayed_work_sync(&p->recover_work);
	cancel_delayed_work_sync(&p->reopen_work);
	led_trigger_unregister_simple(p->led_online);
	led_trigger_unregister_simple(p->led_reg);
	led_trigger_unregister_simple(p->led_los);

	/* Remove the dataplane ops first, then wait for RCU readers. */
	if (p->ops_registered)
		airoha_unregister_xpon_dp_ops(&p->dp_ops);

	mutex_lock(&airoha_xpon_global_lock);
	rcu_assign_pointer(airoha_xpon_global, NULL);
	mutex_unlock(&airoha_xpon_global_lock);
	synchronize_rcu();

	if (p->rx_registered && p->bus && p->bus->qdma1_rx_unregister)
		p->bus->qdma1_rx_unregister(p);
	if (p->bus)
		airoha_soc_bus_put(p->bus);

	mutex_lock(&p->lock);
	for (ch = 0; ch < 32; ch++) {
		if (READ_ONCE(p->tconts[ch].valid))
			xpon_tcont_retire_unlocked(p, (u8)ch, true);
	}
	if (p->mode != AIROHA_PON_OFF) {
		xpon_irq_program(p, p->mode, false);
		/* Quiet the MAC before the module goes away. */
		xpon_mac_tx_stop_unlocked(p);
	}
	mutex_unlock(&p->lock);

	if (ndev) {
		unregister_netdev(ndev);
		p->netdev = NULL;
	}
	xpon_frontend_unprepare(p);
	xpon_frontend_put(p);
}

static const struct of_device_id xpon_of_match[] = {
	{ .compatible = "airoha,airoha-xpon-mac" },
	{ .compatible = "airoha,an7581-xpon-mac" },
	{ .compatible = "airoha,an7583-xpon-mac" },
	{ .compatible = "airoha,an7552-xpon-mac" },
	{ }
};
MODULE_DEVICE_TABLE(of, xpon_of_match);

static struct platform_driver airoha_xpon_driver = {
	.probe = xpon_probe,
	.remove = xpon_remove,
	.driver = {
		.name = "airoha-xpon",
		.of_match_table = xpon_of_match,
	},
};

static int __init airoha_xpon_init(void)
{
	int ret;

	ret = xpon_netlink_register();
	if (ret)
		return ret;
	ret = platform_driver_register(&airoha_xpon_driver);
	if (ret)
		xpon_netlink_unregister();
	return ret;
}

static void __exit airoha_xpon_exit(void)
{
	platform_driver_unregister(&airoha_xpon_driver);
	xpon_netlink_unregister();
}

module_init(airoha_xpon_init);
module_exit(airoha_xpon_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Airoha Open SoC Enablement contributors");
MODULE_DESCRIPTION("Airoha xPON MAC platform driver, DP ops and Generic Netlink control");
MODULE_ALIAS("platform:airoha-xpon");
