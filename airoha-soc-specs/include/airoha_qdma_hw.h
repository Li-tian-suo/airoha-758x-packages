/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Clean-room QDMA0 (LAN 0x1fb54000) & QDMA1 (WAN 0x1fb56000) CSR offsets,
 * HW_FWD LMGR anti-starvation watermarks, and 32-byte DMA Ring Descriptor.
 */
#ifndef AIROHA_QDMA_HW_H
#define AIROHA_QDMA_HW_H

#include <stdint.h>

/* QDMA CSR Offsets */
#define AIROHA_QDMA_INFO                0x0000U
#define AIROHA_QDMA_GLB_CFG             0x0004U
#define AIROHA_QDMA_HWFWD_DSCP_BASE     0x0010U
#define AIROHA_QDMA_HWFWD_BUFF_BASE     0x0014U
#define AIROHA_QDMA_HWFWD_DSCP_CFG      0x0018U
#define AIROHA_QDMA_INT_STATUS1         0x0020U
#define AIROHA_QDMA_INT_STATUS2         0x0024U
#define AIROHA_QDMA_IRQ2_BASE           0x0048U
#define AIROHA_QDMA_IRQ2_CFG            0x004cU
#define AIROHA_QDMA_IRQ_BASE            0x0050U
#define AIROHA_QDMA_IRQ_CFG             0x0054U
#define AIROHA_QDMA_IRQ_CLEAR_LEN       0x0058U
#define AIROHA_QDMA_IRQ_STATUS          0x005cU
#define AIROHA_QDMA_IRQ_PTIME           0x0060U
#define AIROHA_QDMA_INGRESS_TRTCM_CFG   0x0070U
#define AIROHA_QDMA_PSE_BUF_USAGE_CFG   0x0090U
#define AIROHA_QDMA_PSE_BUF_USAGE_CFG1  0x0094U
#define AIROHA_QDMA_LMGR_FREE_DSCP_CNT  0x00f0U
#define AIROHA_QDMA_LMGR_INIT_CFG       0x1000U
#define AIROHA_QDMA_INGRESS_WRED_CFG    0x1090U
#define AIROHA_QDMA_EGRESS_RATE_CFG     0x11c0U

/* GLB_CFG bits */
#define AIROHA_QDMA_GLB_TX_DMA_EN       (1U << 0)
#define AIROHA_QDMA_GLB_TX_DMA_BUSY     (1U << 1)
#define AIROHA_QDMA_GLB_RX_DMA_EN       (1U << 2)
#define AIROHA_QDMA_GLB_RX_DMA_BUSY     (1U << 3)

/* Mandatory Anti-Starvation Watermarks for 16K HWFWD Pool (Fixes 10G->PON dropouts) */
#define AIROHA_QDMA_HWFWD_DSCP_16K      16384U
#define AIROHA_QDMA_HWFWD_LOW_THRH      256U
#define AIROHA_QDMA_BUFF_TOTAL_MAX      0x3999U
#define AIROHA_QDMA_BUFF_TOTAL_MIN      0x2e00U
#define AIROHA_QDMA_BUFF_PER_CHNL_MAX   0x1000U /* Cap single channel to 25% of pool */
#define AIROHA_QDMA_BUFF_PER_QUEUE_MAX  0x0800U
#define AIROHA_QDMA_VIP_RX_RING_IDX     15U     /* Dedicated non-drop ring for OMCI/MPCP/LCP */

/* 8-Byte TX Descriptor Message for Ethernet & xPON (GPON/XGS-PON/10G-EPON) */
struct airoha_qdma_tx_msg {
    /* Word 0 */
    uint32_t queue       : 3;  /* Egress QoS Queue 0..7 */
    uint32_t channel     : 5;  /* PON: T-CONT slot 0..31; LAN: Switch channel */
    uint32_t oam         : 1;  /* 1 = PLOAM / OMCI / MPCP OAM control cell */
    uint32_t ptp         : 1;
    uint32_t resv0       : 2;
    uint32_t gem_or_llid : 12; /* 12-bit GPON/XGS-PON GEM Port ID or EPON LLID */
    uint32_t dei         : 1;
    uint32_t tse         : 1;
    uint32_t tsid        : 5;
    uint32_t ico         : 1;  /* IPv4 checksum offload */
    /* Word 1 */
    uint32_t uco         : 1;  /* UDP checksum offload */
    uint32_t tco         : 1;  /* TCP checksum offload */
    uint32_t tso         : 1;  /* TCP Segmentation Offload */
    uint32_t fast        : 1;
    uint32_t fport       : 4;  /* Target PSE Port (e.g. AIROHA_FP_GDMA2 = 2) */
    uint32_t mtr_grp     : 7;
    uint32_t acnt_grp    : 11;
    uint32_t nodrop      : 1;  /* 1 = VIP control packet, bypass tail-drop/WRED */
    uint32_t resv1       : 5;
};

/* 32-Byte Unified QDMA Ring Descriptor (supports 16B RX Msg & 8B TX Msg) */
struct airoha_qdma_desc {
    uint32_t rsv0;
    struct {
        uint32_t ctx_ring : 1;
        uint32_t ctx_idx  : 15;
        uint32_t pkt_len  : 14;
        uint32_t more     : 1; /* Scatter-gather continuation */
        uint32_t done     : 1; /* 1 = Owned by CPU / DMA completed */
    } ctrl;
    uint32_t pkt_phys_addr;
    uint32_t next_idx;
    union {
        struct airoha_qdma_tx_msg tx_msg;
        uint32_t                  msg_words[4];
    };
};

_Static_assert(sizeof(struct airoha_qdma_tx_msg) == 8,  "QDMA TX msg must be 8B");
_Static_assert(sizeof(struct airoha_qdma_desc)   == 32, "QDMA descriptor must be 32B");

#endif /* AIROHA_QDMA_HW_H */
