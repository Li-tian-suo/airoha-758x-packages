/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

#include "airoha_soc_map.h"
#include "airoha_foe_hw.h"
#include "airoha_ifc_hw.h"
#include "airoha_qdma_hw.h"
#include "airoha_npu_mbox.h"
#include "airoha_xpon_contract.h"
#include "airoha_hw_extra.h"
#include "airoha_netlink_uapi.h"
#include "airoha_ifc_tcam_hw.h"
#include "airoha_ppe_hw_extra.h"
#include "airoha_xpon_regs.h"
#include "airoha_bosa_hw.h"
#include "airoha_eip93_hw.h"
#include "airoha_pon_phy_hw.h"

_Static_assert(sizeof(struct airoha_foe_entry) == 80, "FOE entry size");
_Static_assert(offsetof(struct airoha_foe_ipv4_hnapt, info_blk2) == 0x10, "IPv4 iblk2");
_Static_assert(offsetof(struct airoha_foe_ipv4_hnapt, etype) == 0x2e, "IPv4 etype");
_Static_assert(offsetof(struct airoha_foe_l2_bridge, info_blk2) == 0x2c, "L2 iblk2");
_Static_assert(offsetof(struct airoha_foe_l2_bridge, etype) == 0x32, "L2 etype");
_Static_assert(offsetof(struct airoha_foe_ipv6_5t, info_blk2) == 0x2c, "IPv6 iblk2");
_Static_assert(offsetof(struct airoha_foe_ipv6_5t, etype) == 0x32, "IPv6 etype");

_Static_assert(AIROHA_QDMA0_LAN_BASE == 0x1fb54000UL, "QDMA0 LAN base");
_Static_assert(AIROHA_QDMA1_WAN_BASE == 0x1fb56000UL, "QDMA1 WAN base");
_Static_assert(AIROHA_QDMA_QUEUE_CLOSE_REG(0) == 0x00a0U, "QDMA close CH0");
_Static_assert(AIROHA_QDMA_QUEUE_CLOSE_REG(3) == 0x00a0U, "QDMA close CH3");
_Static_assert(AIROHA_QDMA_QUEUE_CLOSE_REG(4) == 0x00a4U, "QDMA close CH4");
_Static_assert(AIROHA_QDMA_QUEUE_CLOSE_REG(31) == 0x00bcU, "QDMA close CH31");
_Static_assert(AIROHA_QDMA_PSE_BUF_USAGE_CFG == 0x1028U, "QDMA buffer usage");
_Static_assert(AIROHA_QDMA_PSE_BUF_USAGE_CFG1 == 0x10d0U, "QDMA buffer usage 1");
_Static_assert(AIROHA_QDMA_HWFWD_LOW_THRH == 256U, "QDMA low watermark");
_Static_assert(AIROHA_PSE_PORT_Q_USE_STA2_REG == 0x0158U, "PSE Port2 IQ status");

_Static_assert(sizeof(struct airoha_fe_rx_msg) == 16, "FE RX metadata size");
_Static_assert(sizeof(struct airoha_qdma_desc) == 32, "QDMA descriptor size");
_Static_assert(sizeof(struct airoha_qdma_tx_msg) == 8, "QDMA TX msg size");
_Static_assert(sizeof(struct airoha_npu_mbox_slot) == 256, "NPU mbox slot size");
_Static_assert(sizeof(struct airoha_nl_event) > 0, "NL event struct non-empty");
_Static_assert(AIROHA_NL_IFC_VIP_SLOTS + AIROHA_NL_TCAM_SPARE_SLOTS == AIROHA_NL_IFC_SLOTS,
	       "IFC slot count invariant");
_Static_assert(AIROHA_FE_IFC_UDF_PAIR_REG(15) < AIROHA_FE_IFC_CNT_ID_REG(0),
	       "IFC UDF pair regs must not overlap CNT_ID regs");
