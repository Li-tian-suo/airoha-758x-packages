# airoha-packages — Open SoC Enablement Stack Clean-Room Scaffold

Clean-room, zero-proprietary-contamination hardware specification headers, cross-layer contracts,
6/8-hart RISC-V 32-bit `OpenNPU` bare-metal microkernel skeleton, and ABI verification suite
for **Airoha AN7581 (EN7581) / AN7583 / AN7552 (EN7552)** on Linux 6.18+ (OpenWrt / ImmortalWrt).

## Directory Layout (1:1 `rtl9617c-packages` Submodule Feed Style)

- `airoha-soc-specs/include/` — Clean-room C11 hardware truth headers (`_Static_assert` verified):
  - `airoha_soc_map.h` — Full MMIO physical map, GICv3 SPI IRQs, PSE Force-Port IDs (`fpidx`)
  - `airoha_foe_hw.h` — 80-byte Little-Endian PPE1/PPE2 FOE structs (`L2_BRIDGE`, `IPV4_HNAPT`, `IPV6_5T`)
  - `airoha_ifc_hw.h` — Hardware 64-TCAM + Dual-LUT Ingress Frame Classifier CSRs & 16B `FERxMsg`
  - `airoha_qdma_hw.h` — QDMA0 (LAN `0x1fb54000`) & QDMA1 (WAN `0x1fb56000`) descriptors, LMGR & trTCM
  - `airoha_npu_mbox.h` — 256B-aligned Non-Coherent DMA Mailbox ABI (`MBQ0..8`, `MIB0..31`, DBA/Tunnel/WFO)
  - `airoha_xpon_contract.h` — RCU contract between `kmod-airoha-xpon` and `kmod-airoha-ppe-ext` + 7-step T-CONT drain
- `airoha-npu-firmware/` — Multi-hart RV32IMAC bare-metal microkernel (`npu_an758x.ld`, `Makefile`, `src/`)
- `airoha-dataplane-core/` — Out-of-tree kernel module package skeleton (`Makefile`, VIP & Port2-IQ self-heal spec)
- `airoha-pon-control/` — Native Rust OMCI + C11 OAM + SoC CLI package skeleton
- `tests/verify_abi.c` — Host C11 compile-time & runtime byte-offset verification gate
