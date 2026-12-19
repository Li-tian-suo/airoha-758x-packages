/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * MFUNC_SQM: lightweight FQ-CoDel + WRR/DRR + shaper micro-app (hart 5).
 * Configuration is read from npu_shared.sqm_ctrl (host or mailbox).  The
 * queue stores descriptor copies in a small static table; drained frames are
 * emitted through the shared pkt_out ring.
 */
#include "npu_internal.h"
#include "algo_sqm.h"

#define SQM_CMD_GET_STATS 0u
#define SQM_CMD_RESET_STATS 1u
#define SQM_CMD_SET_CONFIG 2u
#define SQM_COOKIE_SLOTS 256u
#define SQM_DEQUEUE_BUDGET 16u

struct npu_sqm_stats {
    uint32_t enqueued;
    uint32_t dequeued;
    uint32_t emitted;
    uint32_t drop_limit;
    uint32_t drop_flowlim;
    uint32_t drop_aqm;
    uint32_t drop_cookie;
    uint32_t drop_ring;
    uint32_t queue_len;
    uint32_t total_drops;
    uint32_t aqm_drops;
    uint32_t queue_cap;
    uint32_t flow_queues;
    uint32_t disabled_pass;
    uint32_t reserved[2];
};

static struct npu_sqm g_sqm;
static struct npu_pkt_desc g_sqm_pkts[SQM_COOKIE_SLOTS];
static uint8_t g_sqm_cookie_used[SQM_COOKIE_SLOTS];
static struct npu_sqm_stats g_stats;
static uint32_t g_sqm_seed = 0x51a7c0deu;

static void sqm_sync_config(void)
{
    const struct npu_sqm_ctrl *c = &npu_sh.sqm_ctrl;
    uint32_t i;

    if (c->magic != NPU_SQM_CTRL_MAGIC)
        return;
    if (c->target_us)
        g_sqm.target_us = c->target_us;
    if (c->interval_us)
        g_sqm.interval_us = c->interval_us;
    if (c->quantum_bytes)
        g_sqm.quantum = c->quantum_bytes;
    g_sqm.shaper_bps = c->shaper_bps;
    if (c->limit_pkts)
        g_sqm.limit_pkts = c->limit_pkts;
    {
        uint32_t fl = c->flow_limit_pkts ? c->flow_limit_pkts : NPU_SQM_QUEUE_CAP;

        g_sqm.flow_limit_pkts = fl > NPU_SQM_QUEUE_CAP ? NPU_SQM_QUEUE_CAP : fl;
    }
    for (i = 0; i < NPU_SQM_CLASSES; i++)
        g_sqm.weights[i] = c->weights[i] ? c->weights[i] : 1u;
}

static void sqm_defaults(void)
{
    struct npu_sqm_ctrl *c = &npu_sh.sqm_ctrl;
    uint32_t i;

    if (c->magic == NPU_SQM_CTRL_MAGIC)
        return;
    c->magic = NPU_SQM_CTRL_MAGIC;
    c->enabled = 1u;
    c->shaper_bps = 0u;
    c->quantum_bytes = 1514u;
    for (i = 0; i < 8u; i++)
        c->weights[i] = 1u;
    c->target_us = 5000u;
    c->interval_us = 100000u;
    c->limit_pkts = 256u;
    c->flow_limit_pkts = 8u;
}

static int sqm_init(uint32_t hart_id)
{
    (void)hart_id;
    memset(&g_stats, 0, sizeof(g_stats));
    memset(g_sqm_cookie_used, 0, sizeof(g_sqm_cookie_used));
    sqm_defaults();
    npu_sqm_init(&g_sqm, npu_sh.sqm_ctrl.target_us, npu_sh.sqm_ctrl.interval_us,
                 npu_sh.sqm_ctrl.quantum_bytes, npu_sh.sqm_ctrl.shaper_bps,
                 npu_sh.sqm_ctrl.limit_pkts, npu_sh.sqm_ctrl.flow_limit_pkts);
    g_stats.queue_cap = NPU_SQM_FLOWS * NPU_SQM_QUEUE_CAP;
    g_stats.flow_queues = NPU_SQM_FLOWS;
    return NPU_RPC_OK;
}

static uint32_t sqm_pkt_flow(const struct npu_pkt_desc *pkt)
{
    const uint8_t *f = pkt->data;
    uint32_t len = pkt->len;
    uint32_t off = 12u;
    uint16_t ethertype;
    uint32_t l3;
    uint8_t src[4];
    uint8_t dst[4];

    if (f && len >= 14u) {
        ethertype = (uint16_t)(((uint16_t)f[12] << 8) | f[13]);
        if ((ethertype == 0x8100u || ethertype == 0x88a8u) && len >= 18u) {
            ethertype = (uint16_t)(((uint16_t)f[16] << 8) | f[17]);
            off = 16u;
        }
        l3 = off + 2u;
        if (ethertype == 0x0800u && len >= l3 + 20u && (f[l3] >> 4) == 4u) {
            uint32_t ihl = (uint32_t)(f[l3] & 0x0fu) * 4u;
            uint8_t proto = f[l3 + 9];
            uint16_t sport = 0;
            uint16_t dport = 0;

            for (uint32_t i = 0; i < 4u; i++) {
                src[i] = f[l3 + 12u + i];
                dst[i] = f[l3 + 16u + i];
            }
            if ((proto == 6u || proto == 17u) && ihl >= 20u &&
                len >= l3 + ihl + 4u) {
                sport = (uint16_t)(((uint16_t)f[l3 + ihl] << 8) |
                                   f[l3 + ihl + 1u]);
                dport = (uint16_t)(((uint16_t)f[l3 + ihl + 2u] << 8) |
                                   f[l3 + ihl + 3u]);
            }
            return npu_flow_hash(proto, src, dst, sport, dport, g_sqm_seed);
        }
    }
    src[0] = (uint8_t)(pkt->stag_or_gem >> 8);
    src[1] = (uint8_t)pkt->stag_or_gem;
    src[2] = pkt->channel;
    src[3] = pkt->src_fport;
    dst[0] = pkt->dst_fport;
    dst[1] = pkt->qid;
    dst[2] = pkt->tunnel_id;
    dst[3] = (uint8_t)(pkt->len >> 8);
    return npu_flow_hash(pkt->qid, src, dst, pkt->len, pkt->channel, g_sqm_seed);
}

