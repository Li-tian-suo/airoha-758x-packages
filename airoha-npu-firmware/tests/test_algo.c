/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * Host-side algorithm tests for the OpenNPU micro-apps: tunnel transforms,
 * SQM FQ-CoDel/WRR/shaper, DBA assistance reports, M2U rewrite and WFO
 * station queue limit/CoDel.  No firmware/MMIO code is involved.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "algo_tunnel.h"
#include "algo_sqm.h"
#include "algo_dba.h"
#include "algo_m2u.h"
#include "algo_wfo.h"
#include "npu_shared.h"
#include "npu_app.h"
#include "wfo_layout.h"

static int failures;
static int checks;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* ------------------------------------------------------------------ */
static void test_vxlan(void)
{
    uint8_t buf[2048];
    uint8_t inner[512];
    uint32_t i;
    struct npu_tunnel_vxlan_cfg cfg;
    int n;
    uint32_t stripped = 0;

    memset(buf, 0, sizeof(buf));
    memset(&cfg, 0, sizeof(cfg));
    memset(inner, 0, sizeof(inner));
    for (i = 0; i < 6; i++) { cfg.dst_mac[i] = (uint8_t)(0x10 + i); cfg.src_mac[i] = (uint8_t)(0x20 + i); }
    cfg.src_ip = 0xC0A80101u; /* 192.168.1.1 */
    cfg.dst_ip = 0xC0A80102u;
    cfg.src_port = 49152;
    cfg.dst_port = 4789;
    cfg.vni = 0x123456;
    cfg.ttl = 64;
    /* inner Ethernet + IPv4 + UDP payload */
    memset(inner, 0, sizeof(inner));
    for (i = 0; i < 12; i++) inner[i] = (uint8_t)(0x30 + i);
    put16(inner + 12, 0x0800);
    inner[14] = 0x45;
    put16(inner + 16, 20 + 8 + 16);
    inner[23] = 17;
    put32(inner + 26, 0x0A000001u);
    put32(inner + 30, 0x0A000002u);
    put16(inner + 24, npu_ip_checksum(inner + 14, 20));
    put16(inner + 34, 1000);
    put16(inner + 36, 2000);
    put16(inner + 38, 24);
    for (i = 0; i < 16; i++) inner[42 + i] = (uint8_t)i;
    memcpy(buf + 128, inner, 58);

    n = npu_vxlan_encap(buf + 128, 128, 58, 1500, &cfg);
    CHECK(n == 58 + 50);
    {
        uint8_t *f = buf + 128 - 50;
        CHECK(f[12] == 0x08 && f[13] == 0x00);
        CHECK(f[23] == 17);
        CHECK(f[34] == 0xC0 && f[35] == 0x00); /* src port 49152 */
        CHECK(f[36] == 0x12 && f[37] == 0xB5); /* dst port 4789 */
        CHECK(f[42] == 0x08);
        CHECK(f[46] == 0x12 && f[47] == 0x34 && f[48] == 0x56);
        CHECK(npu_ip_checksum(f + 14, 20) == 0);
        CHECK(memcmp(f + 50, inner, 58) == 0);
        CHECK(npu_vxlan_decap(f, (uint32_t)n, &cfg, &stripped) == 58);
        CHECK(stripped == 50);
        CHECK(memcmp(f + 50, inner, 58) == 0);
    }
    CHECK(npu_vxlan_encap(buf + 128, 128, 58, 100, &cfg) == NPU_TUN_ERR_MTU);
}

