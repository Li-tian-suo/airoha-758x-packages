/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kmod-airoha-pon-phy -- module-local interface and verified PON PHY
 * register definitions.
 *
 * Digital registers live in the 8 KiB window at AIROHA_PON_PHY_BASE
 * (0x1faf0000); every access goes through airoha_pon_phy_dig_offset_valid()
 * from the shared airoha_hw_extra.h, which rejects the 0x000..0x0fc hole.
 */
#ifndef AIROHA_PON_PHY_H
#define AIROHA_PON_PHY_H

#include <linux/types.h>
#include <linux/io.h>
#include <linux/workqueue.h>
#include <linux/mutex.h>

#include "airoha_hw_extra.h"
#include "airoha_xpon_contract.h"

#include "airoha_pon_phy_hw.h"

struct airoha_pon_phy_soc {
	const char *name;
	unsigned long pon_ana_base;
	unsigned long pon_pma_base;
	unsigned long xfi_ana_base;
	unsigned long xfi_pma_base;
	bool has_xfi;
	bool has_758x_pma_pll;
};

enum airoha_pon_phy_state {
	AIROHA_PON_PHY_STATE_OFF = 0,
	AIROHA_PON_PHY_STATE_SYNC_HUNT,
	AIROHA_PON_PHY_STATE_SYNCED,
	AIROHA_PON_PHY_STATE_BURST_CAL,
	AIROHA_PON_PHY_STATE_READY,
	AIROHA_PON_PHY_STATE_ERROR,
};

struct airoha_pon_phy_status {
	enum airoha_pon_mode mode;
	enum airoha_pon_phy_state state;
	bool synced;
	bool los;
	u32 sync_retries;
	u32 round_trip_delay;
	u32 burst_adjust;
	u32 burst_cycles;
	s32 last_error;
};

struct airoha_pon_phy_link_cfg {
	u32 gepon_xpon_setting;
	u32 xgpon_sfp_valid_level;
	u32 xepon_sfp_status;
	u32 pma_xpon_setting0;
	u32 pma_xpon_setting1;
};

struct airoha_pon_phy_xg_profile {
	u8 index;		/* 0..3 */
	u8 delim_len;		/* 0..8 */
	u8 pream_len;		/* 0..8 */
	u8 repeat;
	bool fec_en;
	u32 pream[2];
	u32 delim[2];
};

struct airoha_pon_phy_ops {
	struct module *owner;
	int (*set_mode)(enum airoha_pon_mode mode);
	int (*set_link_config)(const struct airoha_pon_phy_link_cfg *cfg);
	int (*set_xg_profile)(const struct airoha_pon_phy_xg_profile *prof);
	int (*set_gpon_overhead)(u32 preamble, u32 delimiter, u32 ext_preamble);
	bool (*is_xg_phya_ready)(void);
	int (*start_sync)(enum airoha_pon_mode mode);
	int (*burst_calibrate)(enum airoha_pon_mode mode);
	int (*get_status)(struct airoha_pon_phy_status *st);
};

const struct airoha_pon_phy_ops *airoha_pon_phy_get_ops(void);

/* Internal state shared between pon_phy.c and pon_phy_sync.c. */
struct airoha_pon_phy_regop {
	u32 off;
	u32 mask;
	u32 val;
};

struct airoha_pon_phy {
	struct device *dev;
	const struct airoha_pon_phy_soc *soc;
	void __iomem *dig;
	void __iomem *pon_ana;
	void __iomem *pon_pma;
	void __iomem *xfi_ana;
	void __iomem *xfi_pma;
	void __iomem *scu;
	void __iomem *chip_scu;
	struct mutex lock;
	struct delayed_work work;
	enum airoha_pon_mode mode;
	enum airoha_pon_phy_state state;
	struct airoha_pon_phy_link_cfg link_cfg;
	bool link_cfg_valid;
	bool synced;
	bool los;
	u32 pdidr;
	u32 pma_leq_gain;
	u32 pma_leq_peaking;
	u32 pma_eye_fom;
	u32 pma_recal_cnt;
	unsigned long last_recal_jiffies;
	u32 sync_retries;
	u32 burst_attempts;
	u32 round_trip_last;
	u32 round_trip_delay;
	u32 burst_adjust;
	u32 burst_cycles;
	s32 last_error;
};

int airoha_pon_phy_dig_read(struct airoha_pon_phy *p, u32 off, u32 *val);
int airoha_pon_phy_dig_write(struct airoha_pon_phy *p, u32 off, u32 mask, u32 val);
int airoha_pon_phy_run_table(struct airoha_pon_phy *p,
			     const struct airoha_pon_phy_regop *tbl, size_t n);
void airoha_pon_phy_sync_work(struct work_struct *work);
void airoha_pon_phy_sync_arm(struct airoha_pon_phy *p);
bool airoha_pon_phy_mode_is_xg(enum airoha_pon_mode mode);
bool airoha_pon_phy_mode_is_xepon(enum airoha_pon_mode mode);
int airoha_pon_phy_read_sync(struct airoha_pon_phy *p, bool *synced, bool *los);
int airoha_pon_phy_burst_step(struct airoha_pon_phy *p, bool *done);
int airoha_pon_phy_pma_bringup(struct airoha_pon_phy *p,
			       enum airoha_pon_mode mode);
int airoha_pon_phy_pma_recal(struct airoha_pon_phy *p,
			     enum airoha_pon_mode mode);

#endif /* AIROHA_PON_PHY_H */
