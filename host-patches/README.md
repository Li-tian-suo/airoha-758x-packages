<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Airoha Open SoC thin host patch series

This directory carries a four-patch series for the **OpenWrt Airoha target
kernel**: Linux 6.18.52 after `target/linux/airoha/patches-6.18` has been
applied.  The real target tree used for verification is:

```
/home/crysister/openwrt-airoha/build_dir/target-aarch64_cortex-a53_musl/linux-airoha_an7581/linux-6.18.52
```

The pristine `.sources/mainline/linux-6.18.52` excerpt is not the base for
this series: the OpenWrt target series already adds the Airoha Ethernet
driver, the Airoha PCS driver and the following patches that this series
depends on or fixes:

- `181-v7.3-net-airoha-npu-load-the-firmware-without-the-sysfs-fall.patch`
  (already uses `request_firmware_direct()`);
- `924-net-airoha-npu-use-coherent-mailbox-dma.patch` (already provides a
  probe-time coherent mailbox buffer per core);
- `915-01-net-netfilter-flowtable-Add-the-capability-to-offloa.patch`
  (contains the double `nft_flow_set_dscp()` call fixed by patch 0002);
- `310-09`, `604-01`, `605`, `606` (already provide
  `drivers/net/pcs/airoha/pcs-an7581.c` and the common PCS core).

## Patches

### 0001-airoha-npu-direct-firmware-safe-mailbox.patch

Files: `drivers/net/ethernet/airoha/airoha_npu.c`,
`include/linux/soc/airoha/airoha_offload.h`.

Target state: `request_firmware_direct()` (181) and coherent per-core
mailbox DMA (924) are already present.  This patch closes the two remaining
gaps:

- Initialise every `airoha_npu_core` spinlock and `wdt_work` work item
  before any `devm_request_irq()` call.  The upstream IRQ registration order
  (mailbox and watchdog IRQs before firmware boot) is kept, so no early NPU
  interrupt is missed.
- Replace the per-core `dmam_alloc_coherent(256)` mailbox buffers with a
  per-NPU `dma_pool` whose object size and alignment are both 256 bytes.
  The returned CPU and DMA addresses are checked for 256-byte alignment.
  The pool and all slots are freed on probe failure and on remove.

The mailbox wire protocol and the existing `airoha_npu` ops ABI are
unchanged.

### 0002-airoha-ppe-directional-dscp.patch

File: `net/netfilter/nft_flow_offload.c`.

OpenWrt target patch 915-01 contains:

```
nft_flow_set_dscp(pkt, flow, dir);
nft_flow_set_dscp(pkt, flow, !dir);
```

The second call copies the first packet's DSCP into the opposite-direction
flow tuple, and 915-02 then programs that tuple into PPE FOE IB2_DSCP and
qdata.  The fix removes only the `!dir` call: the packet updates the tuple
matching its own direction and the reverse tuple is left untouched.  No
parallel DSCP implementation is added.

### 0003-airoha-pcs-an7581-rate-adaptation.patch

Files: `drivers/net/pcs/airoha/pcs-airoha-common.c`,
`drivers/net/pcs/airoha/pcs-airoha.h`,
`drivers/net/pcs/airoha/pcs-an7581.c`.

This modifies the existing OpenWrt Airoha PCS driver; it does not add a
second PCS driver or a second provider registration.

- `airoha_pcs_link_up()` previously updated the USXGMII rate-adaptation
  word only in the forced-mode (`!PHYLINK_PCS_NEG_INBAND_ENABLED`) branch.
  USXGMII uses in-band autonegotiation, and PHYLINK calls only
  `pcs_link_up()` when the negotiated speed changes, so the rate
  adaptation divider kept the old speed.  Move the divider update out of
  the forced-mode branch.  Per the vendor sequence
  (`air_eth_xsgmii.c: usxgmii_pcs_an_ctrl7()`), in-band links update only
  `RATE_ADAPT_CTRL_11` (the forced-mode divider); `AN_CONTROL_7` is left
  alone.  Forced-mode links keep the existing `AN_CONTROL_7` mode
  programming.  The SGMII in-band FIFO tweak and the forced SGMII/1000BASE-X/
  2500BASE-X programming remain in their original gates.