static void test_srv6(void)
{
    uint8_t buf[2048];
    struct npu_tunnel_srv6_cfg cfg;
    uint32_t i;
    int n;
    uint32_t stripped = 0;
    uint32_t hdr = NPU_SRV6_TOTAL(4);

    memset(buf, 0, sizeof(buf));
    memset(&cfg, 0, sizeof(cfg));
    for (i = 0; i < 6; i++) { cfg.dst_mac[i] = (uint8_t)i; cfg.src_mac[i] = (uint8_t)(0x80 + i); }
    for (i = 0; i < 16; i++) {
        cfg.src_ip6[i] = (uint8_t)(0x60 + i);
        cfg.dst_ip6[i] = (uint8_t)(0x70 + i);
        cfg.segs[0][i] = (uint8_t)(0x11 + i);
        cfg.segs[1][i] = (uint8_t)(0x22 + i);
        cfg.segs[2][i] = (uint8_t)(0x33 + i);
        cfg.segs[3][i] = (uint8_t)(0x44 + i);
    }
    cfg.nsegs = 4;
    cfg.hop_limit = 64;
    cfg.flow_label = 0x12345;
    /* inner IPv4 ethernet frame */
    uint8_t inner[64];
    memset(inner, 0, sizeof(inner));
    for (i = 0; i < 12; i++) inner[i] = (uint8_t)(0x40 + i);
    put16(inner + 12, 0x0800);
    inner[14] = 0x45;
    put16(inner + 16, 40);
    inner[23] = 17;
    memcpy(buf + 128, inner, 40);

    n = npu_srv6_encap(buf + 128, 128, 40, 1500, &cfg);
    CHECK(n == (int)((40 - 14) + hdr));
    CHECK(hdr == 126);
    {
        uint8_t *f = buf + 128 - (hdr - 14);
        uint8_t *ip6 = f + 14;
        uint8_t *srh = ip6 + 40;
        CHECK(f[12] == 0x86 && f[13] == 0xdd);
        CHECK((ip6[0] >> 4) == 6);
        CHECK(ip6[6] == 43);
        CHECK(memcmp(ip6 + 24, cfg.segs[0], 16) == 0);
        CHECK(srh[0] == 4);  /* inner IPv4 */
        CHECK(srh[1] == 8);  /* (8 + 64)/8 - 1 */
        CHECK(srh[2] == 4);  /* SRH routing type */
        CHECK(srh[3] == 3);  /* segments left */
        CHECK(srh[4] == 3);
        CHECK(memcmp(srh + 8, cfg.segs[3], 16) == 0);       /* Segment List[0] */
        CHECK(memcmp(srh + 8 + 48, cfg.segs[0], 16) == 0);  /* Segment List[3] */
        CHECK(memcmp(f + hdr, inner + 14, 40 - 14) == 0);
        CHECK(npu_srv6_decap(f, (uint32_t)n, &stripped) == 40 - 14);
        CHECK(stripped == hdr);
        CHECK(memcmp(f + stripped, inner + 14, 40 - 14) == 0);
        /* Verify SRH routing-type check rejects non-4 type even when NH==4. */
        srh[2] = 0;
        CHECK(npu_srv6_decap(f, (uint32_t)n, &stripped) == NPU_TUN_ERR_FORMAT);
        srh[2] = 4;
    }
    memcpy(buf + 128, inner, 40);
    CHECK(npu_srv6_encap(buf + 128, 128, 40, 100, &cfg) == NPU_TUN_ERR_MTU);
    cfg.nsegs = 5;
    CHECK(npu_srv6_encap(buf + 128, 128, 40, 1500, &cfg) == NPU_TUN_ERR_EINVAL);
}

