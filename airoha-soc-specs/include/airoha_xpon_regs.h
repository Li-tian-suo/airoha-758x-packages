/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Module-local verified register definitions for the Airoha 10G xPON MAC.
 *
 * The vendor SDK maps the whole 0x1fb60000 block and places the three MAC
 * engines at fixed offsets (private/xpon_10g/inc/gpon/gpon_reg.h:51 and
 * epon/epon_reg.h:42 both ioremap 0x1fb60000):
 *   GPON block  = 0x1fb64000 (base + 0x4000)
 *   XG(S) block = 0x1fb65000 (base + 0x5000)
 *   EPON block  = 0x1fb66000 (base + 0x6000)
 * Offsets below are relative to the corresponding MAC block pointer.
 *
 * GPON:
 *   private/xpon_1g/inc/gpon/gpon_mac_reg_c_header_en7521.h
 *     struct layout lines 2407-2482; field definitions lines 235-665,
 *     1080-1125; interrupt bit positions lines 2724-... (ploamd bit0,
 *     ploamu bit1, aes_key_switch_done bit7).
 * XG(S):
 *   private/xpon_10g/inc/gpon/xgpon_mac_reg_c_header.h
 *     struct layout lines 3995-4100; TCONT/GEM fields lines 1185-1332;
 *     AES/PLOAM fields lines 960-1050, 1490-1547; interrupt bits lines
 *     4656-4681.
 * EPON:
 *   private/xpon_10g/inc/epon/xepon_mac_c_header_en7581.h
 *     struct layout lines 3944-3951; e_glb_cfg bits lines 55-130;
 *     e_glb_sts1 bits lines 4657-4661; e_int_status bits lines 4666-4695.
 *
 * [Note for lead] The shared airoha_hw_extra.h reports the EPON stop-done
 * status at base+0x0004 with bits 28/30.  The EN7581 header above puts
 * e_glb_cfg2 at 0x6004 and e_glb_sts1 at 0x6008, with txmbi/txmpi stop
 * status at bits 26/28.  The SDK-verified EN7581 locations are used here.
 */
#ifndef AIROHA_XPON_REGS_H
#define AIROHA_XPON_REGS_H
#ifndef __KERNEL__
#ifndef BIT
#define BIT(x) (1U << (x))
#endif
#endif

/* ---- MBI/MPI stop bits (GPON 0x4160 and XG(S) 0x5004 differ on MBI_TX_STOP_DONE!) ---- */
#define XPON_MBI_RX_STOP		BIT(0)
#define XPON_MBI_TX_STOP		BIT(8)
#define XPON_GPON_MBI_TX_STOP_DONE	BIT(9)  /* gpon_mac_reg_c_header_en7521.h REG_G_MBI_MPI_STOP */
#define XPON_MBI_RX_STOP_DONE		BIT(14)
#define XPON_XG_MBI_TX_STOP_DONE	BIT(15) /* xgpon_mac_reg_c_header.h MBI_MPI_STOP */
#define XPON_MBI_TX_STOP_DONE		XPON_XG_MBI_TX_STOP_DONE
#define XPON_MPI_RX_STOP		BIT(16)
#define XPON_MPI_TX_STOP		BIT(24)
#define XPON_MPI_RX_STOP_DONE		BIT(30)
#define XPON_MPI_TX_STOP_DONE		BIT(31)
#define XPON_MAC_TX_STOP_BITS		(XPON_MBI_TX_STOP | XPON_MPI_TX_STOP)
#define XPON_GPON_MAC_TX_DONE_BITS	(XPON_GPON_MBI_TX_STOP_DONE | XPON_MPI_TX_STOP_DONE)
#define XPON_XG_MAC_TX_DONE_BITS	(XPON_XG_MBI_TX_STOP_DONE | XPON_MPI_TX_STOP_DONE)
#define XPON_MAC_TX_DONE_BITS		XPON_XG_MAC_TX_DONE_BITS

/* ---- PLOAM FIFO / interrupt bits, shared layout by offset ---- */
#define XPON_PLOAMD_FIFO_USED_MASK	0xffU
#define XPON_INT_PLOAMD_RECV		BIT(0)
#define XPON_INT_PLOAMU_SEND		BIT(1)
#define XPON_INT_AES_KEY_SWITCH_DONE	BIT(7)