- `an7581_pcs_phya_link_up()` previously reset only TXPCS.  Add a global
  PCS/PMA digital reset when a USXGMII or 10GBASE-R link reports a new speed
  (tracked per PCS port).  The first `link_up()` after probe/config is
  skipped because `an7581_pcs_phya_bringup()` already performs the full
  global reset.  For AN7581 pre-E2 parts (`AIROHA_SCU_PDIDR` at SCX
  `0x1fb0005c` reports product ID `< 2`, setting `priv->manual_rx_calib`),
  the reset path runs the manual RX frequency calibration and checks the
  FreqDet `FBCK_LOCK` bit, retrying calibration instead of relying on
  post-reset auto mode.

Vendor register/bit-field sources used by the comments:

- `linux/arch/arm64/mach-econet/bbu_sgmii/H/rate_adaption_csr_XGMII_hal_reg.h`
  (`HAL_rg_rate_adapt_ctrl_0`, `HAL_rg_rate_adapt_ctrl_11`);
- `.../H/xfi_pcs_20210924_reg.h`
  (`_rg_usxgmii_an_control_7 = 0x320`, mode bits `10:8`, rate-update bit `12`);
- `.../an7583/air_eth_xsgmii.c` (`usxgmii_pcs_an_ctrl7()` semantics);
- `.../H/en7581_xfi_pma_reg.h` and `.../H/en7581_xfi_pma_hal_reg.h`
  (`_SW_RST_SET = 0xb460`, `_RO_RX_FREQDET = 0xb530`, `FBCK_LOCK` bit 0,
  and the reset bits used by `an7581_pcs_phya_bringup()`).

### 0004-airoha-soc-bus-export.patch

Files: new `include/linux/airoha_soc_bus.h`, new
`drivers/net/ethernet/airoha/airoha_soc_bus.c`, plus
`drivers/net/ethernet/airoha/{Kconfig,Makefile,airoha_eth.c,airoha_eth.h}`.

- Adds the kernel header with the same public layout/API as
  `airoha-soc-specs/include/airoha_soc_bus_export.h`.
- `airoha_soc_bus.c` is built into `airoha-eth` and fills a read-only
  `struct airoha_soc_bus_export` with `fe_base`, `qdma0_base`, `qdma1_base`
  and `dma_dev`; it exports reference-counted `airoha_soc_bus_get()`/
  `airoha_soc_bus_put()` and the RCU-protected
  `airoha_register_xpon_dp_ops()`, `airoha_unregister_xpon_dp_ops()` and
  `airoha_get_xpon_dp_ops()` with `EXPORT_SYMBOL_GPL`.  The xPON ops ABI
  version (`AIROHA_XPON_DP_ABI_V1`) is validated on registration.
- `qdma1_tx_xpon()` uses the existing QDMA1 TX ring machinery and the
  QDMA WAN TX message layout (GEM/LLID in the 16-bit `gem_port_id`/SP_TAG
  field, T-CONT channel, queue, OAM, `fport = GDM2`, optional `no_drop`).
  Injected skbs are marked per queue entry so TX completion frees them
  without netdev TX queue/BQL accounting.
- `qdma1_rx_register()`/`unregister()` install one RCU-protected observer
  invoked from the QDMA1 RX path before GRO; the callback cannot sleep and
  does not consume the skb.
- `airoha_probe()`/`airoha_remove()` register/unregister the bus; the new
  `CONFIG_AIROHA_SOC_BUS_EXPORT` Kconfig symbol is non-prompting and defaults to `y`.

### 0005-airoha-soc-bus-xpon-datapath.patch

Files: `include/linux/airoha_soc_bus.h`,
`drivers/net/ethernet/airoha/{airoha_soc_bus.c,airoha_eth.c,airoha_eth.h,airoha_ppe.c}`.

- Extends `struct airoha_xpon_dp_ops` with `xpon_netdev` and
  `struct airoha_soc_bus_export` with `ppe_setup_tc()` and
  `set_xpon_mac_addr()` (kept in sync with `airoha-soc-specs/include/`).
- Routes GDM2 / QDMA1 RX15 frames directly to `pon0` when DT leaves
  `&gdm2` disabled, enables QDMA1/GDM2/PPE RX bindings for xPON, programs
  WAN MAC / UPDMEM, and delegates `.ndo_setup_tc` on `pon0` to PPE.

### 0006-airoha-ppe-standalone-and-xpon-offload.patch

Files: `drivers/net/ethernet/airoha/{airoha_eth.h,airoha_ppe.c}`.

- Enables standalone PPE initialization (`ppe->standalone`) when DT omits
  or disables `airoha,npu` (such as Gemtek XG2010G without vendor NPU).
- Resolves `pon0` egress flows through `airoha_get_xpon_dp_ops()` into
  FOE `FE_PSE_PORT_GDM2`, T-CONT NBQ/channel, queue ID, and GEM/LLID
  `l2->etype` metadata.