static void test_mapt(void)
{
    uint8_t buf[1024];
    struct npu_tunnel_mapt_cfg cfg;
    uint8_t inner[64];
    uint32_t i;
    int n;
    uint32_t stripped = 0;

    memset(buf, 0, sizeof(buf));
    memset(&cfg, 0, sizeof(cfg));
    for (i = 0; i < 8; i++) { cfg.src_prefix[i] = (uint8_t)(0x20 + i); cfg.dst_prefix[i] = (uint8_t)(0x30 + i); }
    for (i = 0; i < 6; i++) { cfg.src_mac[i] = (uint8_t)i; cfg.dst_mac[i] = (uint8_t)(0x90 + i); }
    cfg.hop_limit = 64;
    memset(inner, 0, sizeof(inner));
    for (i = 0; i < 12; i++) inner[i] = (uint8_t)(0x50 + i);
    put16(inner + 12, 0x0800);
    inner[14] = 0x45;
    put16(inner + 16, 40);
    inner[23] = 17;
    put32(inner + 26, 0x0A010203u);
    put32(inner + 30, 0x0A040506u);
    put16(inner + 24, npu_ip_checksum(inner + 14, 20));
    memcpy(buf + 128, inner, 40);

    n = npu_mapt_encap(buf + 128, 128, 40, 1500, &cfg);
    CHECK(n == (40 - 14) + 54);
    {
        uint8_t *f = buf + 128 - (54 - 14);
        uint8_t *ip6 = f + 14;
        CHECK(f[12] == 0x86 && f[13] == 0xdd);
        CHECK(ip6[6] == 4);
        CHECK(memcmp(ip6 + 8, cfg.src_prefix, 8) == 0);
        CHECK(memcmp(ip6 + 24, cfg.dst_prefix, 8) == 0);
        CHECK(ip6[16] == 0x0A && ip6[17] == 0x01 && ip6[18] == 0x02 && ip6[19] == 0x03);
        CHECK(ip6[32] == 0x0A && ip6[35] == 0x06);
        CHECK(npu_mapt_decap(f, (uint32_t)n, &cfg, &stripped) == 40 - 14);
        CHECK(stripped == 54);
        CHECK(memcmp(f + stripped, inner + 14, 40 - 14) == 0);
    }
    memcpy(buf + 128, inner, 40);
    CHECK(npu_mapt_encap(buf + 128, 128, 40, 79, &cfg) == NPU_TUN_ERR_MTU);
}

/* ------------------------------------------------------------------ */
static void test_sqm_basic(void)
{
    struct npu_sqm s;
    struct npu_sqm_out out;
    uint32_t i;
    int seen[64];

    memset(seen, 0, sizeof(seen));
    for (i = 0; i < 500; i++) {
        uint8_t a[4] = { 10, 0, 0, (uint8_t)i };
        uint8_t b[4] = { 10, 0, 1, 1 };
        uint32_t h = npu_flow_hash(17, a, b, 1000, 2000, 0x1234);
        uint32_t idx = npu_flow_index(h);
        CHECK(idx < NPU_SQM_FLOWS);
        seen[idx] = 1;
    }
    {
        int distinct = 0;
        for (i = 0; i < 64; i++) distinct += seen[i];
        CHECK(distinct > 8);
    }

    npu_sqm_init(&s, 5000, 100000, 1514, 0, 64, 8);
    CHECK(npu_sqm_enqueue(&s, 0x111, 500, 3, 0) == NPU_SQM_OK);
    CHECK(npu_sqm_enqueue(&s, 0x222, 400, 3, 0) == NPU_SQM_OK);
    CHECK(s.total_pkts == 2);
    CHECK(npu_sqm_dequeue(&s, 0, &out) == 1);
    CHECK(out.cookie == 0x111 && out.len == 500 && out.flow == 3);
    CHECK(npu_sqm_dequeue(&s, 0, &out) == 1);
    CHECK(out.cookie == 0x222);
    CHECK(npu_sqm_dequeue(&s, 0, &out) == 0);
}

static void test_sqm_codel(void)
{
    struct npu_sqm s;
    struct npu_sqm_out out;

    npu_sqm_init(&s, 5000, 100000, 1514, 0, 64, 8);
    CHECK(npu_sqm_enqueue(&s, 1, 1500, 0, 0) == NPU_SQM_OK);
    CHECK(npu_sqm_enqueue(&s, 2, 1500, 0, 6000) == NPU_SQM_OK);       /* above, no drop */
    CHECK(s.flows[0].codel.first_above_us == 106000);
    CHECK(npu_sqm_enqueue(&s, 3, 1500, 0, 106000) == NPU_SQM_OK);     /* enter dropping */
    CHECK(s.flows[0].codel.dropping == 1);
    CHECK(npu_sqm_enqueue(&s, 4, 1500, 0, 206000) == NPU_SQM_DROP_AQM);
    CHECK(s.flows[0].codel.count >= 2);
    CHECK(s.aqm_drops == 1);
    CHECK(npu_sqm_dequeue(&s, 0, &out) == 1);
    (void)out;
}

