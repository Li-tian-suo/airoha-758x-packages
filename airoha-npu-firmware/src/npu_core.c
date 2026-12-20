/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Clean-room OpenNPU RV32IMAC multi-hart microkernel.
 *
 * - telemetry-only CHIP_ID/CHIP_VARIANT reads, no system reset writes and no
 *   stepping whitelist (spec 3.2);
 * - 256-byte aligned MBQ0..7 RPC receive with explicit D-cache invalidate
 *   before reading host data and clean+invalidate after writing;
 * - blocking requests complete through MBQn CTRL3 done/status, non-blocking
 *   requests are forwarded by hart 0 to MBQ8 (single writer, serialized);
 * - per-hart heartbeat, heartbeat/mailbox counters in shared SRAM;
 * - static plugin registration through the .npu_apps linker section.
 */
#include "npu_internal.h"
#include "npu_shared.h"

#if defined(SOC_AN7552)
#define NPU_ACTIVE_HARTS 2u
#elif defined(SOC_AN7583)
#define NPU_ACTIVE_HARTS 6u
#elif defined(SOC_AN7581)
#define NPU_ACTIVE_HARTS 8u
#else
#error "SOC must be AN7552, AN7583 or AN7581"
#endif

#if defined(WIFI_NOWIFI)
#define NPU_WIFI_PROFILE 0u
#define NPU_WIFI_NAME "NOWIFI"
#elif defined(WIFI_MT7991) || defined(WIFI_MT7992) || defined(WIFI_MT7993)
#define NPU_WIFI_PROFILE 1u /* Eagle RRO/TDMA */
#define NPU_WIFI_NAME "EAGLE"
#elif defined(WIFI_MT7916) || defined(WIFI_MT7996)
#define NPU_WIFI_PROFILE 2u /* Kite BA/TDMA */
#define NPU_WIFI_NAME "KITE"
#else
#define NPU_WIFI_PROFILE 1u
#define NPU_WIFI_NAME "EAGLE"
#endif

#define NPU_MAX_APPS_PER_HART 8u
#define NPU_NOTIFY_ACK_SPINS  500000u

struct npu_shared npu_sh __attribute__((section(".shared_dsram"), used)) = {
    .magic = NPU_SHMEM_MAGIC,
    .abi_version = NPU_SHMEM_ABI_VERSION,
    .active_harts = NPU_ACTIVE_HARTS,
    .wifi_profile = NPU_WIFI_PROFILE,
};

extern const struct npu_hart_app *const __npu_apps_start[];
extern const struct npu_hart_app *const __npu_apps_end[];
extern uint8_t __shared_pool_start[];

static const struct npu_hart_app *g_hart_apps[NPU_HARTS_MAX][NPU_MAX_APPS_PER_HART];
static uint8_t g_hart_app_count[NPU_HARTS_MAX];
static uint32_t g_out_seq[NPU_HARTS_MAX];

uint32_t npu_active_harts(void)
{
    return NPU_ACTIVE_HARTS;
}

static uint32_t npu_default_role(uint32_t hart)
{
#if defined(SOC_AN7552)
    if (hart == 0u)
        return NPU_ROLE_SUPERVISOR;
    if (NPU_WIFI_PROFILE != 0u)
        return NPU_ROLE_WFO_RX;
    return NPU_ROLE_TUNNEL;
#else
    switch (hart) {
    case 0u: return NPU_ROLE_SUPERVISOR;
    case 1u: return NPU_WIFI_PROFILE ? NPU_ROLE_WFO_RX : NPU_ROLE_IDLE;
    case 2u: return NPU_WIFI_PROFILE ? NPU_ROLE_WFO_TX : NPU_ROLE_IDLE;
    case 3u: return NPU_ROLE_DBA;
    case 4u: return NPU_ROLE_TUNNEL;
    case 5u: return NPU_ROLE_M2U;
    default: return NPU_ROLE_CUSTOM;
    }
#endif
}

/* Map an app's preferred (spec table) hart onto the compiled SoC profile. */
static uint32_t npu_app_hart(uint8_t preferred)
{
#if defined(SOC_AN7552)
    if (preferred == 0u || preferred == 3u)
        return 0u;
    return 1u; /* 1,2,4,5,6,7 all fall back to the second hart */
#elif defined(SOC_AN7583)
    return preferred < 6u ? (uint32_t)preferred : 0u;
#else
    return preferred < 8u ? (uint32_t)preferred : 0u;
#endif
}