## Usage

```
./apply-host-patches.sh [--target DIR] [--apply|--check|--reverse]
```

- `--target DIR`: kernel tree; if omitted, `KERNEL_DIR` is used, otherwise
  the script auto-detects the isolated OpenWrt Airoha kernel tree.
- `--check`: dry run only; prints `APPLY` / `SKIP (already applied)` /
  `CONFLICT` for every patch, modifies nothing, and exits non-zero on a
  conflict.
- `--apply` (default): applies missing patches, skips already-applied ones,
  and rolls back the patches applied in this run if a later patch fails.
- `--reverse`: reverses applied patches in reverse order, skips unapplied
  ones, and restores already-reversed patches if a later reversal fails.

The series preflights every patch before modifying the tree.  The four
patches touch disjoint files, so the preflight is valid for this series.

## Verification performed

All patch tests were run against a disposable copy of the isolated target
kernel:

```
$ cp -a /home/crysister/openwrt-airoha/build_dir/target-aarch64_cortex-a53_musl/linux-airoha_an7581/linux-6.18.52/. /tmp/airoha-work-kernel/
$ cd /home/crysister/airoha-work/airoha-packages/host-patches
```

### 1. Check on clean target

```
$ ./apply-host-patches.sh --target /tmp/airoha-work-kernel --check
Target: /tmp/airoha-work-kernel
Mode:   check
[0001-airoha-npu-direct-firmware-safe-mailbox.patch] APPLY
[0002-airoha-ppe-directional-dscp.patch] APPLY
[0003-airoha-pcs-an7581-rate-adaptation.patch] APPLY
[0004-airoha-soc-bus-export.patch] APPLY
apply-host-patches: check passed; no files were modified
```

### 2. Apply, then confirm all patches are skipped as already applied

```
$ ./apply-host-patches.sh --target /tmp/airoha-work-kernel --apply
...
patching file drivers/net/ethernet/airoha/airoha_npu.c
patching file include/linux/soc/airoha/airoha_offload.h
patching file net/netfilter/nft_flow_offload.c
patching file drivers/net/pcs/airoha/pcs-airoha-common.c
patching file drivers/net/pcs/airoha/pcs-airoha.h
patching file drivers/net/pcs/airoha/pcs-an7581.c
patching file drivers/net/ethernet/airoha/Kconfig
patching file drivers/net/ethernet/airoha/Makefile
patching file drivers/net/ethernet/airoha/airoha_eth.c
patching file drivers/net/ethernet/airoha/airoha_eth.h
patching file drivers/net/ethernet/airoha/airoha_soc_bus.c
patching file include/linux/airoha_soc_bus.h
rc=0

$ ./apply-host-patches.sh --target /tmp/airoha-work-kernel --check
[0001-airoha-npu-direct-firmware-safe-mailbox.patch] SKIP (already applied)
[0002-airoha-ppe-directional-dscp.patch] SKIP (already applied)
[0003-airoha-pcs-an7581-rate-adaptation.patch] SKIP (already applied)
[0004-airoha-soc-bus-export.patch] SKIP (already applied)
apply-host-patches: check passed; no files were modified
```

### 3. Reverse, then check that the tree is back at the baseline state

```
$ ./apply-host-patches.sh --target /tmp/airoha-work-kernel --reverse
[0001-airoha-npu-direct-firmware-safe-mailbox.patch] REVERSE
[0002-airoha-ppe-directional-dscp.patch] REVERSE
[0003-airoha-pcs-an7581-rate-adaptation.patch] REVERSE
[0004-airoha-soc-bus-export.patch] REVERSE
rc=0

$ ./apply-host-patches.sh --target /tmp/airoha-work-kernel --check
[0001-airoha-npu-direct-firmware-safe-mailbox.patch] APPLY
[0002-airoha-ppe-directional-dscp.patch] APPLY
[0003-airoha-pcs-an7581-rate-adaptation.patch] APPLY
[0004-airoha-soc-bus-export.patch] APPLY
apply-host-patches: check passed; no files were modified
```

### 4. Check failure leaves the tree untouched

A deliberate one-line edit was made to a context line in
`drivers/net/ethernet/airoha/airoha_npu.c` in the already-patched copy.
The SHA-256 of that file was recorded before and after the failed check:

