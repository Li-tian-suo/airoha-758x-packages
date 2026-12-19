<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Hardware facts verified against the read-only SDK

The workspace spec is the architectural contract. While implementing the
clean-room headers, three register areas were cross-checked against the vendor
SDK. The clean-room headers keep the spec names where they are required, and
add the vendor-verified aliases/helpers so a driver can program the real
silicon without guessing. No vendor implementation code was copied.

## QDMA

Vendor source: `private/qdma/qdma_lan/qdma_reg_7583.h` (the WAN copy matches).

- `QDMA_CSR_PSE_BUF_USAGE_CFG` is `base + 0x1028` (line 305) and
  `...CFG1` is `base + 0x10d0` (line 306), not the low `0x90/0x94` values
  that appeared in the Wave-1 scaffold. The scaffold header was corrected.
- The free-descriptor / LMGR status word is `QDMA_CSR_DBG_LMGR_STATUS` at
  `base + 0x10f0` (line 334). The minimum status is at `0x110c`. The
  architectural name `AIROHA_QDMA_LMGR_FREE_DSCP_CNT` now resolves to
  `0x10f0`; the spec's shorthand `+0x0f0` refers to an unrelated flow
  counter-group register and must not be used for descriptor recovery.
- Queue-close is `base + 0x00a0 + (channel & 0xfc)` (line 247), with four
  channels per 32-bit register and eight disable bits per channel.
- `QDMA_CSR_HWFWD_LOW_THRH` is `base + 0x1004` (line 292).
- TX WRR mode/weight registers are `0x1020/0x1024`; a weight write uses
  `RWCMD` bit 31, `DONE` bit 30, channel in bits 23:19, queue in bits 18:16,
  and the weight in bits 15:0.
- `QDMA0 = 0x1fb54000` and `QDMA1 = 0x1fb56000` are shown by the branch
  selection at `qdma_reg_7580.h:87-99`, which also includes the older
  `0x1fb55000` variant.

## IFC UDF selectors

Vendor source: `private/ifc/ifc_glb.h`.

- `FE_IFC_UDF_CFG` packs two 16-bit selectors per 32-bit register
  (`FE_IFC_UDF(i)` in the vendor file is `base + 0x20 + (i << 2)` but the
  accessors at lines 184-187 use `i >> 1`). The public helper
  `AIROHA_FE_IFC_UDF_PAIR_REG(i)` reflects the accessor convention.
- Base selector shift is `(i & 1) << 4` (line 159) and the 14-bit offset
  shift is `2 + ((i & 1) << 4)` (line 161).
- The architectural 64-bit IFC counter ID register is
  `FE_IFC_BASE + 0x40 + (idx / 8) * 4` (line 125), matching
  `AIROHA_FE_IFC_CNT_ID_REG()`.

## NPU power saving

Vendor sources: `private/npu/host/npu_rv32.c` lines 325-334 and
`linux/arch/arm64/mach-econet/ecnt_scu.c:1120`.

- The NPU clock gates used by the vendor NOWIFI power-save path are on the
  chip-SCU page `0x1fa20000`: `+0x1e4` bit 4, `+0x1ec` bit 20 and `+0x204`
  bits 15:12, all cleared to gate.
- NPU SRAM bank gates are on the cluster page: `+0x08` mask `0x10f` and
  `+0x18` mask `0x03030303`.
- The vendor code maps `0x1ec11000` as the NPU SCU page but does not program
  clocks through it in the reference tree. The clean-room code therefore
  programs the verified chip-SCU/cluster registers and leaves the NPU SCU page
  reserved for documented future controls. No bits were invented there.

## PON MAC stop registers and the spec ambiguity

- The GPON/XG(S) MBI stop bit is bit 8 of `0x1fb64160` for the GPON
  block; this matches the vendor `fe.c` reset sequence and the spec.
- The XG-PON register header describes an `MBI_MPI_STOP` block at
  `0x1fb65004` with `mbi_tx_stop` at bit 8
  (`xgpon_mac_reg_c_header.h:4588-4602`); the spec 2.3 sequence names
  `0x1fb65160`. Both facts are represented:
  `AIROHA_XGPON_MAC_DRAIN_REG` implements the spec sequence and
  `AIROHA_XGPON_MBI_MPI_STOP_V2_REG` exposes the header-defined alias.
  A board bring-up must confirm which address is decoded by the target
  stepping before enabling the stop path.
- EN7581 EPON puts `e_glb_cfg` at block+0x0, `e_glb_cfg2` at +0x4 and
  `e_glb_sts1` at +0x8. The stop status bits are txmbi bit26 / txmpi
  bit28 (`xepon_mac_c_header_en7581.h:126-131`). The shared header and the
  xPON/PPE drivers use the EN7581 SDK layout; the spec's `e_glb_sts1` +0x4
  and bits 28/30 cannot all be true for this block and are retained only as
  a documented discrepancy for board bring-up.

