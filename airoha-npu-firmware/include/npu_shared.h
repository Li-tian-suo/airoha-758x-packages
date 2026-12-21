/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * OpenNPU shared SRAM (0x1e900000) ABI.
 *
 * The first fields intentionally keep the layout of the original skeleton:
 * hart heartbeat[8] at +0x00, chip_family/+0x20, chip_rev/+0x24,
 * mbox_rx_cnt[8] at +0x28.  The host driver reads the heartbeat array at the
 * base of the 64 KiB NPU shared SRAM (spec section 3.2).
 *
 * All tables are little-endian 32-bit words.  Host-owned configuration
 * fields are documented at each structure; firmware-owned counters are
 * written by the firmware only.
 */
#ifndef NPU_SHARED_H
#define NPU_SHARED_H

#include <stdint.h>
#include <stddef.h>

#define NPU_SHMEM_BASE_ARM          0x1E900000u
#define NPU_SHMEM_BASE_NPU          0x3E900000u
#ifdef __riscv
#define NPU_SHMEM_BASE              NPU_SHMEM_BASE_NPU
#else
#define NPU_SHMEM_BASE              NPU_SHMEM_BASE_ARM
#endif
#define NPU_SHMEM_SIZE              0x00008000u /* 32 KiB Data SRAM on AN7581 */
#define NPU_SHMEM_MAGIC             0x4F4E5055u /* "ONPU" */
#define NPU_SHMEM_ABI_VERSION       1u
#define NPU_BOOT_SYNC_MAGIC         0x424F4F54u /* "BOOT" */

/* QDMA-independent shared table sizes */
#define NPU_DBA_TCONTS              32u
#define NPU_DBA_WATERLINE_MAGIC     0x4442574Cu /* "DBWL" in a valid entry */
#define NPU_DBA_CTRL_MAGIC          0x44424131u /* "DBA1" */
#define NPU_M2U_SUBS                64u
#define NPU_M2U_POOL_BUFFERS        16u
#define NPU_M2U_BUFFER_SIZE         1600u
#define NPU_M2U_CTRL_MAGIC          0x4D325531u /* "M2U1" */
#define NPU_SQM_CTRL_MAGIC          0x53514D31u /* "SQM1" */
#define NPU_PKT_OUT_DEPTH           16u
#define NPU_HARTS_MAX               8u

/* Host-filled per-T-CONT waterline.  Host sets valid = NPU_DBA_WATERLINE_MAGIC. */
struct npu_dba_waterline {
    uint32_t valid;            /* NPU_DBA_WATERLINE_MAGIC when filled */
    uint32_t backlog_bytes;    /* bytes queued for this T-CONT (host view) */
    uint32_t queue_mask;       /* host hint: bit q set when queue q non-empty */
    uint32_t min_grant_bytes;  /* optional fixed/assured grant hint */
};

/* Firmware-generated DBA assistance record (host reads). */
struct npu_dba_report {
    uint32_t valid;
    uint32_t tcont;
    uint32_t seq;
    uint32_t backlog_bytes;
    uint32_t demand_bytes;
    uint32_t grant_bytes;
    uint32_t nonempty_mask;    /* from QDMA1 CHNL_QUEUE_EMPTY: bit q = queue has frames */
    uint32_t flags;            /* bits below */
};
#define NPU_DBA_REP_HOST_WL      (1u << 0) /* host waterline used for this T-CONT */
#define NPU_DBA_REP_HW_SAMPLE    (1u << 1) /* QDMA empty-bitmap sample valid */
#define NPU_DBA_REP_IDLE         (1u << 2)
#define NPU_DBA_REP_UNMEASURED   (1u << 3) /* hw reports activity, no host bytes */
#define NPU_DBA_REP_BUDGET_CAP   (1u << 4)

struct npu_dba_ctrl {
    uint32_t magic;            /* NPU_DBA_CTRL_MAGIC when host config valid */
    uint32_t enabled;          /* host: 0/1 sample and report */
    uint32_t budget_bytes;     /* host: per-round assistance budget */
    uint32_t seq;              /* firmware: report generation counter */
    uint32_t samples;          /* firmware: poll samples performed */
    uint32_t active_tconts;    /* firmware: last active count */
    uint32_t total_demand;     /* firmware: last total demand bytes */
    uint32_t total_grant;      /* firmware: last total suggested grant bytes */
    uint32_t lmg_free;         /* firmware: last QDMA1 LMGR free counter */
    uint32_t flags;            /* firmware: bit0 sampled, bit1 no host table */
    uint32_t reserved[6];
};

/* Host-filled IPTV multicast-to-unicast subscriber. */
struct npu_m2u_sub {
    uint32_t valid;            /* 1 = entry active */
    uint32_t group_id;         /* matches npu_pkt_desc.stag_or_gem */
    uint8_t  dst_mac[6];       /* rewritten destination MAC */
    uint8_t  dst_fport;        /* rewritten destination PSE port */
    uint8_t  vlan_mode;        /* 0 = keep, 1 = replace VID of existing tag */
    uint16_t vlan_id;          /* 12-bit VID */
    uint16_t flags;            /* NPU_M2U_F_* */
    uint32_t ipv4_dst;         /* network byte order, used with REWRITE_IP */
    uint32_t hits;             /* firmware: frames emitted to this subscriber */
    uint32_t reserved;
};
#define NPU_M2U_F_REWRITE_IP     (1u << 0)

