/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * MFUNC_TUNNEL: VXLAN, 4-segment SRv6 and MAP-T transforms on packet
 * descriptors (hart 4; PSE FP_NPU / Port 6 ingress path is a future bridge
 * integration, on_packet is the real transform entry point).
 *
 * pkt->tunnel_id low nibble selects the operation:
 *   0 VXLAN encap, 1 VXLAN decap, 2 SRv6 encap, 3 SRv6 decap,
 *   4 MAP-T encap, 5 MAP-T decap.
 * Encapsulation requires 128 bytes of accessible headroom before pkt->data
 * (largest case: 4-segment SRv6, 14+40+8+64 = 126 bytes).
 */
#include "npu_internal.h"
#include "algo_tunnel.h"

#define TUNNEL_CMD_SET_VXLAN 0u
#define TUNNEL_CMD_SET_SRV6  1u
#define TUNNEL_CMD_SET_MAPT  2u
#define TUNNEL_CMD_SET_MTU   3u
#define TUNNEL_CMD_GET_STATS 4u

struct tunnel_stats {
    uint32_t encap_ok;
    uint32_t decap_ok;
    uint32_t mtu_errors;
    uint32_t fmt_errors;
    uint32_t room_errors;
};

static struct npu_tunnel_vxlan_cfg g_vxlan;
static struct npu_tunnel_srv6_cfg g_srv6;
static struct npu_tunnel_mapt_cfg g_mapt;
static uint32_t g_mtu;
static struct tunnel_stats g_stats;

static int tunnel_init(uint32_t hart_id)
{
    (void)hart_id;
    g_vxlan.src_port = 49152u;
    g_vxlan.dst_port = 4789u;
    g_vxlan.ttl = 64u;
    g_vxlan.vni = 0u;
    g_srv6.nsegs = 1u;
    g_srv6.hop_limit = 64u;
    g_mapt.ttl = 64u;
    g_mapt.hop_limit = 64u;
    g_mtu = NPU_TUN_MTU_DEFAULT;
    g_stats.encap_ok = 0;
    g_stats.decap_ok = 0;
    g_stats.mtu_errors = 0;
    g_stats.fmt_errors = 0;
    g_stats.room_errors = 0;
    return NPU_RPC_OK;
}

static int tunnel_on_mbox(uint32_t hart_id, void *payload, uint16_t len)
{
    struct airoha_npu_mbox_slot *slot = (struct airoha_npu_mbox_slot *)payload;

    (void)hart_id;
    if (!slot || len > sizeof(slot->payload))
        return NPU_RPC_EINVAL;
    switch (slot->cmd_opcode) {
    case TUNNEL_CMD_SET_VXLAN:
        if (len < sizeof(g_vxlan))
            return NPU_RPC_EINVAL;
        memcpy(&g_vxlan, slot->payload, sizeof(g_vxlan));
        slot->payload_bytes = 0u;
        return NPU_RPC_OK;
    case TUNNEL_CMD_SET_SRV6:
        if (len < sizeof(g_srv6))
            return NPU_RPC_EINVAL;
        memcpy(&g_srv6, slot->payload, sizeof(g_srv6));
        if (g_srv6.nsegs == 0u || g_srv6.nsegs > NPU_SRV6_MAX_SEGS)
            return NPU_RPC_EINVAL;
        slot->payload_bytes = 0u;
        return NPU_RPC_OK;
    case TUNNEL_CMD_SET_MAPT:
        if (len < sizeof(g_mapt))
            return NPU_RPC_EINVAL;
        memcpy(&g_mapt, slot->payload, sizeof(g_mapt));
        slot->payload_bytes = 0u;
        return NPU_RPC_OK;
    case TUNNEL_CMD_SET_MTU: {
        uint32_t *p = (uint32_t *)slot->payload;

        if (len < 4u)
            return NPU_RPC_EINVAL;
        if (p[0] < 576u || p[0] > 9216u)
            return NPU_RPC_EINVAL;
        g_mtu = p[0];
        slot->payload_bytes = 0u;
        return NPU_RPC_OK;
    }
    case TUNNEL_CMD_GET_STATS: {
        struct tunnel_stats *out = (struct tunnel_stats *)slot->payload;

        *out = g_stats;
        slot->payload_bytes = sizeof(*out);
        return NPU_RPC_OK;
    }
    default:
        return NPU_RPC_ENOTSUP;
    }
}