int npu_pkt_emit_cookie(uint32_t hart_id, const struct npu_pkt_desc *pkt,
                        uint32_t cookie)
{
    uint32_t i;

    if (!pkt || hart_id >= NPU_HARTS_MAX)
        return -1;
    for (i = 0; i < NPU_PKT_OUT_DEPTH; i++) {
        volatile struct npu_pkt_out *slot = &npu_sh.pkt_out[hart_id][i];

        if (slot->flags & NPU_PKTOUT_F_VALID)
            continue;
        slot->cookie = cookie;
        slot->data_ptr = (uint32_t)(uintptr_t)pkt->data;
        slot->len = pkt->len;
        slot->seq = ++g_out_seq[hart_id];
        slot->src_fport = pkt->src_fport;
        slot->dst_fport = pkt->dst_fport;
        slot->channel = pkt->channel;
        slot->qid = pkt->qid;
        slot->stag_or_gem = pkt->stag_or_gem;
        slot->tunnel_id = pkt->tunnel_id;
        npu_fence_rw_w();
        slot->flags = NPU_PKTOUT_F_VALID;
        npu_fence_rw_rw();
        return 0;
    }
    return -1;
}

void npu_pkt_emit(uint32_t hart_id, const struct npu_pkt_desc *pkt)
{
    if (npu_pkt_emit_cookie(hart_id, pkt, 0u) != 0)
        npu_printf("[OpenNPU] Hart %u pkt_out ring full\n", hart_id);
}

static int npu_dispatch_mbox(uint32_t hart, uint32_t func, void *slot, uint16_t len)
{
    uint32_t i;
    int found = 0;

    if (func == AIROHA_MFUNC_NOTIFY)
        return npu_notify_handle(hart, slot, len);
    for (i = 0; i < g_hart_app_count[hart]; i++) {
        const struct npu_hart_app *app = g_hart_apps[hart][i];
        int rc;

        if (!app || app->mbox_func_id != func || !app->on_mbox)
            continue;
        rc = app->on_mbox(hart, slot, len);
        if (rc != NPU_RPC_ENOTSUP)
            return rc;
        found = 1;
    }
    (void)found;
    return NPU_RPC_ENOTSUP;
}

static void npu_notify_enqueue(uint32_t hart, uint32_t arg, uint32_t len)
{
    volatile struct npu_notify_q *q = &npu_sh.notify_q[hart];
    uint32_t tail = q->tail;
    uint32_t head = q->head;
    uint32_t idx;

    if ((tail - head) >= 4u) {
        npu_sh.notify_dropped[hart]++;
        return;
    }
    idx = tail & 3u;
    q->entries[idx].arg = arg;
    q->entries[idx].len = len;
    npu_fence_rw_w();
    q->tail = tail + 1u;
    npu_fence_rw_rw();
}

/* Hart 0 is the only writer of MBQ8; drains per-hart completion queues. */
static void npu_notify_drain(void)
{
    uintptr_t base = AIROHA_NPU_MBOX_BASE;
    uint32_t src;

    for (src = 0; src < NPU_ACTIVE_HARTS; src++) {
        volatile struct npu_notify_q *q = &npu_sh.notify_q[src];

        while (q->head != q->tail) {
            uint32_t idx = q->head & 3u;
            uint32_t arg = q->entries[idx].arg;
            uint32_t len = q->entries[idx].len;
            uint32_t seq;
            uint32_t spins = NPU_NOTIFY_ACK_SPINS;
            int acked = 0;

            npu_fence_r_rw();
            npu_mmio_w32(base + AIROHA_NPU_MBQ_CTRL0(8u), src);
            npu_mmio_w32(base + AIROHA_NPU_MBQ_CTRL1(8u), len);
            npu_mmio_w32(base + AIROHA_NPU_MBQ_CTRL3(8u), arg & ~0x0002u);
            seq = npu_mmio_r32(base + AIROHA_NPU_MBQ_CTRL2(8u));
            npu_fence_rw_io();
            npu_mmio_w32(base + AIROHA_NPU_MBQ_CTRL2(8u), seq + 1u);
            while (spins--) {
                if (npu_mmio_r32(base + AIROHA_NPU_MBQ_CTRL3(8u)) & 0x0002u) {
                    acked = 1;
                    break;
                }
            }
            if (acked)
                npu_sh.mbox_notify_cnt[src]++;
            else
                npu_sh.notify_dropped[src]++;
            q->head = q->head + 1u;
            npu_fence_rw_rw();
        }
    }
}

