/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * OpenNPU microkernel internal header: MMIO helpers, cycle counter, fences,
 * and D-cache line maintenance (raw CSR encodings remain silicon-unverified).
 */
#ifndef NPU_INTERNAL_H
#define NPU_INTERNAL_H

#include <stdint.h>
#include <stddef.h>
#include "airoha_soc_map.h"
#include "airoha_npu_mbox.h"
#include "npu_app.h"
#include "npu_shared.h"

#define NPU_HOT __attribute__((section(".text.hot")))
#define NPU_CACHE_LINE 32u
#define NPU_DEFAULT_CPU_MHZ 800u
/* Host DMA buffer address translation; identity on the documented map. */
#ifndef NPU_HOST_DMA_XLAT
#define NPU_HOST_DMA_XLAT(a) ((uintptr_t)(a))
#endif

static inline uint32_t npu_mmio_r32(uintptr_t addr)
{
    return *(volatile uint32_t *)addr;
}

static inline void npu_mmio_w32(uintptr_t addr, uint32_t val)
{
    *(volatile uint32_t *)addr = val;
}

static inline uint32_t npu_hartid(void)
{
    uint32_t id;

    __asm__ volatile("csrr %0, mhartid" : "=r"(id));
    return id & 7u;
}

static inline uint32_t npu_rdmcycle(void)
{
    uint32_t v;

    __asm__ volatile("csrr %0, mcycle" : "=r"(v));
    return v;
}

static inline uint64_t npu_rdmcycle64(void)
{
    uint32_t hi, lo, hi2;

    do {
        __asm__ volatile("csrr %0, mcycleh" : "=r"(hi));
        __asm__ volatile("csrr %0, mcycle" : "=r"(lo));
        __asm__ volatile("csrr %0, mcycleh" : "=r"(hi2));
    } while (hi != hi2);
    return ((uint64_t)hi << 32) | lo;
}

static inline void npu_fence_r_rw(void)
{
    __asm__ volatile("fence r, rw" ::: "memory");
}

static inline void npu_fence_rw_w(void)
{
    __asm__ volatile("fence rw, w" ::: "memory");
}

static inline void npu_fence_rw_io(void)
{
    __asm__ volatile("fence rw, io" ::: "memory");
}

static inline void npu_fence_rw_rw(void)
{
    __asm__ volatile("fence rw, rw" ::: "memory");
}

/*
 * D-cache line maintenance (32-byte stride; rs1 = t0 / x5):
 *   0xFC028073  clean+writeback then invalidate
 *   0xFC228073  invalidate (dirty data discarded)
 * NOTE: custom CSR opcodes are unverified on silicon; bind addr directly to t0.
 */
static inline void npu_dcache_inv_line(uintptr_t addr)
{
    register uintptr_t __a __asm__("t0") = addr;
    __asm__ volatile(".word 0xFC228073" : : "r"(__a) : "memory");
}

static inline void npu_dcache_clean_inv_line(uintptr_t addr)
{
    register uintptr_t __a __asm__("t0") = addr;
    __asm__ volatile(".word 0xFC028073" : : "r"(__a) : "memory");
}

static inline void npu_dcache_inv_range(uintptr_t addr, size_t len)
{
    uintptr_t p = addr & ~(uintptr_t)(NPU_CACHE_LINE - 1u);
    uintptr_t end = (addr + len + NPU_CACHE_LINE - 1u) &
                    ~(uintptr_t)(NPU_CACHE_LINE - 1u);

    for (; p < end; p += NPU_CACHE_LINE)
        npu_dcache_inv_line(p);
}

static inline void npu_dcache_clean_inv_range(uintptr_t addr, size_t len)
{
    uintptr_t p = addr & ~(uintptr_t)(NPU_CACHE_LINE - 1u);
    uintptr_t end = (addr + len + NPU_CACHE_LINE - 1u) &
                    ~(uintptr_t)(NPU_CACHE_LINE - 1u);

    for (; p < end; p += NPU_CACHE_LINE)
        npu_dcache_clean_inv_line(p);
}

/* npu_util.c */
void *memset(void *dst, int c, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
size_t strlen(const char *s);
int npu_printf(const char *fmt, ...);
void npu_putc_raw(char c);
uint32_t npu_now_us(void);
uint32_t npu_cpu_mhz(void);
void npu_set_cpu_mhz(uint32_t mhz);
int npu_uart_muted(void);

/* npu_core.c */
extern struct npu_shared npu_sh;
uint32_t npu_active_harts(void);
void npu_rebind_hart_role(uint32_t hart, uint32_t role);
void npu_hart_mark_busy(uint32_t hart_id);

/* app_notify.c: MFUNC_NOTIFY handler reachable from every hart. */
int npu_notify_handle(uint32_t hart_id, void *payload, uint16_t len);

#endif /* NPU_INTERNAL_H */