static void test_sqm_wrr(void)
{
    struct npu_sqm s;
    struct npu_sqm_out out;
    uint32_t weights[NPU_SQM_CLASSES] = { 1, 3, 1, 1, 1, 1, 1, 1 };
    uint32_t i, f, c0 = 0, c1 = 0;

    npu_sqm_init(&s, 1000000, 1000000, 1000, 0, 1000, 8);
    npu_sqm_set_weights(&s, weights);
    /* 16 packets in class 0 (flows 0 and 8), 16 in class 1 (flows 1 and 9). */
    for (f = 0; f < 2; f++) {
        uint32_t flow0 = f * 8u;
        uint32_t flow1 = 1u + f * 8u;

        for (i = 0; i < 8; i++) {
            CHECK(npu_sqm_enqueue(&s, (flow0 << 8) | i, 500, flow0, 0) == NPU_SQM_OK);
            CHECK(npu_sqm_enqueue(&s, (flow1 << 8) | i, 500, flow1, 0) == NPU_SQM_OK);
        }
    }
    for (i = 0; i < 16; i++) {
        CHECK(npu_sqm_dequeue(&s, 0, &out) == 1);
        if (out.class_id == 0) c0++;
        else if (out.class_id == 1) c1++;
    }
    CHECK(c0 == 4 && c1 == 12);
}

static void test_sqm_shaper(void)
{
    struct npu_sqm s;
    struct npu_sqm_out out;
    uint32_t i, flow;
    int sent = 0;

    npu_sqm_init(&s, 1000000, 1000000, 1500, 8000000, 256, 8);
    for (flow = 0; flow < 8; flow++) {
        for (i = 0; i < 8; i++) {
            CHECK(npu_sqm_enqueue(&s, (flow << 8) | i, 1500, flow * 8u, 0) == NPU_SQM_OK);
        }
    }
    for (i = 0; i < 40; i++) {
        if (npu_sqm_dequeue(&s, 0, &out) == 1)
            sent++;
        else
            break;
    }
    CHECK(sent == 21); /* floor(32768 / 1500) */
    CHECK(npu_sqm_dequeue(&s, 0, &out) == 0);
    CHECK(npu_sqm_dequeue(&s, 1000, &out) == 1);  /* 1268 + 1000 bytes */
    CHECK(npu_sqm_dequeue(&s, 1000, &out) == 0);  /* 768 bytes left */
    CHECK(npu_sqm_dequeue(&s, 2000, &out) == 1);  /* 768 + 1000 bytes */
}

/* ------------------------------------------------------------------ */
static void test_dba(void)
{
    struct npu_dba_waterline wl[32];
    struct npu_dba_report rep[32];
    struct npu_dba_ctrl ctrl;
    uint32_t words[8];
    uint32_t active;
    uint32_t i;

    memset(wl, 0, sizeof(wl));
    memset(words, 0, sizeof(words));
    memset(&ctrl, 0, sizeof(ctrl));
    wl[0].valid = NPU_DBA_WATERLINE_MAGIC;
    wl[0].backlog_bytes = 1000;
    wl[0].min_grant_bytes = 100;
    wl[1].valid = NPU_DBA_WATERLINE_MAGIC;
    wl[1].backlog_bytes = 3000;
    wl[1].min_grant_bytes = 0;
    for (i = 0; i < 8; i++)
        words[i] = 0xFFFFFFFFu; /* all queues empty by default */
    words[0] = 0xFFFFFEFCu; /* ch0 byte 0xFC => queues 0/1 busy; ch1 0xFE => q0 busy */
    active = npu_dba_compute(wl, words, 1, 0x1234, 2000, 7, rep, &ctrl);
    CHECK(active == 2);
    CHECK(rep[0].valid && rep[1].valid);
    CHECK(rep[0].tcont == 0 && rep[1].tcont == 1);
    CHECK(rep[0].nonempty_mask == 0x03);
    CHECK(rep[1].nonempty_mask == 0x01);
    CHECK(rep[0].demand_bytes == 1000 && rep[1].demand_bytes == 3000);
    CHECK(rep[0].grant_bytes <= rep[0].demand_bytes);
    CHECK(rep[1].grant_bytes <= rep[1].demand_bytes);
    CHECK(rep[0].grant_bytes + rep[1].grant_bytes <= 2000);
    CHECK(rep[0].grant_bytes >= 100);
    CHECK(ctrl.seq == 7 && ctrl.lmg_free == 0x1234);
    CHECK(ctrl.total_demand == 4000);
    CHECK(rep[0].flags & NPU_DBA_REP_HOST_WL);
    CHECK(rep[0].flags & NPU_DBA_REP_HW_SAMPLE);

    /* Channel 2 shows queue activity but the host supplied no byte count. */
    words[0] = 0xFFFEFEFCu; /* ch2 byte = 0xFE */
    active = npu_dba_compute(wl, words, 1, 0, 0, 8, rep, &ctrl);
    CHECK(active == 3);
    CHECK(rep[2].valid == 0);
    CHECK(rep[2].flags & NPU_DBA_REP_UNMEASURED);

    /* Budget 0: grant = demand. */
    active = npu_dba_compute(wl, words, 1, 0, 0, 9, rep, &ctrl);
    CHECK(active == 3);
    CHECK(rep[0].grant_bytes == 1000 && rep[1].grant_bytes == 3000);
    (void)i;
}