NPU_HOT static void npu_poll_mbox(uint32_t hart)
{
    uintptr_t base = AIROHA_NPU_MBOX_BASE;
    uint32_t sts = npu_mmio_r32(base + AIROHA_NPU_MBOX_INTR_STS);
    uint32_t paddr;
    uint32_t len;
    uint32_t seq;
    uint32_t argraw;
    uint32_t func;
    uint32_t rc;
    union airoha_npu_mbox_arg arg;
    uintptr_t ptr;
    uint32_t reply;

    if ((sts & (1u << hart)) == 0u)
        return;
    npu_mmio_w32(base + AIROHA_NPU_MBOX_INTR_STS, 1u << hart);

    paddr = npu_mmio_r32(base + AIROHA_NPU_MBQ_CTRL0(hart));
    len = npu_mmio_r32(base + AIROHA_NPU_MBQ_CTRL1(hart));
    seq = npu_mmio_r32(base + AIROHA_NPU_MBQ_CTRL2(hart));
    argraw = npu_mmio_r32(base + AIROHA_NPU_MBQ_CTRL3(hart)) & 0xFFFFu;
    arg.raw = (uint16_t)argraw;
    func = (argraw >> 12) & 0x0Fu;
    npu_sh.mbox_rx_cnt[hart]++;
    npu_sh.last_func[hart] = func;
    npu_sh.last_status[hart] = seq;

    rc = NPU_RPC_EINVAL;
    if (paddr == 0u || (paddr & 0xFFu) != 0u || len > 256u ||
        paddr > (UINT32_MAX - 255u) ||
        (paddr >= 0x09000000u && paddr < 0x1e800000u) ||
        (paddr >= 0x1ea00000u && paddr < 0x80000000u)) {
        /* Reject unaligned, zero, overflowing, or MMIO mailbox addresses. */
    } else {
        ptr = NPU_HOST_DMA_XLAT(paddr);
        npu_dcache_inv_range(ptr, 256u);
        npu_fence_r_rw();
        rc = npu_dispatch_mbox(hart, func, (void *)ptr, (uint16_t)len);
        ((struct airoha_npu_mbox_slot *)ptr)->status_code = (uint32_t)rc;
        npu_fence_rw_w();
        npu_dcache_clean_inv_range(ptr, 256u);
        npu_fence_rw_io();
    }
    npu_sh.last_status[hart] = seq;
    reply = (argraw & ~0x001Eu) | (((uint32_t)rc & 7u) << 2);
    if (arg.bits.block_mode) {
        reply |= 0x0002u;
        npu_mmio_w32(base + AIROHA_NPU_MBQ_CTRL3(hart), reply);
    } else {
        /* Notification semantics: status is delivered through MBQ8. */
        npu_notify_enqueue(hart, reply & ~0x0002u, len);
    }
}


/*
 * PSE FP_NPU (Port 6) / NPUv2 HOSTADPT (0x1ec0d000) DMA RX ring poller.
 * Ring 0 (+0x180) feeds the tunnel hart; Ring 1 (+0x190) feeds the M2U/SQM
 * hart (on 2-hart AN7552, Hart 1 polls both rings without cross-hart races).
 */
#define NPU_HOSTADPT_BASE        0x1EC0D000u
#define NPU_HOSTADPT_RX_BASE(r)  (0x0180u + ((r) * 0x10u))
#define NPU_HOSTADPT_RX_CNT(r)   (0x0184u + ((r) * 0x10u))
#define NPU_HOSTADPT_RX_DMA(r)   (0x0188u + ((r) * 0x10u))
#define NPU_HOSTADPT_RX_CPU(r)   (0x018Cu + ((r) * 0x10u))
#define NPU_HOSTADPT_DSCP_BYTES  24u
#define NPU_HOSTADPT_BUDGET      8u
#define NPU_HOSTADPT_HEADROOM    128u
#define NPU_HOSTADPT_MAX_FRAME   3500u

struct npu_hostadpt_rx_dscp {
    uint32_t pkt_ctrl;
    uint32_t pkt_info;
    uint32_t vend_spec;
    uint32_t pkt_addr;
    uint32_t skb_lo;
    uint32_t skb_hi;
};

static int npu_paddr_is_dram_or_shmem(uint32_t paddr, uint32_t span)
{
    if (paddr < NPU_HOSTADPT_HEADROOM || paddr > (UINT32_MAX - span))
        return 0;
    if (paddr >= 0x1E900000u && (paddr + span) <= 0x1E910000u)
        return 1;
    if (paddr >= 0x09000000u && paddr < 0x80000000u)
        return 0;
    return 1;
}

