/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Minimal, read-only Airoha SoC bus hand-off exported by the thin Linux
 * mainline host patch.  Out-of-tree drivers obtain this handle instead of
 * reaching into struct airoha_eth or duplicating MMIO mappings.
 */
#ifndef AIROHA_SOC_BUS_EXPORT_H
#define AIROHA_SOC_BUS_EXPORT_H

#include <linux/types.h>
#include <linux/device.h>
#include <linux/skbuff.h>
#include <linux/rcupdate.h>
#include <linux/errno.h>

#include "airoha_xpon_contract.h"
#include "airoha_wfo_contract.h"

#define AIROHA_SOC_BUS_HAS_WFO_STUB 1

#define AIROHA_SOC_BUS_ABI_VERSION 0x20261217U

struct airoha_soc_bus_export {
	u32 abi_version;
	u32 sizeof_bus;

	void __iomem *fe_base;
	void __iomem *qdma0_base;
	void __iomem *qdma1_base;
	struct device *dma_dev;

	/*
	 * QDMA1 (WAN/PON) transmit hook.  The hook attaches the 8-byte
	 * airoha_qdma_tx_msg built from the arguments and returns 0 on queueing
	 * or a negative errno. It CONSUMES the skb on every path: the skb stays
	 * owned by the host TX ring after success and is freed by the hook on
	 * error, so the caller must not free or dereference it afterwards.
	 * nodrop must be set for OMCI, PLOAM, MPCP, OAM, PPPoE discovery/LCP,
	 * ARP/ND and DHCP control traffic.
	 */
	int (*qdma1_tx_xpon)(struct sk_buff *skb, u16 gem_or_llid, u8 tcont,
			     u8 qid, bool oam, bool nodrop);

	/*
	 * Optional xPON receive observer.  The host driver invokes the
	 * callback after the packet is dequeued but before it is handed to the
	 * network stack.  The callback must not sleep and must not consume the
	 * skb.  The opaque context is returned on unregister.
	 */
	int (*qdma1_rx_register)(void (*cb)(struct sk_buff *skb, u32 meta0,
					    u32 meta1, void *ctx), void *ctx);
	void (*qdma1_rx_unregister)(void *ctx);

	/* PPE tc/flowtable setup delegate, WAN/GDM2 MAC programming & full SRAM+DRAM T-CONT eviction. */
	int (*ppe_setup_tc)(struct net_device *netdev, int type,
			    void *type_data);
	int (*set_xpon_mac_addr)(const uint8_t *addr);
	int (*ppe_evict_tcont)(u8 tcont_channel, u32 *evicted);

	/* RCU-protected xPON dataplane table. Read via airoha_get_xpon_dp_ops(). */
	struct airoha_xpon_dp_ops __rcu *xpon_dp_ops;

	/* RCU-protected WFO dataplane stub. Read via airoha_get_wfo_dp_ops(). */
	struct airoha_wfo_dp_ops __rcu *wfo_dp_ops;
};

#if IS_ENABLED(CONFIG_AIROHA_SOC_BUS_EXPORT) || defined(AIROHA_SOC_BUS_INTERNAL)

const struct airoha_soc_bus_export *airoha_soc_bus_get(void);
void airoha_soc_bus_put(const struct airoha_soc_bus_export *bus);

int airoha_register_xpon_dp_ops(struct airoha_xpon_dp_ops *ops);
void airoha_unregister_xpon_dp_ops(struct airoha_xpon_dp_ops *ops);
struct airoha_xpon_dp_ops *airoha_get_xpon_dp_ops(void);

int airoha_register_wfo_dp_ops(struct airoha_wfo_dp_ops *ops);
void airoha_unregister_wfo_dp_ops(struct airoha_wfo_dp_ops *ops);
struct airoha_wfo_dp_ops *airoha_get_wfo_dp_ops(void);

#else

static inline const struct airoha_soc_bus_export *airoha_soc_bus_get(void)
{
	return NULL;
}

static inline void airoha_soc_bus_put(const struct airoha_soc_bus_export *bus)
{
	(void)bus;
}

static inline int airoha_register_xpon_dp_ops(struct airoha_xpon_dp_ops *ops)
{
	(void)ops;
	return -ENODEV;
}

static inline void airoha_unregister_xpon_dp_ops(struct airoha_xpon_dp_ops *ops)
{
	(void)ops;
}

static inline struct airoha_xpon_dp_ops *airoha_get_xpon_dp_ops(void)
{
	return NULL;
}

static inline int airoha_register_wfo_dp_ops(struct airoha_wfo_dp_ops *ops)
{
	(void)ops;
	return -ENODEV;
}

static inline void airoha_unregister_wfo_dp_ops(struct airoha_wfo_dp_ops *ops)
{
	(void)ops;
}

static inline struct airoha_wfo_dp_ops *airoha_get_wfo_dp_ops(void)
{
	return NULL;
}

#endif

#endif /* AIROHA_SOC_BUS_EXPORT_H */