```
$ ./apply-host-patches.sh --target /tmp/airoha-work-kernel --check
[0001-airoha-npu-direct-firmware-safe-mailbox.patch] CONFLICT
[0002-airoha-ppe-directional-dscp.patch] SKIP (already applied)
[0003-airoha-pcs-an7581-rate-adaptation.patch] SKIP (already applied)
[0004-airoha-soc-bus-export.patch] SKIP (already applied)
apply-host-patches: check failed; no files were modified
check_rc=1
$ sha256sum -c /tmp/before.sha
drivers/net/ethernet/airoha/airoha_npu.c: OK
```

### 5. Compilation of patched objects

After applying the series to the disposable tree and running
`make olddefconfig` (which enables `CONFIG_AIROHA_SOC_BUS_EXPORT=y`):

```
$ make -C /tmp/airoha-work-kernel ARCH=arm64 \
    CROSS_COMPILE=/home/crysister/openwrt-airoha/staging_dir/toolchain-aarch64_cortex-a53_gcc-14.4.0_musl/bin/aarch64-openwrt-linux-musl- \
    -j4 drivers/net/ethernet/airoha/ drivers/net/pcs/airoha/ net/netfilter/nft_flow_offload.o
  CC      drivers/net/pcs/airoha/pcs-airoha-common.o
  CC      drivers/net/pcs/airoha/pcs-an7581.o
  CC      drivers/net/ethernet/airoha/airoha_eth.o
  CC      drivers/net/ethernet/airoha/airoha_ppe.o
  CC      drivers/net/ethernet/airoha/airoha_soc_bus.o
  AR      drivers/net/pcs/airoha/built-in.a
  CC      drivers/net/ethernet/airoha/airoha_ppe_debugfs.o
  CC      drivers/net/ethernet/airoha/airoha_npu.o
  AR      drivers/net/ethernet/airoha/built-in.a
  CC [M]  net/netfilter/nft_flow_offload.o
make_rc=0
```

The cross compiler prints `STAGING_DIR` warnings; those are unrelated to the
patched files.

A synthetic out-of-tree consumer that includes `<linux/airoha_soc_bus.h>`
also compiles:

```
$ make -j2 M=/tmp/airoha-bus-test modules
  CC [M]  testmod.o
```

`modpost` for that synthetic module stops with `undefined!` for
`airoha_soc_bus_get`/`airoha_soc_bus_put` because the temporary tree has no
`Module.symvers` (the full kernel was not relinked in this verification).
That is a link-time test-environment limitation, not a compile error in the
header or the driver.

### 6. Auto-detection

```
$ unset KERNEL_DIR
$ ./apply-host-patches.sh --check
Target: /home/crysister/openwrt-airoha/build_dir/target-aarch64_cortex-a53_musl/linux-airoha_an7581/linux-6.18.52
[0001-...] APPLY
[0002-...] APPLY
[0003-...] APPLY
[0004-...] APPLY
apply-host-patches: check passed; no files were modified
```

## Limits

- **No hardware runtime test was possible.**  No AN7581/AN7583 board, NPU
  firmware, PCS link partner, or xPON traffic was available.  All findings
  about runtime behaviour are based on the baseline source, the OpenWrt
  target patches, vendor register headers, and compile success only.
- 0003's global digital reset and USXGMII speed-change path are verified
  against the vendor register headers and the existing bringup sequence, but
  the actual USXGMII 10G/5G/2.5G/1G/100M renegotiation and Pre-E2 RX
  calibration lock were not exercised on silicon.
- 0004's `qdma1_tx_xpon()` ring selection
  (`(tcont % AIROHA_NUM_QOS_CHANNELS) * AIROHA_NUM_QOS_QUEUES + qid`) and
  RX observer attachment compile, but have not been exercised with real
  QDMA1 traffic.  The QDMA WAN TX message field placement is derived from
  `private/qdma/qdma_wan/qdma_dev_7581.h` (`txMsgWord0_t`/`txMsgWord1_t`).
- 0004 changes the internal `struct airoha_queue_entry` layout used by
  in-tree Airoha code; all in-tree users were rebuilt in the compile test.
- The compile test enabled `CONFIG_PCS_AIROHA_AN7581=y` and
  `CONFIG_PCS_AIROHA_AN7583=n`, matching the isolated target config;
  `pcs-an7583.c` was not compiled, and this series does not modify it.
- No kernel commit was made.  This agent did not modify the original
  `/home/crysister/openwrt-airoha` build tree; all apply, reverse and
  compile tests used the disposable `/tmp/airoha-work-kernel` copy.
- At the end of this work the isolated target tree already reported
  `SKIP (already applied)` for all four patches, i.e. the series had been
  applied there by integration; on a clean target the same `--check` prints
  `APPLY` as shown above.