NPU_HOT static void npu_poll_hostadpt_ring(uint32_t hart, uint32_t ring)
{
    uintptr_t hbase = NPU_HOSTADPT_BASE;
    uint32_t ring_paddr = npu_mmio_r32(hbase + NPU_HOSTADPT_RX_BASE(ring));
    uint32_t max_cnt;
    uint32_t dma_idx;
    uint32_t cpu_idx;
    uint32_t budget = NPU_HOSTADPT_BUDGET;

    if (ring_paddr == 0u || (ring_paddr & 0x3u) != 0u)
        return;
    max_cnt = npu_mmio_r32(hbase + NPU_HOSTADPT_RX_CNT(ring));
    if (max_cnt == 0u || max_cnt > 4096u)
        return;
    if (!npu_paddr_is_dram_or_shmem(ring_paddr, max_cnt * NPU_HOSTADPT_DSCP_BYTES))
        return;

    dma_idx = npu_mmio_r32(hbase + NPU_HOSTADPT_RX_DMA(ring));
    cpu_idx = npu_mmio_r32(hbase + NPU_HOSTADPT_RX_CPU(ring));
    if (dma_idx >= max_cnt || cpu_idx >= max_cnt)
        return;

    while (budget--) {
        uint32_t next_idx = (cpu_idx + 1u) % max_cnt;
        uintptr_t dptr;
        volatile struct npu_hostadpt_rx_dscp *d;
        uint32_t ctrl, info, vend, paddr, plen;

        if (next_idx == dma_idx)
            break;

        dptr = NPU_HOST_DMA_XLAT(ring_paddr + (next_idx * NPU_HOSTADPT_DSCP_BYTES));
        npu_dcache_inv_range(dptr, NPU_HOSTADPT_DSCP_BYTES);
        npu_fence_r_rw();
        d = (volatile struct npu_hostadpt_rx_dscp *)dptr;

        ctrl = d->pkt_ctrl;
        if ((ctrl & 1u) == 0u)
            break;

        plen = (ctrl >> 1) & 0x3FFFu;
        info = d->pkt_info;
        vend = d->vend_spec;
        paddr = d->pkt_addr;

        if (plen > 0u && plen <= NPU_HOSTADPT_MAX_FRAME &&
            paddr >= NPU_HOSTADPT_HEADROOM &&
            npu_paddr_is_dram_or_shmem(paddr - NPU_HOSTADPT_HEADROOM,
                                       plen + NPU_HOSTADPT_HEADROOM)) {
            uintptr_t bptr = NPU_HOST_DMA_XLAT(paddr);
            uint8_t *orig_data = (uint8_t *)bptr;
            struct npu_pkt_desc pkt;
            uint32_t i;
            int handled = 0;

            npu_dcache_inv_range(bptr - NPU_HOSTADPT_HEADROOM,
                                 plen + NPU_HOSTADPT_HEADROOM);
            npu_fence_r_rw();

            pkt.data = orig_data;
            pkt.len = (uint16_t)plen;
            pkt.src_fport = (uint8_t)((info >> 21) & 0x1Fu);
            pkt.dst_fport = (uint8_t)((info >> 16) & 0x1Fu);
            pkt.stag_or_gem = (uint16_t)(vend & 0xFFFFu);
            pkt.tunnel_id = (uint8_t)((vend >> 16) & 0xFFu);
            pkt.channel = (uint8_t)((vend >> 24) & 0x1Fu);
            pkt.qid = (uint8_t)((vend >> 29) & 0x07u);

            for (i = 0; i < g_hart_app_count[hart]; i++) {
                const struct npu_hart_app *app = g_hart_apps[hart][i];

                if (!app || !app->on_packet)
                    continue;
                if (app->on_packet(hart, &pkt) == NPU_RPC_OK)
                    handled = 1;
            }

            if (handled) {
                npu_dcache_clean_inv_range((uintptr_t)pkt.data, pkt.len);
                /* Emit in-place tunnel transforms onto pkt_out egress ring. */
                if (pkt.data != orig_data || pkt.len != (uint16_t)plen)
                    npu_pkt_emit(hart, &pkt);
            }
        }

        d->pkt_ctrl = ctrl & ~1u;
        npu_fence_rw_w();
        npu_dcache_clean_inv_range(dptr, NPU_HOSTADPT_DSCP_BYTES);
        npu_fence_rw_io();
        cpu_idx = next_idx;
        npu_mmio_w32(hbase + NPU_HOSTADPT_RX_CPU(ring), cpu_idx);
    }
}

