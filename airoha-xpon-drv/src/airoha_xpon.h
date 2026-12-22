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
#include <linux/atomic.h>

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

/* Normalized p->ploam_state values:
 *   GPON / XG(S)-PON: ITU-T G.984/G.987/G.9807 O1..O7 (0 = off/uninitialized).
 *   EPON / 10G-EPON:  0 = offline, 3 = discovery/registering, 5 = registered.
 */
enum airoha_xpon_ploam_state {
	AIROHA_PLOAM_OFF = 0,
	AIROHA_PLOAM_O1_INITIAL = 1,
	AIROHA_PLOAM_O2_STANDBY = 2,
	AIROHA_PLOAM_O3_SERIAL = 3,
	AIROHA_PLOAM_O4_RANGING = 4,
	AIROHA_PLOAM_O5_OPERATION = 5,
	AIROHA_PLOAM_O6_POPUP = 6,
	AIROHA_PLOAM_O7_EMERGENCY = 7,
};

#define AIROHA_EPON_LINK_OFFLINE	0U
#define AIROHA_EPON_LINK_REGISTERING	3U
#define AIROHA_EPON_LINK_OPERATIONAL	5U

struct airoha_pon_frontend;

struct airoha_xpon_hw_mib {
	bool primed;
	u64 tx_ok_pkts_base, tx_ok_pkts_last;
	u64 tx_ok_bytes_base, tx_ok_bytes_last;
	u64 rx_ok_pkts_base, rx_ok_pkts_last;
	u64 rx_ok_bytes_base, rx_ok_bytes_last;
	u64 tx_drops;
	u64 rx_drops;
	u64 rx_errors;
	u64 rx_over_errors;
	u64 rx_crc_errors;
	u64 rx_multicast;
	u32 prev_tx_drops;
	u32 prev_rx_drops;
	u32 prev_rx_errors;
	u32 prev_rx_over_errors;
	u32 prev_rx_crc_errors;
	u32 prev_rx_multicast;
};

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
	spinlock_t mib_lock;
	struct airoha_xpon_hw_mib hw_mib;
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
	struct delayed_work reopen_work;
	struct mutex reopen_lock;	/* never held while holding p->lock */
	atomic_t reopen_holding;
	atomic_t tx_disable_state;	/* 1 = laser TX disabled (safe default) */
	atomic_t frontend_parked;	/* 1 = optical frontend unprepared/parked */
	atomic64_t tx_timeouts;
	bool epon_admin_up;
	bool epon_reopen_armed;
	bool epon_force_reinit;
	bool epon_burst_wedge;
	u32 epon_reopen_strikes;
	u32 epon_reopen_count;
	u32 epon_fe_reset_count;
	u32 epon_burst_wedge_recoveries;
	unsigned long epon_stall_since;
	/* EPON / 10G-EPON MPCP discovery & hard-IRQ handoff state */
	atomic_t epon_irq_pending;
	atomic_t epon_irq2_pending;
	atomic_t epon_exc_pending;
	atomic_t epon_reg_state;	/* 0=unreg, 1=registering, 2=registered */
	atomic_t epon_nack_active;
	atomic_t epon_unanswered_reqs;
	atomic64_t epon_disc_gates;
	atomic64_t epon_reg_reqs;
	u64 epon_reg_acks;
	u64 epon_dereg_cnt;
	u64 epon_nack_cnt;
	u64 epon_mpcp_tmo_cnt;
	u16 epon_sync_time;
	u8 epon_disc_retry;
	unsigned long epon_nack_until;
	/* EPON / 10G-EPON registered-state MAC error & FIFO wedge monitor */
	u64 epon_mac_errs;
	u64 epon_fifo_overruns;
	u64 epon_window_base;
	unsigned long epon_window_start;
	unsigned long epon_last_mac_reset;
	u32 epon_mac_resets;
	u32 epon_wedge_consec_fails;
	u32 epon_int_err_latched;
	u32 epon_int2_err_latched;
	u32 epon_exc_latched;
	u32 epon_last_int2_err;
	bool epon_err_seen;
	u64 epon_wedge_err_base;
	u64 epon_wedge_rx_base;
	unsigned long epon_wedge_since;
	unsigned long epon_healthy_since;
	/* XG(S)-PON activation, EqD, and hardware/AES-CMAC key-exchange state */
	u32 xg_eqd;
	u32 xg_pon_tag0;
	u32 xg_pon_tag1;
	bool xg_profile_ready;
	bool xg_keys_ready;
	u8 xg_key_state;		/* 0=idle, 1=wait_confirm, 2=active */
	u8 xg_pending_key_idx;		/* 1 or 2 */
	u8 xg_active_key_idx;		/* 1 or 2 */
	u8 xg_data_keys[2][16];
	u8 xg_enc_data_key[16];
	u8 xg_confirm_digest[16];
	u64 xg_ploamd_ok;
	u64 xg_ploamd_rej;
	u64 xg_sn_req_cnt;
	u64 xg_sn_sent_cnt;
	u64 xg_rng_req_cnt;
	u64 xg_reg_sent_cnt;
	u64 xg_key_ctrl_cnt;
	u64 xg_key_rpt_cnt;
	/* XG(S)-PON O5 RX MBI overrun storm & wedge monitor */
	u64 xg_mbi_overruns;
	u64 xg_mbi_window_base;
	unsigned long xg_mbi_window_start;
	unsigned long xg_mbi_last_reset;
	u32 xg_mbi_resets;
	u32 xg_mbi_reranges;
	u32 xg_mbi_consec_fails;
	u32 xg_tx_resyncs;
	unsigned long xg_last_tx_resync;
	u64 xg_mac_err_count;
	u32 xg_fifo_err_latched;
	u32 xg_last_fifo_err;
	bool xg_fifo_err_masked;
	u32 xg_fifo_err_storms;
	bool xg_mbi_overrun_seen;
	u64 xg_mbi_stall_overrun_base;
	u64 xg_mbi_stall_rx_base;
	unsigned long xg_mbi_stall_since;
	unsigned long xg_mbi_healthy_since;
	bool los_active;
	u8 factory_serial[AIROHA_NL_SERIAL_NUMBER_LEN];
	u8 factory_mac[ETH_ALEN];
	bool factory_mac_valid;
	struct {
		char loid[AIROHA_NL_MAX_LOID_LEN + 1];
		char password[AIROHA_NL_MAX_PASSWORD_LEN + 1];
		u8 ploam_password[AIROHA_NL_PLOAM_PASSWORD_LEN];
		u8 ploam_password_len;
		u8 reg_id_bytes[AIROHA_NL_REG_ID_LEN];
		u8 reg_id_len;
		u8 serial[AIROHA_NL_SERIAL_NUMBER_LEN];
		u32 reg_id;
		char vendor[AIROHA_NL_MAX_VENDOR_LEN + 1];
		u8 onu_mac[ETH_ALEN];
		bool onu_mac_override;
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

struct airoha_xpon_auth_update {
	const char *loid;
	const char *password;
	const u8 *ploam_password;
	size_t ploam_password_len;
	bool have_ploam_password;
	const u8 *reg_id_bytes;
	size_t reg_id_len;
	bool have_reg_id_bytes;
	const u8 *serial;
	size_t serial_len;
	bool have_serial;
	u32 reg_id;
	bool have_reg_id;
	const char *vendor;
	const u8 *onu_mac;
	bool have_onu_mac;
};

struct airoha_xpon_auth_snapshot {
	char loid[AIROHA_NL_MAX_LOID_LEN + 1];
	char password[AIROHA_NL_MAX_PASSWORD_LEN + 1];
	u8 ploam_password[AIROHA_NL_PLOAM_PASSWORD_LEN];
	u8 ploam_password_len;
	u8 reg_id_bytes[AIROHA_NL_REG_ID_LEN];
	u8 reg_id_len;
	u8 serial[AIROHA_NL_SERIAL_NUMBER_LEN];
	u32 reg_id;
	char vendor[AIROHA_NL_MAX_VENDOR_LEN + 1];
	u8 onu_mac[ETH_ALEN];
	u8 factory_mac[ETH_ALEN];
	u8 onu_mac_override;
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
int xpon_auth_set(struct airoha_xpon_dev *p,
		  const struct airoha_xpon_auth_update *upd);
int xpon_auth_get(struct airoha_xpon_dev *p, struct airoha_xpon_auth_snapshot *out);
int xpon_state_get(struct airoha_xpon_dev *p, struct airoha_xpon_state_snapshot *out);
int xpon_tconts_get(struct airoha_xpon_dev *p, struct airoha_xpon_tcont_snapshot *out);
int xpon_stats_get(struct airoha_xpon_dev *p, struct airoha_xpon_stats_snapshot *out);
int xpon_key_rotate(struct airoha_xpon_dev *p, u32 requested_slot, u32 *new_slot);
int xpon_bosa_telemetry(struct airoha_xpon_dev *p, struct airoha_bosa_telemetry *out);
int xpon_bosa_telemetry_01uw(struct airoha_xpon_dev *p,
			     struct airoha_bosa_telemetry *out,
			     u32 *tx_power_01uw, u32 *rx_power_01uw);
int xpon_bosa_set_tx_disable(struct airoha_xpon_dev *p, bool disable);
int xpon_tcont_bind(struct airoha_xpon_dev *p, u8 ch, u16 alloc_id,
		    u16 gem_or_llid, u16 outer_vid, bool valid);
int xpon_omci_gem_set(struct airoha_xpon_dev *p, u16 gem);

/* xpon_tcont.c -- all *_unlocked helpers expect p->lock to be held. */
int xpon_tcont_retire_unlocked(struct airoha_xpon_dev *p, u8 ch, bool remove);
int xpon_tcont_hw_write_unlocked(struct airoha_xpon_dev *p, u32 ch,
				 u16 alloc_id, u16 gem, bool valid);
int xpon_gpon_write_gem_unlocked(struct airoha_xpon_dev *p, u16 gem_id,
				 bool valid, bool encrypted);
int xpon_xg_write_tcont_unlocked(struct airoha_xpon_dev *p, u32 ch,
				 u16 alloc_id, bool valid);
int xpon_xg_write_gem_unlocked(struct airoha_xpon_dev *p, u16 gem_id,
			       bool valid, bool unicast);
int xpon_drain_begin_unlocked(struct airoha_xpon_dev *p, u32 *active_mask);
int xpon_drain_finish_unlocked(struct airoha_xpon_dev *p, u32 active_mask);
int xpon_mac_tx_stop_unlocked(struct airoha_xpon_dev *p);
void xpon_mac_tx_clear_stop_mode_unlocked(struct airoha_xpon_dev *p, u32 mode);
void xpon_mac_tx_clear_stop_unlocked(struct airoha_xpon_dev *p);
int xpon_ppe_evict_once(u8 ch, u32 *evicted);
int xpon_gem_tbl_init_unlocked(struct airoha_xpon_dev *p);

/* xpon_xgpon.c -- clean-room XG-PON / XGS-PON activation, PLOAM & crypto. */
void xpon_xg_set_onu_state_unlocked(struct airoha_xpon_dev *p, u32 hw_state);
void xpon_xg_program_identity_unlocked(struct airoha_xpon_dev *p);
void xpon_xg_reset_data_keys_unlocked(struct airoha_xpon_dev *p);
int xpon_xg_program_activation_keys_unlocked(struct airoha_xpon_dev *p);
int xpon_xg_install_omci_msk_unlocked(struct airoha_xpon_dev *p,
				      const u8 key[16]);
void xpon_xg_mac_init_unlocked(struct airoha_xpon_dev *p, u32 mode);
void xpon_xg_handle_ploamd_unlocked(struct airoha_xpon_dev *p);

/* xpon_netlink.c */
int xpon_netlink_register(void);
void xpon_netlink_unregister(void);
void xpon_netlink_event(struct airoha_xpon_dev *p, u32 event, u32 object,
			u32 value);

#endif /* AIROHA_XPON_H */