/* ------------------------------------------------------------------ */
static void test_m2u(void)
{
    uint8_t frame[128];
    struct npu_m2u_sub sub;
    uint32_t i;

    memset(frame, 0, sizeof(frame));
    memset(&sub, 0, sizeof(sub));
    for (i = 0; i < 6; i++) frame[i] = (uint8_t)(0x01 + i);
    put16(frame + 12, 0x8100);
    put16(frame + 14, 0xA064); /* PCP 5, DEI 0, VID 100 */
    put16(frame + 16, 0x0800);
    frame[18] = 0x45;
    put16(frame + 20, 28);
    frame[27] = 17;
    put32(frame + 30, 0xE0000001u);
    put32(frame + 34, 0xE0000002u);
    put16(frame + 28, npu_ip_checksum(frame + 18, 20));
    sub.valid = 1;
    sub.group_id = 55;
    for (i = 0; i < 6; i++) sub.dst_mac[i] = (uint8_t)(0xA0 + i);
    sub.dst_fport = 3;
    sub.vlan_mode = 1;
    sub.vlan_id = 0x12Cu;
    sub.flags = NPU_M2U_F_REWRITE_IP;
    sub.ipv4_dst = 0x0A000001u;

    CHECK(npu_m2u_sub_matches(&sub, 55) == 1);
    CHECK(npu_m2u_sub_matches(&sub, 56) == 0);
    CHECK(npu_m2u_rewrite_frame(frame, 48, &sub) == NPU_M2U_OK);
    CHECK(frame[0] == 0xA0 && frame[5] == 0xA5);
    CHECK(frame[14] == 0xA1 && frame[15] == 0x2C); /* PCP preserved, VID 0x12C */
    CHECK(frame[16] == 0x08 && frame[17] == 0x00);
    CHECK(frame[34] == 0x0A && frame[35] == 0 && frame[36] == 0 && frame[37] == 1);
    CHECK(npu_ip_checksum(frame + 18, 20) == 0);
}

