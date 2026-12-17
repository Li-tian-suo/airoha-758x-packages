/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Clean-room Non-Coherent DMA Mailbox ABI between ARMv8 Linux Host and
 * 6/8-Hart RISC-V 32-bit OpenNPU Microkernel.
 */
#ifndef AIROHA_NPU_MBOX_H
#define AIROHA_NPU_MBOX_H

#include <stdint.h>

#define AIROHA_NPU_MAX_HARTS            8U
#define AIROHA_NPU_MAX_FUNCS            8U
#define AIROHA_NPU_MBOX2HOST_IDX        8U
#define AIROHA_NPU_MBOX_SLOT_ALIGN      256U /* Mandatory cache-line safe alignment */
#define AIROHA_NPU_READY_MAGIC          0x4F4E5055U /* "ONPU" in CR_NPU_MIB13 */

/* Offsets from AIROHA_NPU_CLUSTER_BASE (0x1ec06000 on NPUv2) */
#define AIROHA_NPU_BOOT_TRIGGER_REG     0x000U /* Bit 0: Cold boot Hart0; Bit 1: Reboot masked harts */
#define AIROHA_NPU_BOOT_CONFIG_REG      0x004U /* Bits[7:0]: Enable mask; Bits[15:8]: Reboot mask */
#define AIROHA_NPU_BOOT_BASE_REG(h)     (0x020U + ((uint32_t)(h) << 2))

/* Offsets from AIROHA_NPU_MBOX_BASE (0x1ec0c000) */
#define AIROHA_NPU_MBOX_INTR_STS        0x000U /* Bits[7:0]: Host->Hart0..7; Bit 8: NPU->Host */
#define AIROHA_NPU_MBOX_INT_MASK0       0x004U
#define AIROHA_NPU_MBOX_INT_MASK8       0x024U
#define AIROHA_NPU_MBQ_CTRL0(q)         (0x030U + ((uint32_t)(q) << 4)) /* PhysAddr (q=0..7) or CoreID (q=8) */
#define AIROHA_NPU_MBQ_CTRL1(q)         (0x034U + ((uint32_t)(q) << 4)) /* Byte Length */
#define AIROHA_NPU_MBQ_CTRL2(q)         (0x038U + ((uint32_t)(q) << 4)) /* Kick Sequence (+1 triggers IRQ) */
#define AIROHA_NPU_MBQ_CTRL3(q)         (0x03cU + ((uint32_t)(q) << 4)) /* union airoha_npu_mbox_arg */
#define AIROHA_NPU_MIB_REG(n)           (0x140U + ((uint32_t)(n) << 2)) /* n = 0..31 */

/* Dedicated MIB Register Contracts */
#define AIROHA_NPU_MIB_WDOG_STATUS      8U
#define AIROHA_NPU_MIB_READY_MAGIC      13U
#define AIROHA_NPU_MIB_HUNG_CORE_MASK   19U
#define AIROHA_NPU_MIB_UART_MUTE        21U /* Non-zero mutes RV32 direct UART0 prints */

enum airoha_npu_func_id {
    AIROHA_MFUNC_WIFI   = 0, /* Eagle/Kite WED & RRO offload */
    AIROHA_MFUNC_TUNNEL = 1, /* VXLAN / SRv6 / MAP-T via PSE Port 6 */
    AIROHA_MFUNC_NOTIFY = 2, /* System & Hart lifecycle control */
    AIROHA_MFUNC_DBA    = 3, /* xPON T-CONT DBA queue monitor */
    AIROHA_MFUNC_TR471  = 4, /* Wire-speed UDP TR-471 speedtest */
    AIROHA_MFUNC_M2U    = 5, /* Clean-room 0-CPU IPTV Multicast-to-Unicast */
    AIROHA_MFUNC_SQM    = 6, /* Clean-room RV32 FQ-CoDel shaper */
};

union airoha_npu_mbox_arg {
    struct {
        uint16_t block_mode  : 1;
        uint16_t done_bit    : 1;
        uint16_t ret_status  : 3;
        uint16_t static_buff : 1;
        uint16_t reserved    : 6;
        uint16_t func_id     : 4;
    } bits;
    uint16_t raw;
};

/* 256-Byte Aligned Static Mailbox Slot (Shared via Coherent/Explicitly-Synced DMA) */
struct airoha_npu_mbox_slot {
    uint32_t cmd_opcode;
    uint32_t seq_cookie;
    uint32_t status_code;
    uint32_t payload_bytes;
    uint8_t  payload[240];
} __attribute__((aligned(256)));

_Static_assert(sizeof(union airoha_npu_mbox_arg)   == 2,   "mbox_arg must be 16-bit");
_Static_assert(sizeof(struct airoha_npu_mbox_slot) == 256, "mbox_slot must be 256B aligned");

#endif /* AIROHA_NPU_MBOX_H */
