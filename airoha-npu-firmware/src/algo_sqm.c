/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Clean-room lightweight FQ-CoDel (RFC 8289 drop state machine) with flow
 * hashing, DRR quantum scheduling inside a class, WRR across eight classes
 * and a token-bucket shaper credit.  No vendor code was used.
 */
#include "algo_sqm.h"

static void sqm_zero(void *dst, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;

    while (n--)
        *d++ = 0;
}

uint32_t npu_isqrt32(uint32_t x)
{
    uint32_t res = 0;
    uint32_t bit = 1u << 30;

    while (bit > x)
        bit >>= 2;
    while (bit) {
        if (x >= res + bit) {
            x -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

void npu_sqm_init(struct npu_sqm *s, uint32_t target_us, uint32_t interval_us,
                  uint32_t quantum, uint32_t shaper_bps, uint32_t limit_pkts,
                  uint32_t flow_limit_pkts)
{
    uint32_t i;

    sqm_zero(s, sizeof(*s));
    s->target_us = target_us ? target_us : 5000u;
    s->interval_us = interval_us ? interval_us : 100000u;
    s->quantum = quantum ? quantum : 1514u;
    s->shaper_bps = shaper_bps;
    s->limit_pkts = limit_pkts ? limit_pkts : 256u;
    s->flow_limit_pkts = flow_limit_pkts ? flow_limit_pkts : NPU_SQM_QUEUE_CAP;
    if (s->flow_limit_pkts > NPU_SQM_QUEUE_CAP)
        s->flow_limit_pkts = NPU_SQM_QUEUE_CAP;
    s->burst_bytes = 32768u;
    for (i = 0; i < NPU_SQM_CLASSES; i++)
        s->weights[i] = 1u;
}

void npu_sqm_set_weights(struct npu_sqm *s, const uint32_t weights[NPU_SQM_CLASSES])
{
    uint32_t i;

    for (i = 0; i < NPU_SQM_CLASSES; i++)
        s->weights[i] = weights[i] ? weights[i] : 1u;
}

uint32_t npu_flow_hash(uint32_t proto, const uint8_t src[4], const uint8_t dst[4],
                       uint16_t sport, uint16_t dport, uint32_t seed)
{
    uint32_t h = 2166136261u ^ seed;
    uint32_t i;

    h = (h ^ (proto & 0xffu)) * 16777619u;
    for (i = 0; i < 4u; i++)
        h = (h ^ src[i]) * 16777619u;
    for (i = 0; i < 4u; i++)
        h = (h ^ dst[i]) * 16777619u;
    h = (h ^ (sport & 0xffu)) * 16777619u;
    h = (h ^ (sport >> 8)) * 16777619u;
    h = (h ^ (dport & 0xffu)) * 16777619u;
    h = (h ^ (dport >> 8)) * 16777619u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h ? h : 0x9e3779b9u;
}

uint32_t npu_flow_index(uint32_t hash)
{
    return hash & (NPU_SQM_FLOWS - 1u);
}

static int sqm_class_nonempty(const struct npu_sqm *s, uint32_t c)
{
    uint32_t f;

    for (f = c; f < NPU_SQM_FLOWS; f += NPU_SQM_CLASSES) {
        if (s->flows[f].count)
            return 1;
    }
    return 0;
}

static uint32_t sqm_flow_from_j(struct npu_sqm *s, uint32_t c, uint32_t j)
{
    uint32_t f = c + j * NPU_SQM_CLASSES;

    (void)s;
    return f;
}

/* Advance the class cursor to the next non-empty class (WRR round-robin). */
static void sqm_advance_class(struct npu_sqm *s)
{
    uint32_t t;

    for (t = 1u; t <= NPU_SQM_CLASSES; t++) {
        uint32_t c = (s->cur_class + t) & (NPU_SQM_CLASSES - 1u);

        if (sqm_class_nonempty(s, c)) {
            uint32_t w = s->weights[c] ? s->weights[c] : 1u;

            s->cur_class = c;
            s->class_used = 0u;
            s->class_budget = w * s->quantum;
            return;
        }
    }
}

static int sqm_codel_drop(struct npu_sqm *s, struct npu_sqm_flow *f,
                          uint32_t now_us, uint16_t len)
{
    struct npu_sqm_codel *c = &f->codel;
    int above = 0;

    if (f->count > 0u) {
        uint32_t head_enq = f->q[f->head].enqueue_us;

        if ((int32_t)(now_us - head_enq) >= (int32_t)s->target_us)
            above = 1;
    }
    c->above = (uint8_t)above;
    if (!above) {
        c->first_above_us = 0u;
        c->dropping = 0u;
        c->count = 0u;
        return 0;
    }
    if (c->first_above_us == 0u)
        c->first_above_us = now_us + s->interval_us;
    if ((int32_t)(now_us - c->first_above_us) < 0)
        return 0;
    if (!c->dropping) {
        c->dropping = 1u;
        c->count = 1u;
        c->drop_next_us = now_us + s->interval_us;
        return 0;
    }
    if ((int32_t)(now_us - c->drop_next_us) < 0)
        return 0;
    (void)len;
    c->count++;
    c->drops++;
    {
        uint32_t root = npu_isqrt32(c->count);
        c->drop_next_us = now_us + s->interval_us / (root ? root : 1u);
    }
    return 1;
}

int npu_sqm_enqueue(struct npu_sqm *s, uint32_t cookie, uint16_t len,
                    uint32_t flow, uint32_t now_us)
{
    struct npu_sqm_flow *f;
    uint32_t slot;

    if (!s || !len || flow >= NPU_SQM_FLOWS)
        return -1;
    f = &s->flows[flow];
    if (s->flow_limit_pkts && f->count >= s->flow_limit_pkts) {
        s->total_drops++;
        return NPU_SQM_DROP_FLOWLIM;
    }
    if (s->limit_pkts && s->total_pkts >= s->limit_pkts) {
        s->total_drops++;
        return NPU_SQM_DROP_LIMIT;
    }
    if (sqm_codel_drop(s, f, now_us, len)) {
        s->total_drops++;
        s->aqm_drops++;
        return NPU_SQM_DROP_AQM;
    }
    if (f->count >= NPU_SQM_QUEUE_CAP) {
        s->total_drops++;
        return NPU_SQM_DROP_FLOWLIM;
    }
    slot = (f->head + f->count) % NPU_SQM_QUEUE_CAP;
    f->q[slot].cookie = cookie;
    f->q[slot].enqueue_us = now_us;
    f->q[slot].len = len;
    f->q[slot].flow = (uint16_t)flow;
    f->count++;
    f->backlog_bytes += len;
    s->total_pkts++;
    return NPU_SQM_OK;
}

uint64_t npu_shaper_credit(struct npu_sqm *s, uint32_t now_us)
{
    uint32_t delta;
    uint64_t add;

    if (!s->shaper_bps)
        return ~(uint64_t)0;
    if (!s->credit_init) {
        s->credit_init = 1u;
        s->credit_last_us = now_us;
        s->credit_q8 = (uint64_t)s->burst_bytes << 8;
        return s->credit_q8;
    }
    delta = now_us - s->credit_last_us;
    s->credit_last_us = now_us;
    add = ((uint64_t)delta * (uint64_t)s->shaper_bps * 256ull) / 8000000ull;
    s->credit_q8 += add;
    if (s->credit_q8 > ((uint64_t)s->burst_bytes << 8))
        s->credit_q8 = (uint64_t)s->burst_bytes << 8;
    return s->credit_q8;
}

int npu_sqm_dequeue(struct npu_sqm *s, uint32_t now_us, struct npu_sqm_out *out)
{
    uint32_t tries;
    struct npu_sqm_flow *f;
    uint32_t len;
    uint32_t i;
    uint64_t credit;

    if (!s || !out || !s->total_pkts)
        return 0;
    if (s->shaper_bps)
        credit = npu_shaper_credit(s, now_us);
    else
        credit = ~(uint64_t)0;

    if (!sqm_class_nonempty(s, s->cur_class))
        sqm_advance_class(s);
    if (!sqm_class_nonempty(s, s->cur_class))
        return 0;

    for (tries = 0; tries < NPU_SQM_CLASSES * NPU_SQM_FLOWS_PER_CLASS; tries++) {
        uint32_t c = s->cur_class;

        if (!sqm_class_nonempty(s, c)) {
            sqm_advance_class(s);
            continue;
        }
        if (s->class_budget == 0u || s->class_used >= s->class_budget) {
            uint32_t w = s->weights[c] ? s->weights[c] : 1u;

            s->class_budget = w * s->quantum;
            s->class_used = 0u;
        }
        /* DRR inside the class: visit flows in round-robin order. */
        for (i = 0; i < NPU_SQM_FLOWS_PER_CLASS; i++) {
            uint32_t j = s->flow_rr[c];
            uint32_t fi = sqm_flow_from_j(s, c, j);
            uint32_t headlen;

            if (!s->flows[fi].count) {
                s->flows[fi].deficit = 0u;
                s->flow_rr[c] = (j + 1u) % NPU_SQM_FLOWS_PER_CLASS;
                continue;
            }
            f = &s->flows[fi];
            headlen = f->q[f->head].len;
            if (f->deficit < headlen) {
                if (f->deficit > UINT32_MAX - s->quantum)
                    f->deficit = UINT32_MAX;
                else
                    f->deficit += s->quantum;
            }
            if (f->deficit < headlen) {
                s->flow_rr[c] = (j + 1u) % NPU_SQM_FLOWS_PER_CLASS;
                continue;
            }
            if (s->shaper_bps) {
                if (credit < ((uint64_t)headlen << 8))
                    return 0;
                credit -= (uint64_t)headlen << 8;
                s->credit_q8 -= (uint64_t)headlen << 8;
            }
            f->deficit -= headlen;
            len = headlen;
            out->cookie = f->q[f->head].cookie;
            out->flow = fi;
            out->len = (uint16_t)len;
            out->class_id = (uint16_t)c;
            f->head = (uint8_t)((f->head + 1u) % NPU_SQM_QUEUE_CAP);
            f->count--;
            f->backlog_bytes -= len;
            s->total_pkts--;
            if (f->count == 0u) {
                f->deficit = 0u;
                s->flow_rr[c] = (j + 1u) % NPU_SQM_FLOWS_PER_CLASS;
            } else if (f->deficit < f->q[f->head].len) {
                s->flow_rr[c] = (j + 1u) % NPU_SQM_FLOWS_PER_CLASS;
            }
            s->class_used += len;
            if (s->class_used >= s->class_budget || !sqm_class_nonempty(s, c)) {
                s->class_used = 0u;
                sqm_advance_class(s);
            }
            return 1;
        }
        /* No flow could be served in this class: move on. */
        sqm_advance_class(s);
        if (!s->total_pkts)
            break;
    }
    return 0;
}
