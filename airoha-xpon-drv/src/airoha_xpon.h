/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kmod-airoha-xpon -- module-local state and cross-file API.
 */
#ifndef AIROHA_XPON_H
#define AIROHA_XPON_H

#include <linux/types.h>
#include <linux/netdevice.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <linux/rcupdate.h>
#include <linux/spinlock.h>
#include <linux/platform_device.h>
#include <linux/leds.h>

#include "airoha_soc_map.h"
#include "airoha_hw_extra.h"
#include "airoha_qdma_hw.h"
#include "airoha_xpon_contract.h"
#include "airoha_netlink_uapi.h"
#include "airoha_ppe_export.h"
#include "airoha_soc_bus_export.h"
#include "airoha_bosa.h"
#include "airoha_xpon_regs.h"

struct airoha_xpon_tcont {
	u8 valid;
	bool from_dt;
	u16 alloc_id;
	u16 gem_or_llid;
	u16 outer_vid;
	u8 default_qid;
	u8 pbit_override;
	u16 ani_tpid;
};

struct airoha_pon_frontend;

struct airoha_xpon_dev {
	struct device *dev;
	struct net_device *netdev;
	void __iomem *mac_base;	/* 0x1fb60000, 0x8000 */
	void __iomem *gpon;	/* mac_base + 0x4000 */
	void __iomem *xgpon;	/* mac_base + 0x5000 */
	void __iomem *epon;	/* mac_base + 0x6000 */
	void __iomem *qdma1;	/* 0x1fb56000, 0x2000 */
	void __iomem *scu;	/* 0x1fb00000, 0x1000 */
	int irq;
	struct mutex lock;
	enum airoha_pon_mode mode;
	u32 line_state;
	u32 ploam_state;
	u16 onu_id;
	u8 ploam_seq;
	struct airoha_xpon_tcont tconts[32];
	u8 omci_channel;
	u16 omci_gem;
	bool omci_gem_set;
	u32 active_key_slot;
	u32 last_event;
	u32 drain_reg_off;	/* XG stop register actually used */
	bool ops_registered;
	struct airoha_xpon_dp_ops dp_ops;
	const struct airoha_soc_bus_export *bus;
	struct airoha_pon_frontend *frontend;
	bool rx_registered;
	struct led_trigger *led_online;
	struct led_trigger *led_reg;
	struct led_trigger *led_los;
	struct delayed_work recover_work;
	bool los_active;
	struct {
		char loid[AIROHA_NL_MAX_LOID_LEN + 1];
		char password[AIROHA_NL_MAX_PASSWORD_LEN + 1];
		u8 serial[AIROHA_NL_SERIAL_NUMBER_LEN];
		u32 reg_id;
		char vendor[AIROHA_NL_MAX_VENDOR_LEN + 1];
		bool valid;
	} auth;
};

struct airoha_xpon_netdev_priv {
	struct airoha_xpon_dev *xpon;
};

struct airoha_xpon_state_snapshot {
	u32 mode;
	u32 line_state;
	u32 ploam_state;
	u32 supported_modes;
	char netdev[IFNAMSIZ];
};

struct airoha_xpon_auth_snapshot {
	char loid[AIROHA_NL_MAX_LOID_LEN + 1];
	char password[AIROHA_NL_MAX_PASSWORD_LEN + 1];
	u8 serial[AIROHA_NL_SERIAL_NUMBER_LEN];
	u32 reg_id;
	char vendor[AIROHA_NL_MAX_VENDOR_LEN + 1];
	u8 valid;
};

struct airoha_xpon_tcont_snapshot {
	u32 channel;
	u32 gem_or_llid;
	u32 outer_vid;
	u8 valid;
};

struct airoha_xpon_stats_snapshot {
	u64 tx_packets;
	u64 tx_bytes;
	u64 rx_packets;
	u64 rx_bytes;
};

/* xpon_main.c */
struct airoha_xpon_dev *airoha_xpon_dev_acquire(void);
void airoha_xpon_dev_release(void);
int xpon_set_mode(struct airoha_xpon_dev *p, u32 mode);
int xpon_auth_set(struct airoha_xpon_dev *p, const char *loid,
		  const char *password, const u8 *serial, size_t serial_len,
		  u32 reg_id, const char *vendor);
int xpon_auth_get(struct airoha_xpon_dev *p, struct airoha_xpon_auth_snapshot *out);
int xpon_state_get(struct airoha_xpon_dev *p, struct airoha_xpon_state_snapshot *out);
int xpon_tconts_get(struct airoha_xpon_dev *p, struct airoha_xpon_tcont_snapshot *out);
int xpon_stats_get(struct airoha_xpon_dev *p, struct airoha_xpon_stats_snapshot *out);
int xpon_key_rotate(struct airoha_xpon_dev *p, u32 requested_slot, u32 *new_slot);
int xpon_bosa_telemetry(struct airoha_xpon_dev *p, struct airoha_bosa_telemetry *out);
int xpon_bosa_set_tx_disable(struct airoha_xpon_dev *p, bool disable);
int xpon_tcont_bind(struct airoha_xpon_dev *p, u8 ch, u16 alloc_id,
		    u16 gem_or_llid, u16 outer_vid, bool valid);
int xpon_omci_gem_set(struct airoha_xpon_dev *p, u16 gem);

/* xpon_tcont.c -- all *_unlocked helpers expect p->lock to be held. */
int xpon_tcont_retire_unlocked(struct airoha_xpon_dev *p, u8 ch, bool remove);
int xpon_tcont_hw_write_unlocked(struct airoha_xpon_dev *p, u32 ch,
				 u16 alloc_id, u16 gem, bool valid);
int xpon_drain_begin_unlocked(struct airoha_xpon_dev *p, u32 *active_mask);
int xpon_drain_finish_unlocked(struct airoha_xpon_dev *p, u32 active_mask);
int xpon_mac_tx_stop_unlocked(struct airoha_xpon_dev *p);
void xpon_mac_tx_clear_stop_mode_unlocked(struct airoha_xpon_dev *p, u32 mode);
void xpon_mac_tx_clear_stop_unlocked(struct airoha_xpon_dev *p);
int xpon_ppe_evict_once(u8 ch, u32 *evicted);
int xpon_gem_tbl_init_unlocked(struct airoha_xpon_dev *p);

/* xpon_netlink.c */
int xpon_netlink_register(void);
void xpon_netlink_unregister(void);
void xpon_netlink_event(struct airoha_xpon_dev *p, u32 event, u32 object,
			u32 value);

#endif /* AIROHA_XPON_H */