/* ------------------------------------------------------------------ */
static void test_wfo(void)
{
    struct npu_wfo_site site;
    int rc;

    memset(&site, 0, sizeof(site));
    site.valid = 1;
    site.flags = WFO_SITE_F_VALID | WFO_SITE_F_LIMIT_EN;
    site.limit_frames = 4;
    site.sent = 5;
    site.done = 1;
    rc = npu_wfo_site_decide(&site, 1500, 1000);
    CHECK(rc == WFO_DECIDE_DROP_LIMIT);
    CHECK(site.limit_drops == 1);

    memset(&site, 0, sizeof(site));
    site.valid = 1;
    site.flags = WFO_SITE_F_VALID | WFO_SITE_F_DELAY_EN;
    site.delay_us = 10000;
    site.min_q = 32;
    site.interval_us = 100000;
    site.small_len = 256;
    site.sent = 64;
    site.done = 0;
    site.oldest_us = 1000;
    rc = npu_wfo_site_decide(&site, 1500, 12000);   /* above target, arm */
    CHECK(rc == WFO_DECIDE_PASS);
    CHECK(site.first_above_us == 112000);
    rc = npu_wfo_site_decide(&site, 1500, 112000);  /* enter dropping */
    CHECK(rc == WFO_DECIDE_PASS);
    CHECK(site.dropping == 1 && site.count == 1);
    rc = npu_wfo_site_decide(&site, 1500, 212000);  /* first drop */
    CHECK(rc == WFO_DECIDE_DROP_AQM);
    CHECK(site.count == 2 && site.aqm_drops == 1);
    rc = npu_wfo_site_decide(&site, 100, 312000);   /* small frame exempt */
    CHECK(rc == WFO_DECIDE_PASS);
    rc = npu_wfo_site_decide(&site, 1500, 312000);  /* next drop schedule */
    CHECK(rc == WFO_DECIDE_DROP_AQM);

    /* Frame target alone can arm the standing queue. */
    memset(&site, 0, sizeof(site));
    site.valid = 1;
    site.flags = WFO_SITE_F_VALID | WFO_SITE_F_TARGET_EN;
    site.target_frames = 4;
    site.interval_us = 50000;
    site.sent = 10;
    site.done = 5;
    CHECK(npu_wfo_site_decide(&site, 1500, 1000) == WFO_DECIDE_PASS);
    CHECK(site.first_above_us == 51000);
    CHECK(npu_wfo_site_decide(&site, 1500, 51000) == WFO_DECIDE_PASS);
    CHECK(npu_wfo_site_decide(&site, 1500, 101000) == WFO_DECIDE_DROP_AQM);
}

/* ------------------------------------------------------------------ */
/* AN7552 2-hart shared-hart on_packet dispatch tests                */
struct dispatch_probe {
    int tunnel_calls;
    int m2u_calls;
    int sqm_calls;
    int m2u_enabled;
    uint16_t m2u_group;
};

static struct dispatch_probe g_probe;

static int probe_tunnel_on_packet(uint32_t hart_id, struct npu_pkt_desc *pkt)
{
    (void)hart_id;
    g_probe.tunnel_calls++;
    if ((pkt->tunnel_id & 0x0fu) <= 5u) {
        pkt->len = (uint16_t)(pkt->len + 50u);
        return NPU_RPC_OK;
    }
    return NPU_RPC_ENOTSUP;
}

static int probe_m2u_on_packet(uint32_t hart_id, struct npu_pkt_desc *pkt)
{
    struct npu_m2u_sub sub;

    (void)hart_id;
    g_probe.m2u_calls++;
    if (!g_probe.m2u_enabled)
        return NPU_RPC_ENOTSUP;
    memset(&sub, 0, sizeof(sub));
    sub.valid = 1;
    sub.group_id = g_probe.m2u_group;
    if (!npu_m2u_sub_matches(&sub, pkt->stag_or_gem))
        return NPU_RPC_ENOTSUP;
    return NPU_RPC_OK;
}

static int probe_sqm_on_packet(uint32_t hart_id, struct npu_pkt_desc *pkt)
{
    (void)hart_id;
    (void)pkt;
    g_probe.sqm_calls++;
    return NPU_RPC_OK;
}