struct npu_m2u_ctrl {
    uint32_t magic;            /* NPU_M2U_CTRL_MAGIC */
    uint32_t enabled;          /* host: 1 = process packets */
    uint32_t seq;              /* firmware: last processed sequence */
    uint32_t duplicates;       /* firmware: emitted duplicates */
    uint32_t drop_nobuf;       /* firmware: no shared pool buffer */
    uint32_t drop_ring;        /* firmware: pkt_out ring full */
    uint32_t unmatched;        /* firmware: no subscriber matched */
    uint32_t reserved[9];
};

/* Shared per-hart packet egress descriptor ring (software handoff). */
struct npu_pkt_out {
    uint32_t cookie;
    uint32_t data_ptr;         /* NPU physical address of frame data */
    uint32_t len;
    uint32_t seq;
    uint8_t  src_fport;
    uint8_t  dst_fport;
    uint8_t  channel;
    uint8_t  qid;
    uint16_t stag_or_gem;
    uint8_t  tunnel_id;
    uint8_t  flags;            /* bit0 = valid, cleared by consumer */
    uint32_t reserved[2];
};
#define NPU_PKTOUT_F_VALID       (1u << 0)
#define NPU_PKTOUT_COOKIE_M2U    0x4D320000u

/* SQM configuration (host writes; firmware snapshots each tick). */
struct npu_sqm_ctrl {
    uint32_t magic;            /* NPU_SQM_CTRL_MAGIC */
    uint32_t enabled;
    uint32_t shaper_bps;       /* 0 = shaping off */
    uint32_t quantum_bytes;    /* DRR quantum per flow */
    uint32_t weights[8];       /* WRR weights for qid 0..7, 0 treated as 1 */
    uint32_t target_us;        /* CoDel target, default 5000 */
    uint32_t interval_us;      /* CoDel interval, default 100000 */
    uint32_t limit_pkts;       /* total queue limit, default 256 */
    uint32_t flow_limit_pkts;  /* per-flow limit, default 8 */
};

/* Per-hart non-blocking completion queue drained by hart 0 onto MBQ8. */
struct npu_notify_q {
    volatile uint32_t head;
    volatile uint32_t tail;
    volatile uint32_t reserved[2];
    struct {
        volatile uint32_t arg;  /* mboxArg with func_id + ret_status, done=0 */
        volatile uint32_t len;
    } entries[4];
    uint8_t pad[16];
};
_Static_assert(sizeof(struct npu_notify_q) == 64, "notify queue is 64B");

struct npu_shared {
    /* --- offsets fixed by the original skeleton and spec section 3.2 --- */
    volatile uint32_t hart_heartbeat[NPU_HARTS_MAX];  /* 0x0000 */
    volatile uint32_t chip_family;                    /* 0x0020 */
    volatile uint32_t chip_rev;                       /* 0x0024 */
    volatile uint32_t mbox_rx_cnt[NPU_HARTS_MAX];     /* 0x0028 */
    volatile uint32_t mbox_notify_cnt[NPU_HARTS_MAX]; /* 0x0048 */
    volatile uint32_t ready_mask;                     /* 0x0068 */
    volatile uint32_t boot_sync;                      /* 0x006c */
    volatile uint32_t magic;                          /* 0x0070 */
    volatile uint32_t abi_version;                    /* 0x0074 */
    volatile uint32_t active_harts;                   /* 0x0078 */
    volatile uint32_t wifi_profile;                   /* 0x007c */
    volatile uint32_t role_id[NPU_HARTS_MAX];         /* 0x0080 */
    volatile uint32_t last_status[NPU_HARTS_MAX];     /* 0x00a0 */
    volatile uint32_t last_func[NPU_HARTS_MAX];       /* 0x00c0 */
    volatile uint32_t notify_dropped[NPU_HARTS_MAX];  /* 0x00e0 */
    volatile uint32_t traps[NPU_HARTS_MAX];           /* 0x0100 */
    volatile uint32_t last_mcause[NPU_HARTS_MAX];     /* 0x0120 */
    volatile uint32_t last_mepc[NPU_HARTS_MAX];       /* 0x0140 */
    volatile uint32_t apps_count[NPU_HARTS_MAX];      /* 0x0160 */
    struct npu_notify_q notify_q[NPU_HARTS_MAX];      /* 0x0180..0x037f */
    volatile uint32_t busy_pct_x10[NPU_HARTS_MAX];      /* 0x0380..0x039f: 0..1000 (0.0%..100.0%) */
    volatile uint32_t busy_cycles_last[NPU_HARTS_MAX];  /* 0x03a0..0x03bf */
    volatile uint32_t total_cycles_last[NPU_HARTS_MAX]; /* 0x03c0..0x03df */
    uint8_t pad0[0x0400 - 0x03e0];

