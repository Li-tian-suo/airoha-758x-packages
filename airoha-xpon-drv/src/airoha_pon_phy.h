/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kmod-airoha-pon-phy -- module-local interface and verified PON PHY
 * register definitions.
 *
 * All offsets below were re-derived from the read-only SDK header
 * private/xpon_phy_10g/inc/en7581_reg.h (line numbers cited per group).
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

struct airoha_pon_phy_ops {
	struct module *owner;
	int (*set_mode)(enum airoha_pon_mode mode);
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
	struct mutex lock;
	struct delayed_work work;
	enum airoha_pon_mode mode;
	enum airoha_pon_phy_state state;
	bool synced;
	bool los;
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

#endif /* AIROHA_PON_PHY_H */
