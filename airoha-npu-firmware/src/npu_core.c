/* SPDX-License-Identifier: MIT OR GPL-2.0-only */
/*
 * Clean-room OpenNPU Multi-Hart Bare-Metal Microkernel Skeleton
 * Zero chip-stepping whitelist reboot; cache-safe 256B Mailbox RPC.
 */
#include <stdint.h>
#include "airoha_soc_map.h"
#include "airoha_npu_mbox.h"

#if defined(SOC_AN7552)
#define ACTIVE_HARTS 2U
#elif defined(SOC_AN7583)
#define ACTIVE_HARTS 6U
#else
#define ACTIVE_HARTS 8U
#endif

struct npu_shared_state {
    volatile uint32_t hart_heartbeat[AIROHA_NPU_MAX_HARTS];
    volatile uint32_t chip_family;
    volatile uint32_t chip_rev;
    volatile uint32_t mbox_rx_cnt[AIROHA_NPU_MAX_HARTS];
} __attribute__((aligned(64)));

static struct npu_shared_state g_shared __attribute__((section(".shared_dsram")));

static inline uint32_t mmio_r32(uintptr_t addr)
{
    return *(volatile uint32_t *)addr;
}

static inline void mmio_w32(uintptr_t addr, uint32_t val)
{
    *(volatile uint32_t *)addr = val;
}

/* Respect host CR_NPU_MIB21 mute flag before touching UART0 */
static void npu_uart_putc(char c)
{
    if (mmio_r32(AIROHA_NPU_MBOX_BASE + AIROHA_NPU_MIB_REG(AIROHA_NPU_MIB_UART_MUTE)) != 0U)
        return;
    while ((mmio_r32(AIROHA_UART0_BASE + 0x14U) & (1U << 5)) == 0U) { }
    mmio_w32(AIROHA_UART0_BASE + 0x00U, (uint32_t)(uint8_t)c);
}

static void npu_uart_puts(const char *s)
{
    while (*s) {
        if (*s == '\n')
            npu_uart_putc('\r');
        npu_uart_putc(*s++);
    }
}

void npu_poll_mailbox(uint32_t hart_id)
{
    uintptr_t mbox_base = AIROHA_NPU_MBOX_BASE;
    uint32_t intr = mmio_r32(mbox_base + AIROHA_NPU_MBOX_INTR_STS);
    if ((intr & (1U << hart_id)) == 0U)
        return;

    /* Clear interrupt bit */
    mmio_w32(mbox_base + AIROHA_NPU_MBOX_INTR_STS, (1U << hart_id));

    uint32_t paddr = mmio_r32(mbox_base + AIROHA_NPU_MBQ_CTRL0(hart_id));
    uint16_t len   = (uint16_t)mmio_r32(mbox_base + AIROHA_NPU_MBQ_CTRL1(hart_id));
    union airoha_npu_mbox_arg arg;
    arg.raw = (uint16_t)mmio_r32(mbox_base + AIROHA_NPU_MBQ_CTRL3(hart_id));

    __asm__ volatile ("fence r, rw" ::: "memory");
    (void)paddr;
    (void)len;

    g_shared.mbox_rx_cnt[hart_id]++;

    /* Signal completion back to ARMv8 Host */
    __asm__ volatile ("fence rw, io" ::: "memory");
    arg.bits.ret_status = 1U;
    arg.bits.done_bit   = 1U;
    mmio_w32(mbox_base + AIROHA_NPU_MBQ_CTRL3(hart_id), arg.raw);
}

void npu_hart_main(uint32_t hart_id)
{
    if (hart_id == 0U) {
        /* Read silicon family & stepping for telemetry ONLY — NEVER reset SoC on unknown rev! */
        uint32_t cid = mmio_r32(AIROHA_SCU_BASE + AIROHA_SCU_CHIP_ID_REG);
        uint32_t var = mmio_r32(AIROHA_SCU_BASE + AIROHA_SCU_VARIANT_REG);
        g_shared.chip_family = cid >> 16;
        g_shared.chip_rev    = ((var >> 3) & 0x10U) | (var & 0x0FU);

        npu_uart_puts("[OpenNPU] Clean-room RV32 microkernel online\n");
        mmio_w32(AIROHA_NPU_MBOX_BASE + AIROHA_NPU_MIB_REG(AIROHA_NPU_MIB_READY_MAGIC),
                 AIROHA_NPU_READY_MAGIC);
    }

    for (;;) {
        g_shared.hart_heartbeat[hart_id]++;
        npu_poll_mailbox(hart_id);
        /* Role-specific fast poll hooks (WFO / DBA / Tunnel / M2U) dispatch here */
    }
}