    /* --- DBA tables --- */
    struct npu_dba_waterline dba_wl[NPU_DBA_TCONTS];  /* 0x0400..0x05ff */
    struct npu_dba_report dba_rep[NPU_DBA_TCONTS];    /* 0x0600..0x09ff */
    struct npu_dba_ctrl dba_ctrl;                     /* 0x0a00..0x0a3f */

    /* --- M2U tables --- */
    struct npu_m2u_sub m2u_subs[NPU_M2U_SUBS];        /* 0x0a40..0x123f */
    struct npu_m2u_ctrl m2u_ctrl;                     /* 0x1240..0x127f */

    /* --- per-hart egress descriptor ring --- */
    struct npu_pkt_out pkt_out[NPU_HARTS_MAX][NPU_PKT_OUT_DEPTH]; /* 0x1280..0x227f */

    /* --- WFO region (layout mirrored in airoha-soc-specs/include/wfo_layout.h & airoha-758x-wfo) --- */
    uint8_t wfo_region[0x3F80 - 0x2280];              /* 0x2280..0x3f7f */

    /* --- SQM config --- */
    struct npu_sqm_ctrl sqm_ctrl;                     /* 0x3f80..0x3fbf */
    uint8_t pad1[0x4000 - 0x3fc0];
} __attribute__((aligned(64)));

_Static_assert(offsetof(struct npu_shared, chip_family) == 0x0020, "ABI");
_Static_assert(offsetof(struct npu_shared, chip_rev) == 0x0024, "ABI");
_Static_assert(offsetof(struct npu_shared, mbox_rx_cnt) == 0x0028, "ABI");
_Static_assert(offsetof(struct npu_shared, mbox_notify_cnt) == 0x0048, "ABI");
_Static_assert(offsetof(struct npu_shared, boot_sync) == 0x006c, "ABI");
_Static_assert(offsetof(struct npu_shared, magic) == 0x0070, "ABI");
_Static_assert(offsetof(struct npu_shared, role_id) == 0x0080, "ABI");
_Static_assert(offsetof(struct npu_shared, notify_q) == 0x0180, "ABI");
_Static_assert(offsetof(struct npu_shared, busy_pct_x10) == 0x0380, "ABI");
_Static_assert(offsetof(struct npu_shared, busy_cycles_last) == 0x03a0, "ABI");
_Static_assert(offsetof(struct npu_shared, total_cycles_last) == 0x03c0, "ABI");
_Static_assert(offsetof(struct npu_shared, dba_wl) == 0x0400, "ABI");
_Static_assert(offsetof(struct npu_shared, dba_rep) == 0x0600, "ABI");
_Static_assert(offsetof(struct npu_shared, dba_ctrl) == 0x0a00, "ABI");
_Static_assert(offsetof(struct npu_shared, m2u_subs) == 0x0a40, "ABI");
_Static_assert(offsetof(struct npu_shared, m2u_ctrl) == 0x1240, "ABI");
_Static_assert(offsetof(struct npu_shared, pkt_out) == 0x1280, "ABI");
_Static_assert(offsetof(struct npu_shared, wfo_region) == 0x2280, "ABI");
_Static_assert(offsetof(struct npu_shared, sqm_ctrl) == 0x3f80, "ABI");
_Static_assert(sizeof(struct npu_shared) == 0x4000, "shared ABI size");

/* WFO region sub-offsets, kept in sync with wfo_layout.h. */
#define NPU_SHMEM_OFF_WFO_SITES     0x2280u
#define NPU_SHMEM_OFF_WFO_TX_RING   0x2E80u
#define NPU_SHMEM_OFF_WFO_RX_RING   0x3680u
#define NPU_SHMEM_OFF_WFO_CTRL      0x3E80u

/* Linker-placed packet copy pool (NOLOAD, 16 * 1600 bytes in 480 KiB main SRAM). */
#define NPU_M2U_POOL_PHYS_ARM       0x1E800000u
#define NPU_M2U_POOL_PHYS_NPU       0x3E800000u
#ifdef __riscv
#define NPU_M2U_POOL_PHYS           NPU_M2U_POOL_PHYS_NPU
#else
#define NPU_M2U_POOL_PHYS           NPU_M2U_POOL_PHYS_ARM
#endif

/* Role identifiers recorded in npu_shared.role_id[hart]. */
enum npu_role_id { /* matches enum airoha_npu_role in airoha_netlink_uapi.h */
    NPU_ROLE_IDLE = 0,
    NPU_ROLE_SUPERVISOR = 1,
    NPU_ROLE_WFO_RX = 2,
    NPU_ROLE_WFO_TX = 3,
    NPU_ROLE_DBA = 4,
    NPU_ROLE_TUNNEL = 5,
    NPU_ROLE_M2U = 6,
    NPU_ROLE_SQM = 7,
    NPU_ROLE_TR471 = 8,
    NPU_ROLE_DPI = 9,
    NPU_ROLE_CUSTOM = 9,
    NPU_ROLE_SQM_DL = 10,
    NPU_ROLE_TUNNEL_DECAP = 11,
};
#define NPU_ROLE_MAX NPU_ROLE_TUNNEL_DECAP

#endif /* NPU_SHARED_H */