_Static_assert(AIROHA_QDMA_LMGR_FREE_DSCP_CNT == 0x10f0U, "QDMA free DSCP offset");
_Static_assert(XPON_XG_SW_RST_N == (1U << 0), "XG SW_RST active-low bit");
_Static_assert(XPON_XG_GPIDX_TBL_INIT == 0x0260U, "XG GPIDX init reg");
_Static_assert(XPON_XG_MIB_TBL_CONFIG == 0x0504U, "XG MIB cfg reg");
_Static_assert(AIROHA_GPON_MAC_DRAIN_REG == 0x1fb64160UL, "GPON drain register");
_Static_assert(AIROHA_XGPON_MAC_DRAIN_REG == 0x1fb65004UL, "XG-PON drain register");
_Static_assert(AIROHA_EPON_MAC_GLB_CFG_REG == 0x1fb66000UL, "EPON control register");
_Static_assert(AIROHA_EPON_MAC_GLB_STS1_REG == 0x1fb66008UL, "EPON status register");
_Static_assert(AIROHA_AN7581_PON_ANA_BASE == 0x1fa8a000UL, "AN7581 PON ANA");
_Static_assert(AIROHA_AN7581_PON_PMA_BASE == 0x1fa8b000UL, "AN7581 PON PMA");
_Static_assert(AIROHA_AN7583_PON_ANA_BASE == 0x1fa8f000UL, "AN7583 PON ANA");
_Static_assert(AIROHA_AN7583_PON_PMA_BASE == 0x1fa8e000UL, "AN7583 PON PMA");
_Static_assert(AIROHA_PPE_TB_ENTRY_SIZE_80B == 0U, "PPE 80B entry encoding must be 0");
_Static_assert(AIROHA_QDMA_DBG_CNTR_CFG(0) == 0x0400U, "QDMA dbg cntr");
_Static_assert(AIROHA_QDMA_EGRESS_TRTCM_CFG == 0x1010U, "QDMA egress TRTCM");
_Static_assert(AIROHA_QDMA_TXQ_CNGST_CFG == 0x10a0U, "QDMA txq cngst");
_Static_assert(AIROHA_QDMA_EGRESS_RATE_CFG == 0x11c0U, "QDMA egress rate");
_Static_assert(AIROHA_GPON_MAC_TX_DONE_BITS == ((1U << 9) | (1U << 31)), "GPON TX done");
_Static_assert(AIROHA_EPON_MAC_TX_DONE_BITS == ((1U << 26) | (1U << 28)), "EPON TX done");
_Static_assert(AIROHA_XGPON_TX_DONE_BITS == ((1U << 15) | (1U << 31)), "XGPON TX done");

int main(void)
{
	printf("[PASS] Unified FOE Entry size        = %zu B (expected 80 B)\n",
	       sizeof(struct airoha_foe_entry));
	printf("[PASS] IPv4 HNAPT iblk2/qmap/etype   = 0x%02zx / 0x%02zx / 0x%02zx\n",
	       offsetof(struct airoha_foe_ipv4_hnapt, info_blk2),
	       offsetof(struct airoha_foe_ipv4_hnapt, qmap),
	       offsetof(struct airoha_foe_ipv4_hnapt, etype));
	printf("[PASS] L2 Bridge  qmap/iblk2/etype   = 0x%02zx / 0x%02zx / 0x%02zx\n",
	       offsetof(struct airoha_foe_l2_bridge, qmap),
	       offsetof(struct airoha_foe_l2_bridge, info_blk2),
	       offsetof(struct airoha_foe_l2_bridge, etype));
	printf("[PASS] IPv6 5T    qmap/iblk2/etype   = 0x%02zx / 0x%02zx / 0x%02zx\n",
	       offsetof(struct airoha_foe_ipv6_5t, qmap),
	       offsetof(struct airoha_foe_ipv6_5t, info_blk2),
	       offsetof(struct airoha_foe_ipv6_5t, etype));
	printf("[PASS] IFC FE RX Metadata size       = %zu B (expected 16 B)\n",
	       sizeof(struct airoha_fe_rx_msg));
	printf("[PASS] QDMA 32B Descriptor & 8B Msg  = %zu B / %zu B\n",
	       sizeof(struct airoha_qdma_desc), sizeof(struct airoha_qdma_tx_msg));
	printf("[PASS] NPU 256B Aligned Mailbox Slot = %zu B\n",
	       sizeof(struct airoha_npu_mbox_slot));

	/* Functional guard checks. */
	if (airoha_pon_phy_dig_offset_valid(0x000) ||
	    airoha_pon_phy_dig_offset_valid(0x0fc) ||
	    !airoha_pon_phy_dig_offset_valid(0x100) ||
	    !airoha_pon_phy_dig_offset_valid(0x1ffc) ||
	    airoha_pon_phy_dig_offset_valid(0x2000)) {
		fprintf(stderr, "[FAIL] PON PHY offset guard\n");
		return 1;
	}
	if (airoha_wan_sel_allows_gpon(0x00U) != 1 ||
	    airoha_wan_sel_allows_xgspon(0x0aU) != 1 ||
	    airoha_wan_sel_allows_epon(0x07U) != 1 ||
	    airoha_wan_sel_allows_pon(0x10U) != 0) {
		fprintf(stderr, "[FAIL] WAN selector guard\n");
		return 1;
	}
	printf("[PASS] WAN selector and PON PHY hole guards\n");
	printf("[PASS] Generic Netlink ABI event size = %zu B\n",
	       sizeof(struct airoha_nl_event));
	printf("[PASS] IFC slot invariant            = %u VIP + %u user = %u\n",
	       AIROHA_NL_IFC_VIP_SLOTS, AIROHA_NL_TCAM_SPARE_SLOTS,
	       AIROHA_NL_IFC_SLOTS);
	return 0;
}