static void test_dispatch_an7552(void)
{
    static const struct npu_hart_app t_app = { .name = "tunnel", .on_packet = probe_tunnel_on_packet };
    static const struct npu_hart_app m_app = { .name = "m2u", .on_packet = probe_m2u_on_packet };
    static const struct npu_hart_app s_app = { .name = "sqm", .on_packet = probe_sqm_on_packet };
    const struct npu_hart_app *apps[3] = { &t_app, &m_app, &s_app };
    uint8_t buf[256];
    struct npu_pkt_desc pkt;
    int rc;

    memset(buf, 0, sizeof(buf));

    /* Case 1: Tunnel frame claimed -> m2u and sqm MUST NOT run. */
    memset(&g_probe, 0, sizeof(g_probe));
    g_probe.m2u_enabled = 1;
    g_probe.m2u_group = 55;
    memset(&pkt, 0, sizeof(pkt));
    pkt.data = buf + 128;
    pkt.len = 64;
    pkt.tunnel_id = 0; /* VXLAN encap */
    pkt.stag_or_gem = 55;
    rc = npu_dispatch_packet(apps, 3, 1, &pkt);
    CHECK(rc == NPU_RPC_OK);
    CHECK(pkt.len == 114);
    CHECK(g_probe.tunnel_calls == 1);
    CHECK(g_probe.m2u_calls == 0);
    CHECK(g_probe.sqm_calls == 0);

    /* Case 2: Non-tunnel, matching M2U frame -> claimed by m2u; sqm skipped. */
    memset(&g_probe, 0, sizeof(g_probe));
    g_probe.m2u_enabled = 1;
    g_probe.m2u_group = 55;
    memset(&pkt, 0, sizeof(pkt));
    pkt.data = buf + 128;
    pkt.len = 64;
    pkt.tunnel_id = 0x0f; /* non-tunnel */
    pkt.stag_or_gem = 55;
    rc = npu_dispatch_packet(apps, 3, 1, &pkt);
    CHECK(rc == NPU_RPC_OK);
    CHECK(g_probe.tunnel_calls == 1);
    CHECK(g_probe.m2u_calls == 1);
    CHECK(g_probe.sqm_calls == 0);

    /* Case 3: Non-tunnel, unmatched M2U frame -> ENOTSUP falls through to sqm. */
    memset(&g_probe, 0, sizeof(g_probe));
    g_probe.m2u_enabled = 1;
    g_probe.m2u_group = 55;
    memset(&pkt, 0, sizeof(pkt));
    pkt.data = buf + 128;
    pkt.len = 64;
    pkt.tunnel_id = 0x0f;
    pkt.stag_or_gem = 99;
    rc = npu_dispatch_packet(apps, 3, 1, &pkt);
    CHECK(rc == NPU_RPC_OK);
    CHECK(g_probe.tunnel_calls == 1);
    CHECK(g_probe.m2u_calls == 1);
    CHECK(g_probe.sqm_calls == 1);

    /* Case 4: M2U disabled -> returns ENOTSUP and falls through to sqm. */
    memset(&g_probe, 0, sizeof(g_probe));
    g_probe.m2u_enabled = 0;
    g_probe.m2u_group = 55;
    memset(&pkt, 0, sizeof(pkt));
    pkt.data = buf + 128;
    pkt.len = 64;
    pkt.tunnel_id = 0x0f;
    pkt.stag_or_gem = 55;
    rc = npu_dispatch_packet(apps, 3, 1, &pkt);
    CHECK(rc == NPU_RPC_OK);
    CHECK(g_probe.tunnel_calls == 1);
    CHECK(g_probe.m2u_calls == 1);
    CHECK(g_probe.sqm_calls == 1);

    /* Case 5: Only tunnel & m2u present, no match -> returns ENOTSUP. */
    memset(&g_probe, 0, sizeof(g_probe));
    g_probe.m2u_enabled = 1;
    g_probe.m2u_group = 55;
    memset(&pkt, 0, sizeof(pkt));
    pkt.data = buf + 128;
    pkt.len = 64;
    pkt.tunnel_id = 0x0f;
    pkt.stag_or_gem = 77;
    rc = npu_dispatch_packet(apps, 2, 1, &pkt);
    CHECK(rc == NPU_RPC_ENOTSUP);
    CHECK(g_probe.tunnel_calls == 1);
    CHECK(g_probe.m2u_calls == 1);
}

_Static_assert(NPU_SHMEM_OFF_WFO_SITES == WFO_SHMEM_SITES_OFF, "layout sync");
_Static_assert(NPU_SHMEM_OFF_WFO_TX_RING == WFO_SHMEM_TX_RING_OFF, "layout sync");
_Static_assert(NPU_SHMEM_OFF_WFO_RX_RING == WFO_SHMEM_RX_RING_OFF, "layout sync");
_Static_assert(NPU_SHMEM_OFF_WFO_CTRL == WFO_SHMEM_CTRL_OFF, "layout sync");

int main(void)
{
    test_vxlan();
    test_srv6();
    test_mapt();
    test_sqm_basic();
    test_sqm_codel();
    test_sqm_wrr();
    test_sqm_shaper();
    test_dba();
    test_m2u();
    test_wfo();
    test_dispatch_an7552();
    printf("test_algo: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
