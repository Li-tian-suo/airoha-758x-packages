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
		 "Enable XG(S)-PON O5 RX MBI overrun soft-reset recovery (default: 1)");

static uint xgpon_mbi_err_mask;
module_param(xgpon_mbi_err_mask, uint, 0644);
MODULE_PARM_DESC(xgpon_mbi_err_mask,
		 "XG(S)-PON INT_STATUS bitmask for RX MBI overrun events (0 = disabled)");

#define XPON_EPON_REOPEN_STRIKE1_JIFFIES	(5UL * HZ)
#define XPON_EPON_REOPEN_RETRY_JIFFIES		(30UL * HZ)
#define XPON_XG_MBI_WINDOW_JIFFIES		(5UL * HZ)
#define XPON_XG_MBI_OVERRUN_THRESHOLD		10ULL
#define XPON_XG_MBI_COOLDOWN_JIFFIES		(60UL * HZ)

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
	[AIROHA_PON_EPON_1G] = AIROHA_SCU_WAN_SEL_EPON_1G,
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

int xpon_bosa_telemetry(struct airoha_xpon_dev *p, struct airoha_bosa_telemetry *out)
{
	const struct airoha_bosa_ops *(*get)(void);
	const struct airoha_bosa_ops *ops;
	struct airoha_pon_frontend *f = xpon_frontend_get(p);
	int ret;

	if (f && f->ops->get_diagnostics) {
		struct airoha_pon_frontend_diagnostics d;

		ret = f->ops->get_diagnostics(f, &d);
		if (!ret) {
			memset(out, 0, sizeof(*out));
			out->temperature_mc = ((s32)d.temperature * 1000) / 256;
			out->voltage_mv = d.voltage / 10;
			out->bias_ua = (u32)d.tx_bias * 2;
			out->tx_power_uw = d.tx_power / 10;
			out->rx_power_uw = d.rx_power / 10;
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
	return ret;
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
		if (!ret)
			atomic_set(&p->tx_disable_state, disable ? 1 : 0);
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
	if (!ret)
		atomic_set(&p->tx_disable_state, disable ? 1 : 0);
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
	int i, chosen = -1;

	if (!wan_dev || !out)
		return -EINVAL;

	rcu_read_lock();
	p = rcu_dereference(airoha_xpon_global);
	if (!p || p->netdev != wan_dev) {
		rcu_read_unlock();
		return -ENODEV;
	}
	if (READ_ONCE(p->mode) == AIROHA_PON_OFF) {
		rcu_read_unlock();
		return -ENETDOWN;
	}
	for (i = 0; i < 32; i++) {
		if (!READ_ONCE(p->tconts[i].valid))
			continue;
		if (READ_ONCE(p->tconts[i].outer_vid) == uni_vid) {
			chosen = i;
			break;
		}
		if (chosen < 0)
			chosen = i;
	}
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

	if (!xpon_has_serial(p))
		return;
	vid = ((u32)sn[0] << 24) | ((u32)sn[1] << 16) |
	      ((u32)sn[2] << 8) | (u32)sn[3];
	vsn = ((u32)sn[4] << 24) | ((u32)sn[5] << 16) |
	      ((u32)sn[6] << 8) | (u32)sn[7];

	if (p->mode == AIROHA_PON_GPON) {
		writel(vid, p->gpon + XPON_GPON_VENDOR_ID);
		writel(vsn, p->gpon + XPON_GPON_VS_SN);
	} else if (p->mode == AIROHA_PON_XGPON || p->mode == AIROHA_PON_XGSPON) {
		writel(vid, p->xgpon + XPON_XG_VENDOR_ID);
		writel(vsn, p->xgpon + XPON_XG_VS_SN);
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

		if (xpon_has_serial(p)) {
			xpon_program_sn_unlocked(p);
		} else if (p->mode == AIROHA_PON_GPON) {
			writel(0, p->gpon + XPON_GPON_VENDOR_ID);
			writel(0, p->gpon + XPON_GPON_VS_SN);
		} else if (p->mode == AIROHA_PON_XGPON ||
			   p->mode == AIROHA_PON_XGSPON) {
			writel(0, p->xgpon + XPON_XG_VENDOR_ID);
			writel(0, p->xgpon + XPON_XG_VS_SN);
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
	int ret = 0;

	if (ch >= 32U)
		return -EINVAL;
	mutex_lock(&p->lock);
	if (!valid) {
		ret = xpon_tcont_retire_unlocked(p, ch, true);
		mutex_unlock(&p->lock);
		return ret;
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
	if (p->mode == AIROHA_PON_GPON || p->mode == AIROHA_PON_XGPON ||
	    p->mode == AIROHA_PON_XGSPON)
		ret = xpon_tcont_hw_write_unlocked(p, 0,
						   p->tconts[0].alloc_id ?: gem,
						   gem, true);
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

int xpon_stats_get(struct airoha_xpon_dev *p,
		   struct airoha_xpon_stats_snapshot *out)
{
	memset(out, 0, sizeof(*out));
	if (!p->netdev)
		return 0;
	out->tx_packets = READ_ONCE(p->netdev->stats.tx_packets);
	out->tx_bytes = READ_ONCE(p->netdev->stats.tx_bytes);
	out->rx_packets = READ_ONCE(p->netdev->stats.rx_packets);
	out->rx_bytes = READ_ONCE(p->netdev->stats.rx_bytes);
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
	case AIROHA_PON_XGSPON:
		en = XPON_INT_PLOAMD_RECV | XPON_INT_PLOAMU_SEND |
		     XPON_INT_AES_KEY_SWITCH_DONE;
		writel(enable ? 0xffffffffU : 0, p->xgpon + XPON_XG_INT_STATUS);
		writel(enable ? en : 0, p->xgpon + XPON_XG_INT_ENABLE);
		break;
	case AIROHA_PON_EPON_1G:
	case AIROHA_PON_10GEPON_ASY:
	case AIROHA_PON_10GEPON_SYM:
		en = XPON_EPON_INT_DISCOVERY_GATE | XPON_EPON_INT_LLID_MASK |
		     XPON_EPON_INT_MPCP_TIMEOUT;
		writel(enable ? 0xffffffffU : 0, p->epon + XPON_EPON_INT_STATUS);
		writel(enable ? en : 0, p->epon + XPON_EPON_INT_EN);
		break;
	default:
		break;
	}
}

static int xpon_ploam_assign_locked(struct airoha_xpon_dev *p, u16 alloc_id)
{
	u32 ch, limit;
	int ret;

	limit = (p->mode == AIROHA_PON_GPON) ? 16 : 32;
	for (ch = 0; ch < limit; ch++) {
		if (READ_ONCE(p->tconts[ch].valid) &&
		    READ_ONCE(p->tconts[ch].alloc_id) == alloc_id)
			return 0; /* already assigned */
	}
	for (ch = 0; ch < limit; ch++) {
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
 * Push an upstream PLOAM message into the GPON (3 words / 12B) or XG(S)-PON
 * (12 words / 48B) PLOAMU hardware TX FIFO. Caller holds p->lock.
 */
static int xpon_ploamu_send_locked(struct airoha_xpon_dev *p, bool is_xg,
				   const u8 *buf, u32 words)
{
	void __iomem *fifo = is_xg ? (p->xgpon + XPON_XG_PLOAMU_FIFO) :
				     (p->gpon + XPON_GPON_PLOAMU_FIFO);
	void __iomem *wdata = is_xg ? (p->xgpon + XPON_XG_PLOAMU_WDATA) :
				      (p->gpon + XPON_GPON_PLOAMU_WDATA);
	u32 avail = readl(fifo) & XPON_PLOAMU_FIFO_AVAIL_MASK;
	u32 i;

	if (avail < words)
		return -ENOSPC;

	for (i = 0; i < words; i++) {
		u32 w = ((u32)buf[i * 4 + 0] << 24) |
			((u32)buf[i * 4 + 1] << 16) |
			((u32)buf[i * 4 + 2] << 8) |
			(u32)buf[i * 4 + 3];

		writel(w, wdata);
	}
	wmb();
	return 0;
}

static void xpon_ploamu_tx_sn_locked(struct airoha_xpon_dev *p, bool is_xg)
{
	u8 m[48] = { 0 };
	u16 rnd;

	if (!xpon_has_serial(p))
		return;
	get_random_bytes(&rnd, sizeof(rnd));

	if (is_xg) {
		/* ITU-T G.987.3 / G.9807.1 Serial_Number_ONU (0x01): unassigned 0x03ff */
		m[0] = 0x03;
		m[1] = 0xff;
		m[2] = XPON_PLOAMU_MSG_SERIAL_NUMBER;
		m[3] = 0;
		memcpy(&m[4], p->auth.serial, 8);
		m[12] = (rnd >> 8) & 0xff;
		m[13] = rnd & 0xff;
		m[16] = 0x05; /* ONU management + dying-gasp capability */
		xpon_ploamu_send_locked(p, true, m, 12U);
	} else {
		/* ITU-T G.984.3 Serial_Number_ONU (0x01): broadcast ONU-ID 0xff */
		m[0] = 0xff;
		m[1] = XPON_PLOAMU_MSG_SERIAL_NUMBER;
		memcpy(&m[2], p->auth.serial, 8);
		m[10] = (rnd >> 8) & 0xff;
		m[11] = (rnd & 0xfc) | 0x01;
		xpon_ploamu_send_locked(p, false, m, 3U);
	}
}

static void xpon_ploamu_tx_reg_locked(struct airoha_xpon_dev *p, bool is_xg,
				      u8 seq_no)
{
	u8 m[48] = { 0 };

	if (is_xg) {
		size_t rlen = min_t(size_t, p->auth.reg_id_len,
				    AIROHA_NL_REG_ID_LEN);

		/* ITU-T G.987.3 / G.9807.1 Registration (0x02): 36-byte Reg-ID */
		m[0] = (p->onu_id >> 8) & 0x03;
		m[1] = p->onu_id & 0xff;
		m[2] = XPON_PLOAMU_MSG_REGISTRATION;
		m[3] = seq_no;
		if (rlen > 0)
			memcpy(&m[4], p->auth.reg_id_bytes, rlen);
		xpon_ploamu_send_locked(p, true, m, 12U);
	} else {
		size_t plen = min_t(size_t, p->auth.ploam_password_len,
				    AIROHA_NL_PLOAM_PASSWORD_LEN);

		/* ITU-T G.984.3 Password (0x02): 10-byte password field */
		m[0] = p->onu_id & 0xff;
		m[1] = XPON_PLOAMU_MSG_REGISTRATION;
		if (plen > 0)
			memcpy(&m[2], p->auth.ploam_password, plen);
		xpon_ploamu_send_locked(p, false, m, 3U);
	}
}

static void xpon_ploamu_tx_ack_locked(struct airoha_xpon_dev *p, bool is_xg,
				      u8 dm_id, u8 seq_no, u8 xg_status,
				      const u8 *dm_raw)
{
	u8 m[48] = { 0 };

	if (is_xg) {
		m[0] = (p->onu_id >> 8) & 0x03;
		m[1] = p->onu_id & 0xff;
		m[2] = XPON_PLOAMU_MSG_ACKNOWLEDGE;
		m[3] = seq_no;
		m[4] = xg_status; /* Completion code: 0x00 = OK */
		m[5] = dm_id;
		xpon_ploamu_send_locked(p, true, m, 12U);
	} else {
		m[0] = p->onu_id & 0xff;
		m[1] = XPON_PLOAMU_MSG_ACKNOWLEDGE;
		m[2] = dm_id;
		if (dm_raw)
			memcpy(&m[3], &dm_raw[2], 9U);
		xpon_ploamu_send_locked(p, false, m, 3U);
	}
}

static void xpon_ploamu_tx_key_report_locked(struct airoha_xpon_dev *p,
					     bool is_xg, u8 seq_no, u8 key_idx)
{
	u32 key[4];
	u8 raw_key[16];
	u8 m[48] = { 0 };
	int i;

	get_random_bytes(key, sizeof(key));
	for (i = 0; i < 4; i++) {
		raw_key[i * 4 + 0] = (key[i] >> 24) & 0xff;
		raw_key[i * 4 + 1] = (key[i] >> 16) & 0xff;
		raw_key[i * 4 + 2] = (key[i] >> 8) & 0xff;
		raw_key[i * 4 + 3] = key[i] & 0xff;
	}

	if (is_xg) {
		u32 slot = (key_idx == 2U) ? 1U : 0U;
		u32 vld;

		for (i = 0; i < 4; i++)
			writel(key[i], p->xgpon + XPON_XG_AES_UC_IDX0_KEY0 +
				       slot * 0x10U + i * 4U);
		wmb();
		vld = readl(p->xgpon + XPON_XG_AES_KEY_VLD);
		vld |= slot ? XPON_XG_AES_UC_IDX1_VLD : XPON_XG_AES_UC_IDX0_VLD;
		writel(vld, p->xgpon + XPON_XG_AES_KEY_VLD);

		m[0] = (p->onu_id >> 8) & 0x03;
		m[1] = p->onu_id & 0xff;
		m[2] = XPON_PLOAMU_MSG_KEY_REPORT;
		m[3] = seq_no;
		m[4] = 0x00; /* Report_Type = New key */
		m[5] = slot ? 2U : 1U;
		m[6] = 0x00; /* Fragment_Number = 0 */
		memcpy(&m[8], raw_key, 16U);
		xpon_ploamu_send_locked(p, true, m, 12U);
	} else {
		for (i = 0; i < 4; i++)
			writel(key[i], p->gpon + XPON_GPON_AES_SHADOW_KEY0 + i * 4U);
		wmb();
		/* G.984.3 Encryption_Key (0x05) carries 128-bit key across frag 0 & 1 */
		m[0] = p->onu_id & 0xff;
		m[1] = XPON_PLOAMU_MSG_KEY_REPORT;
		m[2] = p->ploam_seq;
		m[3] = 0;
		memcpy(&m[4], &raw_key[0], 8U);
		xpon_ploamu_send_locked(p, false, m, 3U);

		m[3] = 1;
		memcpy(&m[4], &raw_key[8], 8U);
		xpon_ploamu_send_locked(p, false, m, 3U);
		p->ploam_seq++;
	}
}

static void xpon_handle_ploam(struct airoha_xpon_dev *p, bool is_xg)
{
	void __iomem *fifo = (is_xg ? p->xgpon + XPON_XG_PLOAMD_FIFO :
				      p->gpon + XPON_GPON_PLOAMD_FIFO);
	void __iomem *rdata = (is_xg ? p->xgpon + XPON_XG_PLOAMD_RDATA :
				       p->gpon + XPON_GPON_PLOAMD_RDATA);
	const u32 words = is_xg ? 13U : 3U;
	int msg;

	for (msg = 0; msg < 16; msg++) {
		u8 b[52];
		u32 status;
		u16 alloc_id = 0, assigned_onu = 0;
		u8 msg_id, seq = 0, type = 0;
		u32 i;

		status = readl(fifo);
		if ((status & XPON_PLOAMD_FIFO_USED_MASK) < words)
			break;
		for (i = 0; i < words; i++) {
			u32 w = readl(rdata);

			b[i * 4 + 0] = (w >> 24) & 0xff;
			b[i * 4 + 1] = (w >> 16) & 0xff;
			b[i * 4 + 2] = (w >> 8) & 0xff;
			b[i * 4 + 3] = w & 0xff;
		}

		if (is_xg) {
			u16 dst_onu = (((u16)b[0] << 8) | b[1]) & 0x03ffU;

			msg_id = b[2];
			seq = b[3];
			alloc_id = (((u16)b[4] << 8) | b[5]) & 0x3fffU;
			type = b[6];
			if (dst_onu != 0x03ffU && dst_onu != p->onu_id)
				continue;
		} else {
			u8 dst_onu = b[0];

			msg_id = b[1];
			alloc_id = ((u16)b[2] << 4) | ((b[3] >> 4) & 0x0f);
			type = b[4];
			if (dst_onu != 0xffU && dst_onu != (p->onu_id & 0xffU))
				continue;
		}
		switch (msg_id) {
		case XPON_PLOAM_MSG_OVERHEAD_PROFILE:
			if (p->line_state == 0) {
				if (xpon_has_serial(p)) {
					if (p->ploam_state < AIROHA_PLOAM_O3_SERIAL)
						p->ploam_state = AIROHA_PLOAM_O3_SERIAL;
					xpon_ploamu_tx_sn_locked(p, is_xg);
				} else if (p->ploam_state < AIROHA_PLOAM_O2_STANDBY) {
					p->ploam_state = AIROHA_PLOAM_O2_STANDBY;
				}
			}
			break;
		case XPON_PLOAM_MSG_ASSIGN_ONU_ID:
			if (is_xg) {
				if (xpon_has_serial(p) &&
				    memcmp(&b[6], p->auth.serial, 8) != 0)
					break;
				assigned_onu = (((u16)b[4] << 8) | b[5]) & 0x03ffU;
				writel(assigned_onu | XPON_XG_ONU_ID_VLD,
				       p->xgpon + XPON_XG_ONU_ID);
			} else {
				if (xpon_has_serial(p) &&
				    memcmp(&b[3], p->auth.serial, 8) != 0)
					break;
				assigned_onu = b[2];
				writel(assigned_onu | XPON_GPON_ONU_ID_VLD,
				       p->gpon + XPON_GPON_ONU_ID);
			}
			p->onu_id = assigned_onu;
			p->line_state = 1; /* O4 ranging */
			p->ploam_state = AIROHA_PLOAM_O4_RANGING;
			break;
		case XPON_PLOAM_MSG_REQ_REGISTRATION:
			xpon_ploamu_tx_reg_locked(p, is_xg, seq);
			break;
		case XPON_PLOAM_MSG_RANGING_TIME:
			if (p->line_state < 2)
				p->line_state = 2; /* O5 operational */
			p->ploam_state = AIROHA_PLOAM_O5_OPERATION;
			if (is_xg)
				xpon_ploamu_tx_ack_locked(p, true, msg_id, seq,
							  0x00, b);
			break;
		case XPON_PLOAM_MSG_ASSIGN_ALLOC_ID: {
			u8 ack_code = 0x00;
			u8 deassign_type = is_xg ? XPON_XG_PLOAM_ALLOC_DEASSIGN :
						   XPON_PLOAM_ALLOC_DEASSIGN;

			if (type == XPON_PLOAM_ALLOC_ASSIGN) {
				if (xpon_ploam_assign_locked(p, alloc_id)) {
					dev_warn(p->dev,
						 "Assign_Alloc-ID %u failed\n",
						 alloc_id);
					ack_code = 0x03; /* Busy/no resources */
				}
			} else if (type == deassign_type) {
				if (xpon_ploam_deassign_locked(p, alloc_id)) {
					dev_warn(p->dev,
						 "Deassign_Alloc-ID %u failed\n",
						 alloc_id);
					ack_code = 0x02; /* Parameter error */
				}
			}
			xpon_ploamu_tx_ack_locked(p, is_xg, msg_id, seq,
						  ack_code, b);
			break;
		}
		case XPON_PLOAM_MSG_ENC_PORT_ID:
		case XPON_PLOAM_MSG_CFG_PORT_ID:
		case XPON_PLOAM_MSG_KEY_SWITCH_TIME:
			/* G.984.3-only IDs; in G.987.3/G.9807.1 0x0e=Sleep_Allow, 0x13=Change_Power_Level. */
			if (!is_xg)
				xpon_ploamu_tx_ack_locked(p, false, msg_id, seq,
							  0x00, b);
			break;
		case XPON_PLOAM_MSG_KEY_CONTROL:
			/* In XG(S)-PON, b[4] == 0 requests a new key; skip confirm-existing (1). */
			if (is_xg && b[4] != 0)
				break;
			xpon_ploamu_tx_key_report_locked(p, is_xg, seq,
							 is_xg ? b[5] : 1U);
			break;
		case XPON_PLOAM_MSG_DISABLE_SN: {
			u8 ctrl = is_xg ? b[4] : b[2];
			const u8 *sn = is_xg ? &b[5] : &b[3];

			if (ctrl != 0xffU)
				break;
			if (xpon_has_serial(p) &&
			    memcmp(sn, p->auth.serial, 8) != 0)
				break;
			if (p->line_state == 2)
				xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN,
						   msg_id, 0);
			p->line_state = 0;
			p->ploam_state = AIROHA_PLOAM_O7_EMERGENCY;
			p->onu_id = 0;
			writel(0, is_xg ? (p->xgpon + XPON_XG_ONU_ID) :
					  (p->gpon + XPON_GPON_ONU_ID));
			break;
		}
		case XPON_PLOAM_MSG_DEACTIVATE_ONU:
			if (p->line_state == 2)
				xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN,
						   msg_id, 0);
			p->line_state = 0;
			p->ploam_state = AIROHA_PLOAM_O1_INITIAL;
			p->onu_id = 0;
			writel(0, is_xg ? (p->xgpon + XPON_XG_ONU_ID) :
					  (p->gpon + XPON_GPON_ONU_ID));
			break;
		default:
			break;
		}
	}
}

static void xpon_handle_epon(struct airoha_xpon_dev *p, u32 status)
{
	if (status & XPON_EPON_INT_DISCOVERY_GATE) {
		if (p->line_state == 0) {
			p->line_state = 1;
			p->ploam_state = AIROHA_EPON_LINK_REGISTERING;
		}
	}
	if (status & XPON_EPON_INT_LLID_MASK) {
		u32 llid = (status & XPON_EPON_INT_LLID_MASK) >> 1;
		int ch = -1, i;

		p->onu_id = (u16)llid;
		p->ploam_state = AIROHA_EPON_LINK_OPERATIONAL;
		p->epon_reopen_strikes = 0;
		p->epon_reopen_armed = false;
		p->epon_stall_since = 0;
		for (i = 0; i < 32; i++) {
			if (READ_ONCE(p->tconts[i].valid)) {
				ch = i;
				break;
			}
		}
		if (ch < 0) {
			memset(&p->tconts[0], 0, sizeof(p->tconts[0]));
			p->tconts[0].gem_or_llid = llid;
			p->tconts[0].pbit_override = 0xff;
			p->tconts[0].ani_tpid = 0x8100;
			WRITE_ONCE(p->tconts[0].valid, 1);
			smp_wmb();
			ch = 0;
		}
		if (p->line_state != 2) {
			p->line_state = 2;
			xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_UP, ch,
					   llid);
		}
	}
	if (status & XPON_EPON_INT_MPCP_TIMEOUT) {
		if (p->line_state == 2)
			xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN,
					   XPON_EPON_INT_MPCP_TIMEOUT, 0);
		p->onu_id = 0;
		p->line_state = 1;
		p->ploam_state = AIROHA_EPON_LINK_REGISTERING;
	}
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
				xpon_handle_ploam(p, false);
		}
		break;
	case AIROHA_PON_XGPON:
	case AIROHA_PON_XGSPON:
		st = readl(p->xgpon + XPON_XG_INT_STATUS);
		if (st) {
			u32 err_mask = READ_ONCE(xgpon_mbi_err_mask);

			handled = true;
			writel(st, p->xgpon + XPON_XG_INT_STATUS);
			if (err_mask && (st & err_mask))
				p->xg_mbi_overruns++;
			if (st & XPON_INT_PLOAMD_RECV)
				xpon_handle_ploam(p, true);
		}
		break;
	case AIROHA_PON_EPON_1G:
	case AIROHA_PON_10GEPON_ASY:
	case AIROHA_PON_10GEPON_SYM:
		st = readl(p->epon + XPON_EPON_INT_STATUS);
		if (st) {
			handled = true;
			writel(0xffffffffU, p->epon + XPON_EPON_INT_STATUS);
			xpon_handle_epon(p, st);
		}
		break;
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
	p->mode = mode;
	p->line_state = 0;
	p->onu_id = 0;
	p->ploam_state = (mode == AIROHA_PON_OFF || xpon_mode_is_epon(mode)) ?
			 AIROHA_PLOAM_OFF : AIROHA_PLOAM_O1_INITIAL;
	p->epon_reopen_strikes = 0;
	p->epon_reopen_armed = false;
	p->epon_stall_since = 0;
	p->xg_mbi_window_start = 0;
	p->xg_mbi_window_base = p->xg_mbi_overruns;
	cancel_delayed_work(&p->reopen_work);
	if (mode != AIROHA_PON_OFF) {
		ret = xpon_frontend_prepare(p, mode);
		if (ret && p->frontend) {
			dev_err(p->dev,
				"optical frontend prepare(%u) failed (%d); rolling back mode\n",
				mode, ret);
			atomic_set(&p->frontend_parked, 1);
			if (wan_changed)
				writel(old_wan_conf, p->scu + AIROHA_SCU_WAN_CONF_REG);
			if (phy_ops->set_mode)
				phy_ops->set_mode(old_mode);
			p->mode = old_mode;
			if (old_mode != AIROHA_PON_OFF)
				xpon_irq_program(p, old_mode, true);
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
		/* Release any stop bits left in the newly selected engine by a
		 * previous visit to that mode, program SN, then init GEM tbl. */
		xpon_mac_tx_clear_stop_unlocked(p);
		xpon_program_sn_unlocked(p);
		xpon_irq_program(p, mode, true);
		ret = xpon_gem_tbl_init_unlocked(p);
		if (ret)
			dev_warn(p->dev,
				 "GEM table init in mode %u failed (%d)\n",
				 mode, ret);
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
	u32 ch;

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
	for (ch = 0; ch < 32; ch++) {
		if (READ_ONCE(p->tconts[ch].valid) &&
		    READ_ONCE(p->tconts[ch].outer_vid) == vid) {
			*ch_out = ch;
			return &p->tconts[ch];
		}
	}
	if (READ_ONCE(p->tconts[0].valid)) {
		*ch_out = 0;
		return &p->tconts[0];
	}
	for (ch = 0; ch < 32; ch++) {
		if (READ_ONCE(p->tconts[ch].valid)) {
			*ch_out = ch;
			return &p->tconts[ch];
		}
	}
	return NULL;
}

static bool xpon_skb_is_omci(struct sk_buff *skb)
{
	__be16 buf;
	__be16 *proto;

	if (skb->protocol == htons(XPON_OMCI_ETHERTYPE))
		return true;
	if (skb->len < ETH_HLEN)
		return false;
	proto = skb_header_pointer(skb, ETH_ALEN * 2, sizeof(buf), &buf);
	return proto && *proto == htons(XPON_OMCI_ETHERTYPE);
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
	u32 ch = 0, vid;
	unsigned int len = skb->len;
	u16 gem;
	u8 qid;
	bool oam;
	int ret;

	if (!p || !p->bus || !p->bus->qdma1_tx_xpon)
		goto drop;

	oam = xpon_skb_is_omci(skb);
	vid = xpon_skb_vid(skb);
	t = xpon_find_tcont_locked_read(p, vid, oam, &ch);
	if (!t)
		goto drop;

	gem = oam && p->omci_gem_set ? p->omci_gem :
				       READ_ONCE(t->gem_or_llid);
	qid = READ_ONCE(t->default_qid) & 0x7;
	/*
	 * The host bus hook qdma1_tx_xpon() CONSUMES the skb on every path
	 * (frees it on error, keeps it in the TX ring on success).  From this
	 * call onward the skb must never be touched or freed again.
	 */
	ret = p->bus->qdma1_tx_xpon(skb, gem, (u8)ch, qid, oam, oam);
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
	stats->tx_packets = READ_ONCE(ndev->stats.tx_packets);
	stats->tx_bytes = READ_ONCE(ndev->stats.tx_bytes);
	stats->rx_packets = READ_ONCE(ndev->stats.rx_packets);
	stats->rx_bytes = READ_ONCE(ndev->stats.rx_bytes);
	stats->tx_dropped = READ_ONCE(ndev->stats.tx_dropped);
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

	if (!p || !p->netdev)
		return;
	WRITE_ONCE(p->netdev->stats.rx_packets,
		   READ_ONCE(p->netdev->stats.rx_packets) + 1);
	WRITE_ONCE(p->netdev->stats.rx_bytes,
		   READ_ONCE(p->netdev->stats.rx_bytes) + skb->len);
	(void)meta0;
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

static void xpon_reopen_work(struct work_struct *work)
{
	struct airoha_xpon_dev *p = container_of(to_delayed_work(work),
						 struct airoha_xpon_dev,
						 reopen_work);
	struct net_device *ndev;
	u32 mode, strikes;
	bool proceed;

	/* Never hold p->lock across rtnl_lock()/dev_close()/dev_open()/msleep()
	 * to avoid ABBA deadlock with threaded IRQ / synchronize_irq(). */
	mutex_lock(&p->reopen_lock);

	mutex_lock(&p->lock);
	p->epon_reopen_armed = false;
	proceed = xpon_epon_recovery_allowed_locked(p);
	ndev = p->netdev;
	mode = p->mode;
	if (proceed) {
		p->epon_reopen_strikes++;
		p->epon_reopen_count++;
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
		 "EPON recovery reopen strike %u (mode=%u netdev=%s)\n",
		 strikes, mode, ndev->name);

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

	if (strikes >= 3U && (strikes % 3U) == 0U)
		xpon_epon_cycle_frontend(p, mode);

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

static int xpon_xg_mbi_soft_reset_unlocked(struct airoha_xpon_dev *p)
{
	u32 active = 0, val;
	int ch, ret;

	ret = xpon_drain_begin_unlocked(p, &active);
	if (ret && ret != -ETIMEDOUT) {
		dev_warn(p->dev,
			 "XG MBI soft-reset drain failed (%d); aborting\n", ret);
		return ret;
	}

	/* Pulse XG MAC soft-reset (active-low) without touching SCU or PHY RX. */
	xpon_irq_program(p, p->mode, false);
	val = readl(p->xgpon + XPON_XG_SW_RST);
	writel(val & ~XPON_XG_SW_RST_N, p->xgpon + XPON_XG_SW_RST);
	wmb();
	udelay(10);
	writel(val | XPON_XG_SW_RST_N, p->xgpon + XPON_XG_SW_RST);
	wmb();
	udelay(10);

	ret = xpon_gem_tbl_init_unlocked(p);
	if (ret)
		dev_warn(p->dev, "XG MBI soft-reset GEM init failed (%d)\n", ret);

	xpon_program_sn_unlocked(p);
	if (p->onu_id)
		writel((p->onu_id & 0x03ffU) | XPON_XG_ONU_ID_VLD,
		       p->xgpon + XPON_XG_ONU_ID);

	for (ch = 0; ch < 32; ch++) {
		u16 alloc, gem;

		if (!(active & BIT(ch)))
			continue;
		gem = READ_ONCE(p->tconts[ch].gem_or_llid);
		alloc = READ_ONCE(p->tconts[ch].alloc_id) ?: gem;
		xpon_tcont_hw_write_unlocked(p, ch, alloc, gem, true);
	}

	xpon_irq_program(p, p->mode, true);
	xpon_drain_finish_unlocked(p, active);
	p->xg_mbi_resets++;
	p->xg_mbi_last_reset = jiffies;
	return 0;
}

static void xpon_xg_mbi_monitor_locked(struct airoha_xpon_dev *p)
{
	unsigned long now = jiffies;
	u64 delta;

	if (!READ_ONCE(xgpon_mbi_recovery) ||
	    !xpon_mode_is_xg(p->mode) ||
	    p->ploam_state != AIROHA_PLOAM_O5_OPERATION ||
	    atomic_read(&p->tx_disable_state) != 0) {
		p->xg_mbi_window_start = 0;
		p->xg_mbi_window_base = p->xg_mbi_overruns;
		return;
	}

	if (!p->xg_mbi_window_start) {
		p->xg_mbi_window_start = now;
		p->xg_mbi_window_base = p->xg_mbi_overruns;
		return;
	}

	if (!time_after_eq(now, p->xg_mbi_window_start + XPON_XG_MBI_WINDOW_JIFFIES))
		return;

	delta = p->xg_mbi_overruns - p->xg_mbi_window_base;
	p->xg_mbi_window_start = now;
	p->xg_mbi_window_base = p->xg_mbi_overruns;

	if (delta < XPON_XG_MBI_OVERRUN_THRESHOLD)
		return;

	if (p->xg_mbi_last_reset &&
	    time_before(now, p->xg_mbi_last_reset + XPON_XG_MBI_COOLDOWN_JIFFIES))
		return;

	dev_warn(p->dev,
		 "XG(S)-PON O5 RX MBI overrun storm (%llu over >=5s); executing bounded MAC epoch soft-reset\n",
		 delta);
	xpon_xg_mbi_soft_reset_unlocked(p);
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
		if (!xpon_bosa_telemetry(p, &bt))
			los = bt.rx_power_uw < 2U;
		p->los_active = los;
		xpon_update_leds_locked(p);

		if (xpon_mode_is_epon(p->mode)) {
			if (xpon_epon_recovery_allowed_locked(p)) {
				if (!p->epon_stall_since)
					p->epon_stall_since = jiffies;
				if (!p->epon_reopen_armed) {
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

static ssize_t tx_timeouts_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%lld\n", (long long)atomic64_read(&p->tx_timeouts));
}

static ssize_t recovery_status_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	struct airoha_xpon_dev *p = dev_get_drvdata(dev);
	ssize_t n;

	mutex_lock(&p->lock);
	n = sysfs_emit(buf,
		       "mode=%u line_state=%u ploam_state=%u onu_id=%u tx_disable=%d parked=%d "
		       "epon_recovery=%d epon_reopens=%u epon_strikes=%u epon_fe_resets=%u "
		       "xg_mbi_recovery=%d xg_mbi_overruns=%llu xg_mbi_resets=%u tx_timeouts=%lld\n",
		       p->mode, p->line_state, p->ploam_state, p->onu_id,
		       atomic_read(&p->tx_disable_state),
		       atomic_read(&p->frontend_parked),
		       READ_ONCE(epon_recovery) ? 1 : 0,
		       p->epon_reopen_count, p->epon_reopen_strikes,
		       p->epon_fe_reset_count,
		       READ_ONCE(xgpon_mbi_recovery) ? 1 : 0,
		       p->xg_mbi_overruns, p->xg_mbi_resets,
		       (long long)atomic64_read(&p->tx_timeouts));
	mutex_unlock(&p->lock);
	return n;
}

static DEVICE_ATTR_RO(ploam_state);
static DEVICE_ATTR_RO(epon_reopen_count);
static DEVICE_ATTR_RO(epon_reopen_strikes);
static DEVICE_ATTR_RO(epon_fe_reset_count);
static DEVICE_ATTR_RO(xgpon_mbi_overruns);
static DEVICE_ATTR_RO(xgpon_mbi_resets);
static DEVICE_ATTR_RO(tx_timeouts);
static DEVICE_ATTR_RO(recovery_status);

static struct attribute *xpon_recovery_attrs[] = {
	&dev_attr_ploam_state.attr,
	&dev_attr_epon_reopen_count.attr,
	&dev_attr_epon_reopen_strikes.attr,
	&dev_attr_epon_fe_reset_count.attr,
	&dev_attr_xgpon_mbi_overruns.attr,
	&dev_attr_xgpon_mbi_resets.attr,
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

	ret = devm_request_threaded_irq(dev, p->irq, NULL, xpon_irq_thread_fn,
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