## PPE table, cache and QDMA PSE-buffer limits

Vendor sources: `private/hw_nat/foe_fdb_7581_64Byte.h`,
`foe_fdb_7583.h`, `frame_engine.h` and `ra_nat_ic_dis.h`.

- `foe_fdb_7581_64Byte.h` and `foe_fdb_7583.h` keep the table enables in
  `PPE_TB_HASH_CFG` (0x250): SRAM bit0, DRAM bit16, SRAM hash1 bit8,
  hash mode shifts 12/4/20. The 31/30/29 layout belongs to the EN7580
  80-byte header. The shared `airoha_foe_hw.h` was corrected accordingly.
- `ra_nat_ic_dis.h:17` defines `PPE_CACHE_NOT_SUPPORT` as
  `isEN7580 || isEN7523 || isEN7581 || isAN7552 || isAN7583`; the ARM64
  chip predicates are in `linux/arch/arm64/include/asm/tc3162/tc3162.h:207-209`.
  The vendor header has two address blocks:
  `frame_engine.h:218-227` names the EN7580 window
  `SRAM_CTRL=0x31c`, `SRAM_ENTRY_BASE=0x320`, while
  `frame_engine.h:229-245` names the older 7520/7512/7522/7516
  `CAH_CTRL=0x320` and its tag/line/data aliases. `ppe2_reg.h:103-114`
  repeats the SRAM names for PPE2.
- All SDK call sites of `CAH_CTRL` are under `!PPE_CACHE_NOT_SUPPORT`:
  `ra_nat_wifi.c:217-231`, `ra_nat_cust.c:2625-2637` and
  `ra_nat_cust.c:2949-2961`. `ra_nat_entry.c:6797-6801` guards the cache
  flag helpers, and `hwnat_ioctl.c:570` returns early for cache dumps.
  `PPE_CACHE_CMD_CLEAR_ALL` is only defined at `frame_engine.h:74`; a
  full-SDK search finds no call site. The spec pseudo-code name
  `airoha_ppe_cache_flush_index()` also has no implementation in the SDK or
  mainline tree.
- Mainline `airoha_regs.h:347-355` maps 0x31c/0x320 as
  `REG_PPE_RAM_CTRL`/`REG_PPE_RAM_BASE`; `airoha_ppe.c:704-716` and
  `airoha_ppe.c:751-769` use that window to read and commit SRAM FOE
  entries. Writing 0x4100 to 0x320 is therefore a write into the SRAM
  data window, not a cache command, and has no cache-clear effect. The
  ppe-ext commit path uses the SRAM indirect window and
  `dma_wmb()`/`dma_sync_single_for_device()`; it does not issue the
  spec's `CAH_CTRL` clear. A board-level diff test remains the only way
  to rule out an undocumented cache effect outside the SDK.
- `QDMA_CSR_PSE_BUF_USAGE_CFG1` fields are 11 bits (`0x7ff`). The spec's
  `0x1000 / 0x2e00 / 0x3999` values do not fit and were not truncated into
  the register. The host QDMA driver owns the descriptor DMA pool and LMGR
  initialization, so ppe-ext only writes the verified HWFWD low threshold
  (256) and the flow-control/estimate bits. The Airoha OpenWrt DT reserves
  32 MiB for qdma0 and 16 MiB for qdma1, which the mainline driver divides
  by the 2 KiB/1 KiB payload to obtain a 16K HWFWD descriptor pool. The
  11-bit per-channel/total PSE threshold fields still have no verified unit
  mapping for the spec's 25% value, so that cap is not programmed.

## FE / PSE evidence used by the watchdog

Vendor source: `private/fe/fe_reg_en7512.h`.

- `FE_BASE + 0x158` is `PSE_PORT_Q_USE_STA2`, with `P2_IQ_PCNT` in bits
  30:16.
- `FE_BASE + 0x04` is `FE_RST_GLO`; GDMA1/2 `FWD_CFG` are at `+0x500`
  and `+0x1500`, and TX channel enables at `+0x524` and `+0x1524`.
- GDMA2 RX counters are at `FE_BASE + 0x1600` (`OKCNT +0x48`,
  `OVDROPCNT +0x54`).

These offsets are now named in `airoha-soc-specs/include/airoha_hw_extra.h`.

## What is not verified here

No AN7581/AN7583/AN7552 board was available to this build session. All
hardware-facing code is compile-checked only. The values above are source
evidence, not runtime proof; bring-up must validate the ambiguous PON MAC
addresses and stop-status bits before treating a hardware test as passed.