/* ---- GPON engine ---- */
#define XPON_GPON_ONU_ID		0x0000U
#define XPON_GPON_GLB_CFG		0x0004U
#define XPON_GPON_INT_STATUS		0x0008U
#define XPON_GPON_INT_ENABLE		0x000CU
#define XPON_GPON_TCONT_TABLE		0x0020U /* 8 regs, two 16-bit slots each */
#define XPON_GPON_GEM_PORT_CFG		0x0040U
#define XPON_GPON_GEM_PORT_STS		0x0044U
#define XPON_GPON_OMCI_ID		0x0048U
#define XPON_GPON_GEM_TBL_INIT		0x004CU
#define XPON_GPON_PLOAMU_FIFO		0x0050U
#define XPON_GPON_PLOAMU_WDATA		0x0054U
#define XPON_GPON_PLOAMD_FIFO		0x0058U
#define XPON_GPON_PLOAMD_RDATA		0x005CU
#define XPON_GPON_AES_CFG		0x0060U
#define XPON_GPON_AES_ACTIVE_KEY0	0x0064U
#define XPON_GPON_AES_SHADOW_KEY0	0x0074U
#define XPON_GPON_AES_KEY_SWITCH	0x0084U
#define XPON_GPON_MBI_MPI_STOP		0x0160U /* AIROHA_GPON_MAC_DRAIN_REG */
#define XPON_GPON_VENDOR_ID		0x00B0U
#define XPON_GPON_VS_SN			0x00B4U
#define XPON_GPON_TCONT_16_31_CFG	0x0180U
#define XPON_GPON_TCONT_16_31_STS	0x0184U

#define XPON_GPON_TCONT_ID_MASK		0x0fffU
#define XPON_GPON_TCONT_VLD		BIT(15)
#define XPON_GPON_TCONT16_CMD		BIT(31)
#define XPON_GPON_TCONT16_VLD		BIT(27)
#define XPON_GPON_TCONT16_IDX_SHIFT	16
#define XPON_GPON_TCONT16_STS_DONE	BIT(31)
#define XPON_GPON_TCONT16_STS_VLD	BIT(16)
#define XPON_GPON_GEM_ID_MASK		0x0fffU
#define XPON_GPON_GEM_VLD		BIT(16)
#define XPON_GPON_GEM_ENC		BIT(17)
#define XPON_GPON_GEM_CMD		BIT(31)
#define XPON_GPON_GEM_STS_VLD		BIT(0)
#define XPON_GPON_GEM_STS_ENC		BIT(1)
#define XPON_GPON_GEM_STS_DONE		BIT(31)
#define XPON_GPON_GEM_TBL_START		BIT(0)
#define XPON_GPON_GEM_TBL_DONE		BIT(8)

/* ---- XG-PON / XGS-PON engine ---- */
#define XPON_XG_SW_RST			0x0000U
/* Bit 0 is active-low (sw_rst_n): 1 = released, 0 = held in reset. */
#define XPON_XG_SW_RST_N		BIT(0)
#define XPON_XG_SW_RST_EN		XPON_XG_SW_RST_N
#define XPON_XG_MBI_MPI_STOP_V2		0x0004U
#define XPON_XG_VENDOR_ID		0x000CU
#define XPON_XG_VS_SN			0x0010U
#define XPON_XG_ONU_ID			0x0014U
#define XPON_XG_INT_ENABLE		0x0040U
#define XPON_XG_INT_STATUS		0x0044U
#define XPON_XG_AES_KEY_CTRL		0x0200U
#define XPON_XG_AES_KEY_VLD		0x0204U
#define XPON_XG_AES_UC_IDX0_KEY0	0x0210U
#define XPON_XG_AES_UC_IDX1_KEY0	0x0220U
#define XPON_XG_AES_BC_IDX0_KEY0	0x0230U
#define XPON_XG_AES_BC_IDX1_KEY0	0x0240U
#define XPON_XG_TCONT_CFG		0x0250U
#define XPON_XG_TCONT_STS		0x0254U
#define XPON_XG_GPIDX_TBL_INIT		0x0260U
#define XPON_XG_GEM_TBL_INIT		0x0270U
#define XPON_XG_GEM_PORT_CFG		0x0274U
#define XPON_XG_GEM_PORT_STS		0x0278U
#define XPON_XG_PLOAMU_FIFO		0x0300U
#define XPON_XG_PLOAMU_WDATA		0x0304U
#define XPON_XG_PLOAMD_FIFO		0x0308U
#define XPON_XG_PLOAMD_RDATA		0x030CU
#define XPON_XG_MIB_TBL_CONFIG		0x0504U
#define XPON_XG_TBL_INIT_START		BIT(0)
#define XPON_XG_TBL_INIT_DONE		BIT(8)

