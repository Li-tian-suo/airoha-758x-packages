/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Lightweight FQ-CoDel (RFC 8289 drop state machine), flow hashing, DRR
 * quantum per flow and WRR across eight classes, with optional shaper credit.
 * Time is supplied in microseconds by the caller (host tests use a simulated
 * clock, firmware converts mcycle).
 */
#ifndef ALGO_SQM_H
#define ALGO_SQM_H

#include <stdint.h>

#define NPU_SQM_CLASSES      8u
#define NPU_SQM_FLOWS        64u
#define NPU_SQM_FLOWS_PER_CLASS 8u
#define NPU_SQM_QUEUE_CAP    8u

#define NPU_SQM_OK           0
#define NPU_SQM_DROP_LIMIT   1
#define NPU_SQM_DROP_FLOWLIM 2
#define NPU_SQM_DROP_AQM     3

struct npu_sqm_pkt {
    uint32_t cookie;      /* opaque handle owned by the caller */
    uint32_t enqueue_us;
    uint16_t len;
    uint16_t flow;
};

struct npu_sqm_codel {
    uint32_t first_above_us;
    uint32_t drop_next_us;
    uint32_t count;
    uint8_t  dropping;
    uint8_t  above;
    uint8_t  pad[2];
    uint32_t drops;
};

struct npu_sqm_flow {
    struct npu_sqm_pkt q[NPU_SQM_QUEUE_CAP];
    uint8_t  head;
    uint8_t  count;
    uint8_t  pad[2];
    uint32_t deficit;         /* signed DRR deficit, bytes */
    uint32_t backlog_bytes;
    struct npu_sqm_codel codel;
};

struct npu_sqm {
    uint32_t target_us;
    uint32_t interval_us;
    uint32_t quantum;
    uint32_t weights[NPU_SQM_CLASSES];
    uint32_t shaper_bps;
    uint32_t limit_pkts;
    uint32_t flow_limit_pkts;
    uint32_t burst_bytes;
    uint32_t total_pkts;
    uint32_t total_drops;
    uint32_t aqm_drops;
    uint32_t cur_class;
    uint32_t class_used;
    uint32_t class_budget;
    uint32_t flow_rr[NPU_SQM_CLASSES];
    uint64_t credit_q8;       /* shaper credit in bytes * 256 */
    uint32_t credit_last_us;
    uint32_t credit_init;
    struct npu_sqm_flow flows[NPU_SQM_FLOWS];
};

struct npu_sqm_out {
    uint32_t cookie;
    uint32_t flow;
    uint16_t len;
    uint16_t class_id;
};

void npu_sqm_init(struct npu_sqm *s, uint32_t target_us, uint32_t interval_us,
                  uint32_t quantum, uint32_t shaper_bps, uint32_t limit_pkts,
                  uint32_t flow_limit_pkts);
void npu_sqm_set_weights(struct npu_sqm *s, const uint32_t weights[NPU_SQM_CLASSES]);
uint32_t npu_flow_hash(uint32_t proto, const uint8_t src[4], const uint8_t dst[4],
                       uint16_t sport, uint16_t dport, uint32_t seed);
uint32_t npu_flow_index(uint32_t hash);
int npu_sqm_enqueue(struct npu_sqm *s, uint32_t cookie, uint16_t len,
                    uint32_t flow, uint32_t now_us);
int npu_sqm_dequeue(struct npu_sqm *s, uint32_t now_us, struct npu_sqm_out *out);
uint32_t npu_isqrt32(uint32_t x);
uint64_t npu_shaper_credit(struct npu_sqm *s, uint32_t now_us);

#endif /* ALGO_SQM_H */