static int sqm_on_mbox(uint32_t hart_id, void *payload, uint16_t len)
{
    struct airoha_npu_mbox_slot *slot = (struct airoha_npu_mbox_slot *)payload;

    (void)hart_id;
    if (!slot || len > sizeof(slot->payload))
        return NPU_RPC_EINVAL;
    switch (slot->cmd_opcode) {
    case SQM_CMD_GET_STATS: {
        struct npu_sqm_stats *out = (struct npu_sqm_stats *)slot->payload;

        g_stats.queue_len = g_sqm.total_pkts;
        g_stats.total_drops = g_sqm.total_drops;
        g_stats.aqm_drops = g_sqm.aqm_drops;
        *out = g_stats;
        slot->payload_bytes = sizeof(*out);
        return NPU_RPC_OK;
    }
    case SQM_CMD_RESET_STATS:
        memset(&g_stats, 0, sizeof(g_stats));
        g_stats.queue_cap = NPU_SQM_FLOWS * NPU_SQM_QUEUE_CAP;
        g_stats.flow_queues = NPU_SQM_FLOWS;
        g_sqm.total_drops = 0u;
        g_sqm.aqm_drops = 0u;
        slot->payload_bytes = 0u;
        return NPU_RPC_OK;
    case SQM_CMD_SET_CONFIG: {
        struct npu_sqm_ctrl *in = (struct npu_sqm_ctrl *)slot->payload;

        if (len < sizeof(*in))
            return NPU_RPC_EINVAL;
        npu_sh.sqm_ctrl = *in;
        npu_sh.sqm_ctrl.magic = NPU_SQM_CTRL_MAGIC;
        sqm_sync_config();
        slot->payload_bytes = 0u;
        return NPU_RPC_OK;
    }
    default:
        return NPU_RPC_ENOTSUP;
    }
}

static int sqm_on_packet(uint32_t hart_id, struct npu_pkt_desc *pkt)
{
    uint32_t cookie = SQM_COOKIE_SLOTS;
    uint32_t i;
    uint32_t hash;
    uint32_t flow;
    int rc;
    uint32_t now = npu_now_us();

    if (!pkt || !pkt->data)
        return NPU_RPC_EINVAL;
    sqm_sync_config();
    if (!npu_sh.sqm_ctrl.enabled) {
        g_stats.disabled_pass++;
        npu_pkt_emit(hart_id, pkt);
        return NPU_RPC_OK;
    }
    for (i = 0; i < SQM_COOKIE_SLOTS; i++) {
        if (!g_sqm_cookie_used[i]) {
            cookie = i;
            g_sqm_cookie_used[i] = 1u;
            break;
        }
    }
    if (cookie == SQM_COOKIE_SLOTS) {
        g_stats.drop_cookie++;
        return NPU_RPC_OK;
    }
    hash = sqm_pkt_flow(pkt);
    flow = npu_flow_index(hash);
    rc = npu_sqm_enqueue(&g_sqm, cookie, pkt->len, flow, now);
    if (rc != NPU_SQM_OK) {
        g_sqm_cookie_used[cookie] = 0u;
        if (rc == NPU_SQM_DROP_LIMIT)
            g_stats.drop_limit++;
        else if (rc == NPU_SQM_DROP_FLOWLIM)
            g_stats.drop_flowlim++;
        else if (rc == NPU_SQM_DROP_AQM)
            g_stats.drop_aqm++;
        return NPU_RPC_OK;
    }
    g_sqm_pkts[cookie] = *pkt;
    g_stats.enqueued++;
    return NPU_RPC_OK;
}

static void sqm_poll(uint32_t hart_id)
{
    uint32_t budget = SQM_DEQUEUE_BUDGET;
    uint32_t now;

    sqm_sync_config();
    now = npu_now_us();
    while (budget--) {
        struct npu_sqm_out out;

        if (!npu_sqm_dequeue(&g_sqm, now, &out))
            break;
        if (out.cookie < SQM_COOKIE_SLOTS && g_sqm_cookie_used[out.cookie]) {
            struct npu_pkt_desc pkt = g_sqm_pkts[out.cookie];

            g_sqm_cookie_used[out.cookie] = 0u;
            g_stats.dequeued++;
            if (npu_pkt_emit_cookie(hart_id, &pkt, 0u) == 0) {
                g_stats.emitted++;
            } else {
                g_stats.drop_ring++;
            }
        }
        now = npu_now_us();
    }
}

static const struct npu_hart_app sqm_app = {
    .name = "sqm",
    .preferred_hart = 5,
    .mbox_func_id = AIROHA_MFUNC_SQM,
    .init = sqm_init,
    .on_mbox = sqm_on_mbox,
    .on_packet = sqm_on_packet,
    .poll_tick = sqm_poll,
};
NPU_APP_EXPORT(sqm, &sqm_app);