static int tunnel_on_packet(uint32_t hart_id, struct npu_pkt_desc *pkt)
{
    uint32_t op;
    uint32_t stripped = 0;
    int rc;

    (void)hart_id;
    if (!pkt || !pkt->data)
        return NPU_RPC_EINVAL;
    op = pkt->tunnel_id & 0x0fu;
    switch (op) {
    case 0u:
        rc = npu_vxlan_encap(pkt->data, 128u, pkt->len, g_mtu, &g_vxlan);
        if (rc < 0) {
            if (rc == NPU_TUN_ERR_MTU)
                g_stats.mtu_errors++;
            else
                g_stats.room_errors++;
            return NPU_RPC_EINVAL;
        }
        pkt->data -= NPU_VXLAN_HDR_LEN;
        pkt->len = (uint16_t)rc;
        g_stats.encap_ok++;
        return NPU_RPC_OK;
    case 1u:
        rc = npu_vxlan_decap(pkt->data, pkt->len, &g_vxlan, &stripped);
        if (rc < 0) {
            g_stats.fmt_errors++;
            return NPU_RPC_EINVAL;
        }
        pkt->data += stripped;
        pkt->len = (uint16_t)rc;
        g_stats.decap_ok++;
        return NPU_RPC_OK;
    case 2u:
        rc = npu_srv6_encap(pkt->data, 128u, pkt->len, g_mtu, &g_srv6);
        if (rc < 0) {
            if (rc == NPU_TUN_ERR_MTU)
                g_stats.mtu_errors++;
            else
                g_stats.room_errors++;
            return NPU_RPC_EINVAL;
        }
        pkt->data -= (NPU_SRV6_TOTAL(g_srv6.nsegs) - 14u);
        pkt->len = (uint16_t)rc;
        g_stats.encap_ok++;
        return NPU_RPC_OK;
    case 3u:
        rc = npu_srv6_decap(pkt->data, pkt->len, &stripped);
        if (rc < 0) {
            g_stats.fmt_errors++;
            return NPU_RPC_EINVAL;
        }
        pkt->data += stripped;
        pkt->len = (uint16_t)rc;
        g_stats.decap_ok++;
        return NPU_RPC_OK;
    case 4u:
        rc = npu_mapt_encap(pkt->data, 128u, pkt->len, g_mtu, &g_mapt);
        if (rc < 0) {
            if (rc == NPU_TUN_ERR_MTU)
                g_stats.mtu_errors++;
            else
                g_stats.room_errors++;
            return NPU_RPC_EINVAL;
        }
        pkt->data -= (NPU_MAPT_HDR_LEN - 14u);
        pkt->len = (uint16_t)rc;
        g_stats.encap_ok++;
        return NPU_RPC_OK;
    case 5u:
        rc = npu_mapt_decap(pkt->data, pkt->len, &g_mapt, &stripped);
        if (rc < 0) {
            g_stats.fmt_errors++;
            return NPU_RPC_EINVAL;
        }
        pkt->data += stripped;
        pkt->len = (uint16_t)rc;
        g_stats.decap_ok++;
        return NPU_RPC_OK;
    default:
        return NPU_RPC_ENOTSUP;
    }
}

static const struct npu_hart_app tunnel_app = {
    .name = "tunnel",
    .preferred_hart = 4,
    .mbox_func_id = AIROHA_MFUNC_TUNNEL,
    .init = tunnel_init,
    .on_mbox = tunnel_on_mbox,
    .on_packet = tunnel_on_packet,
    .poll_tick = 0,
};
NPU_APP_EXPORT(tunnel, &tunnel_app);