NPU_HOT static void npu_poll_packets(uint32_t hart)
{
#if defined(SOC_AN7552)
    if (hart == 1u) {
        npu_poll_hostadpt_ring(hart, 0u);
        npu_poll_hostadpt_ring(hart, 1u);
    }
#else
    if (hart == 4u)
        npu_poll_hostadpt_ring(hart, 0u);
    else if (hart == 5u)
        npu_poll_hostadpt_ring(hart, 1u);
#endif
}

static void npu_bind_apps(uint32_t hart)
{
    const struct npu_hart_app *const *p;
    uint32_t count = 0;
    uint32_t i;

    for (p = __npu_apps_start; p < __npu_apps_end; p++) {
        const struct npu_hart_app *app = *p;

        if (!app || npu_app_hart(app->preferred_hart) != hart)
            continue;
        if (count >= NPU_MAX_APPS_PER_HART) {
            npu_printf("[OpenNPU] Hart %u app table full\n", hart);
            continue;
        }
        g_hart_apps[hart][count++] = app;
    }
    g_hart_app_count[hart] = (uint8_t)count;
    npu_sh.apps_count[hart] = count;
    npu_fence_rw_rw();
    for (i = 0; i < count; i++) {
        const struct npu_hart_app *app = g_hart_apps[hart][i];

        if (app->init) {
            int rc = app->init(hart);

            if (rc != NPU_RPC_OK)
                npu_printf("[OpenNPU] Hart %u app %s init rc=%d\n",
                           hart, app->name ? app->name : "?", rc);
        }
    }
}

void npu_hart_main(uint32_t hart)
{
    uint32_t hb = npu_sh.hart_heartbeat[hart];

    if (hart >= NPU_ACTIVE_HARTS) {
        for (;;)
            __asm__ volatile("wfi");
    }
    npu_sh.role_id[hart] = npu_default_role(hart);
    npu_fence_rw_rw();

    if (hart == 0u) {
        /* Telemetry only: never write the System SCU reset register. */
        uint32_t cid = npu_mmio_r32(AIROHA_SCU_BASE + AIROHA_SCU_CHIP_ID_REG);
        uint32_t var = npu_mmio_r32(AIROHA_SCU_BASE + AIROHA_SCU_VARIANT_REG);

        npu_sh.chip_family = cid >> 16;
        npu_sh.chip_rev = ((var >> 3) & 0x10u) | (var & 0x0Fu);
        npu_sh.magic = NPU_SHMEM_MAGIC;
        npu_sh.abi_version = NPU_SHMEM_ABI_VERSION;
        npu_sh.active_harts = NPU_ACTIVE_HARTS;
        npu_sh.wifi_profile = NPU_WIFI_PROFILE;
        npu_printf("[OpenNPU] %s/%s harts=%u chip_id=0x%08x variant=0x%08x\n",
                   "SOC", NPU_WIFI_NAME, NPU_ACTIVE_HARTS, cid, var);
    }

    npu_bind_apps(hart);
    npu_printf("[OpenNPU] Hart %u ready\n", hart);
    if (hart == 0u) {
        npu_sh.ready_mask = 1u;
        npu_fence_rw_io();
        npu_mmio_w32(AIROHA_NPU_MBOX_BASE +
                     AIROHA_NPU_MIB_REG(AIROHA_NPU_MIB_READY_MAGIC),
                     AIROHA_NPU_READY_MAGIC);
    }

    for (;;) {
        uint32_t i;

        hb++;
        npu_sh.hart_heartbeat[hart] = hb;
        npu_poll_mbox(hart);
        npu_poll_packets(hart);
        if (hart == 0u)
            npu_notify_drain();
        for (i = 0; i < g_hart_app_count[hart]; i++) {
            const struct npu_hart_app *app = g_hart_apps[hart][i];

            if (app && app->poll_tick)
                app->poll_tick(hart);
        }
    }
}

void npu_trap_handler(uint32_t cause, uint32_t epc, uint32_t tval)
{
    uint32_t hart = npu_hartid();

    (void)tval;
    npu_sh.traps[hart]++;
    npu_sh.last_mcause[hart] = cause;
    npu_sh.last_mepc[hart] = epc;
    npu_printf("[OpenNPU] Hart %u trap mcause=0x%08x mepc=0x%08x\n",
               hart, cause, epc);
    for (;;)
        __asm__ volatile("wfi");
}
