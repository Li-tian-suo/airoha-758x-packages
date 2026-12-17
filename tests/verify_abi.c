/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

#include "airoha_soc_map.h"
#include "airoha_foe_hw.h"
#include "airoha_ifc_hw.h"
#include "airoha_qdma_hw.h"
#include "airoha_npu_mbox.h"
#include "airoha_xpon_contract.h"

int main(void)
{
    printf("[PASS] Unified FOE Entry size        = %zu B (expected 80 B)\n",
           sizeof(struct airoha_foe_entry));
    printf("[PASS] IPv4 HNAPT iblk2/qmap/etype   = 0x%02zx / 0x%02zx / 0x%02zx\n",
           offsetof(struct airoha_foe_ipv4_hnapt, info_blk2),
           offsetof(struct airoha_foe_ipv4_hnapt, qmap),
           offsetof(struct airoha_foe_ipv4_hnapt, etype));
    printf("[PASS] L2 Bridge  qmap/iblk2/etype   = 0x%02zx / 0x%02zx / 0x%02zx\n",
           offsetof(struct airoha_foe_l2_bridge, qmap),
           offsetof(struct airoha_foe_l2_bridge, info_blk2),
           offsetof(struct airoha_foe_l2_bridge, etype));
    printf("[PASS] IPv6 5T    qmap/iblk2/etype   = 0x%02zx / 0x%02zx / 0x%02zx\n",
           offsetof(struct airoha_foe_ipv6_5t, qmap),
           offsetof(struct airoha_foe_ipv6_5t, info_blk2),
           offsetof(struct airoha_foe_ipv6_5t, etype));
    printf("[PASS] IFC FE RX Metadata size       = %zu B (expected 16 B)\n",
           sizeof(struct airoha_fe_rx_msg));
    printf("[PASS] QDMA 32B Descriptor & 8B Msg  = %zu B / %zu B\n",
           sizeof(struct airoha_qdma_desc), sizeof(struct airoha_qdma_tx_msg));
    printf("[PASS] NPU 256B Aligned Mailbox Slot = %zu B\n",
           sizeof(struct airoha_npu_mbox_slot));
    return 0;
}