#define XPON_XG_AES_KEY_IDX		BIT(0)
#define XPON_XG_AES_KEY_VALID		BIT(31)
#define XPON_XG_AES_UC_IDX0_VLD		BIT(0)
#define XPON_XG_AES_UC_IDX1_VLD		BIT(1)
#define XPON_XG_AES_BC_IDX0_VLD		BIT(2)
#define XPON_XG_AES_BC_IDX1_VLD		BIT(3)
#define XPON_XG_TCONT_ID_MASK		0x3fffU
#define XPON_XG_TCONT_VLD		BIT(16)
#define XPON_XG_TCONT_INDEX_SHIFT	20
#define XPON_XG_TCONT_CMD		BIT(31)
#define XPON_XG_TCONT_STS_DONE		BIT(31)
#define XPON_XG_TCONT_STS_VLD		BIT(16)
#define XPON_XG_GEM_ID_MASK		0xffffU
#define XPON_XG_GEM_ENC			BIT(16)
#define XPON_XG_GEM_TYPE		BIT(17)
#define XPON_XG_GEM_VLD			BIT(18)
#define XPON_XG_GEM_CMD			BIT(31)
#define XPON_XG_GEM_STS_VLD		BIT(0)
#define XPON_XG_GEM_STS_DONE		BIT(31)
#define XPON_XG_GEM_TBL_START		BIT(0)
#define XPON_XG_GEM_TBL_DONE		BIT(8)

/* ---- EPON / 10G-EPON engine (EN7581 layout) ---- */
#define XPON_EPON_GLB_CFG		0x0000U
#define XPON_EPON_GLB_CFG2		0x0004U
#define XPON_EPON_GLB_STS1		0x0008U
#define XPON_EPON_GLB_STS2		0x000CU
#define XPON_EPON_INT_STATUS		0x0010U
#define XPON_EPON_INT_EN		0x0014U
#define XPON_EPON_TXMBI_STOP		BIT(8)
#define XPON_EPON_RXMBI_STOP		BIT(9)
#define XPON_EPON_TXMPI_STOP		BIT(12)
#define XPON_EPON_RXMPI_STOP		BIT(13)
/* AN7581 e_glb_sts1 fields: txmbi_stop_sts bit 26, txmpi_stop_sts bit 28. */
#define XPON_EPON_TXMBI_STOP_DONE	BIT(26)
#define XPON_EPON_TXMPI_STOP_DONE	BIT(28)
#define XPON_EPON_TX_STOP_BITS		(XPON_EPON_TXMBI_STOP | XPON_EPON_TXMPI_STOP)
#define XPON_EPON_TX_DONE_BITS		(XPON_EPON_TXMBI_STOP_DONE | XPON_EPON_TXMPI_STOP_DONE)
#define XPON_EPON_INT_DISCOVERY_GATE	BIT(0)
#define XPON_EPON_INT_LLID_MASK		(0xffU << 1)
#define XPON_EPON_INT_MPCP_TIMEOUT	BIT(14)

/* ---- PLOAM message id / alloc-id type (SDK gpon_ploam_raw.h) ---- */
#define XPON_PLOAM_MSG_ASSIGN_ONU_ID	0x03
#define XPON_PLOAM_MSG_DEACTIVATE_ONU	0x05
#define XPON_PLOAM_MSG_DISABLE_SN	0x06
#define XPON_PLOAM_MSG_ASSIGN_ALLOC_ID	0x0a
#define XPON_PLOAM_ALLOC_ASSIGN		0x01
#define XPON_PLOAM_ALLOC_DEASSIGN	0xff

/* OMCI frames are not Ethernet-encapsulated on the PON; user space uses
 * this reserved EtherType on the ponX raw socket to request the OMCI GEM
 * with the OAM + nodrop flags (see README DT/ABI notes). */
#define XPON_OMCI_ETHERTYPE		0x88e5

#endif /* AIROHA_XPON_REGS_H */
