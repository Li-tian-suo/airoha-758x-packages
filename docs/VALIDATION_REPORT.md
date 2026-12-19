<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Airoha Open SoC Enablement — validation report

Date: 2026-12-17
Workspace: `/home/crysister/airoha-work/airoha-packages` (native ext4 under
WSL2 Ubuntu 24.04, kernel 6.18.33.2-microsoft-standard-WSL2).

This report separates what was actually executed from what requires the
AN7581/AN7583/AN7552 hardware. No board was available in this session.

## Environment

- Host `gcc` 13.3, `clang` 18, `riscv64-unknown-elf-gcc` 13.2,
  `rustc`/`cargo` 1.99.1 with the `aarch64-unknown-linux-musl` std target,
  Node 18.19 and `msgfmt` for LuCI/PO static checks.
- Isolated OpenWrt validation tree:
  `/home/crysister/openwrt-airoha` (Airoha `an7581` target, profile
  `airoha_an7581-evb`, Linux 6.18.52, 2026-10-13 OpenWrt snapshot).
- Mainline/target baseline: the OpenWrt Airoha `patches-6.18` series, which
  already adds the Airoha Ethernet/PCS drivers, PCS speed handling, coherent
  NPU mailbox DMA and NPU direct-firmware loading.
- The four `host-patches/` patches were applied to the validation kernel
  tree. The kernel was rebuilt with
  `CONFIG_AIROHA_SOC_BUS_EXPORT=y` and `CONFIG_HWMON=m`; the OpenWrt
  `target/linux/compile` target completed successfully.

## Results

| Area | Command / evidence | Result |
| --- | --- | --- |
| Clean-room gate | `bash scripts/check_cleanroom.sh` | PASS — banned symbols, 150-file SPDX coverage, C11 ABI asserts, SoC/step-reset guard |
| Firmware builds | `make SOC=AN7552 WIFI=NOWIFI`, `SOC=AN7583 WIFI=MT7992`, `SOC=AN7581 WIFI=NOWIFI` | PASS |
| Firmware size | `npu_rv32.bin` sizes | AN7552 11,396 B; AN7583 13,892 B; AN7581 11,396 B (limit 49,152 B) |
| Firmware shared image | `npu_data.bin` | 16,384 B initialized image at 0x1e900000 |
| Firmware algorithms | `make -C airoha-npu-firmware test` | `test_algo: 720 checks, 0 failures` |
| Rust host tests | `cargo test` in `airoha-pon-control/airoha-omcid` | 34 library + 3 CLI tests pass |
| Rust target | `cargo check --target aarch64-unknown-linux-musl` | PASS |
| Rust C11-adjacent static checks | `cargo check --tests` | PASS |
| C userspace | `gcc -std=c11 -Wall -Wextra -Werror` via component Makefiles | PASS for `airoha-oamd` and `airoha-soc-ctl` |
| Host self-test | `scripts/airoha-torture-selftest.sh --host` | PASS=10 FAIL=0 SKIP=0; M1 static/build gate complete |
| Host patch dry-run | `host-patches/apply-host-patches.sh --check` on the validation kernel | SKIP (already applied), check passed |
| Full kernel build | OpenWrt `target/linux/compile` with the four patches | PASS |
| Kernel modules | clean OpenWrt package build | 8 modules PASS: npu, ifc-qos, ppe-ext, eip93, wfo, bosa, pon-phy, xpon |
| Firmware package | OpenWrt `airoha-npu-firmware` clean build | PASS |
| Userspace packages | clean OpenWrt build | 4 packages PASS: common, omcid, oamd, soc-ctl |
| LuCI packages | clean OpenWrt build | 6 packages PASS: pon, npu, qos-v2, iptv-v2, multiwan, ftrr |
| Register headers | shared library under `airoha-soc-specs/include` | PASS — IFC TCAM, PPE, EIP93, xPON, BOSA and PON-PHY register definitions promoted; module headers are thin local interface wrappers |
| LuCI static checks | agent-side JSON, JS syntax/minify, ucode compile, `msgfmt`, PO msgid set diff | PASS for the six app packages |
| Device torture modes | M2/M3/M4 on real silicon | NOT RUN — no target hardware |

The OpenWrt build used host `cargo` with the installed musl target
(`RUST_CARGO=/home/crysister/.cargo/bin/cargo`) because cargo was not in the
non-interactive OpenWrt PATH. The package Makefile exposes `RUST_CARGO` so a
build host can point at its Rust installation; the selftest adds
`$HOME/.cargo/bin` when present.

The isolated test tree had the local LuCI feed linked in addition to the
Airoha feed. The OpenWrt package output is under
`bin/targets/airoha/an7581/packages/` and
`bin/packages/aarch64_cortex-a53/airoha/`.

## Hardware acceptance still required

M2 (LAN/WAN/line-rate with CPU softirq budget), M3 (O5 registration and
LAN-to-PON L2/L3 offload with four-core idle >= 96%) and M4 (72-hour PT flood,
fault-injection cycles and microburst descriptor recovery) are real-silicon
gates. The self-test harness implements them and was exercised against mock
CLI/iperf3/flowgen processes and local sockets only; mock results are not
hardware evidence. Run the device-mode script on a board before treating M2–M4
as accepted.

## Known implementation limits found during validation

1. **PPE cache command:** the vendor `ra_nat_ic_dis.h` marks cache as not
   supported on these SoCs and `PPE + 0x320` is the SRAM entry data window.
   The driver does not write `0x4100` there; it uses the SRAM indirect window
   and coherent DMA sync. All vendor `CAH_CTRL` call sites are guarded by
   `!PPE_CACHE_NOT_SUPPORT`, and the `CLEAR_ALL` command has no vendor call
   site. This deliberately deviates from the spec sentence that requests a CAH
   cache clear.
2. **QDMA HWFWD pool:** the Airoha DT reserves 32 MiB (QDMA0) / 16 MiB
   (QDMA1), so the mainline QDMA driver obtains a 16K descriptor pool with
   its 2 KiB/1 KiB payloads. The 11-bit per-channel PSE threshold fields do
   not have a verified unit mapping for the 25% figure; that cap is not
   programmed. `HWFWD_LOW_THRH` is set to 256.
3. **QoS shaper/queue stats:** `SET_SHAPER` and `GET_QUEUE_STATS` return
   `-EOPNOTSUPP`; WRR weight updates, IFC rules, counters, VIP cage and DPI
   classification are implemented. The DPI `RATE_KBPS` value is stored and
   reported but not enforced by a verified hardware shaper.
4. **WFO silicon rings:** the generic site table, CoDel and TX/RX descriptor
   rings are implemented. Eagle/Kite RRO/TDMA hardware ring sequences are
   explicitly refused as unsupported rather than faked. TR-471 is not
   implemented and the NPU firmware packet path is not wired to PSE `FP_NPU`.
5. **NPU:** firmware mailbox and micro-app algorithms are implemented and
   unit-tested. The firmware polls mailbox state (PLIC is not connected), DBA
   byte waterlines come from the host shared table (no per-T-CONT hardware
   watermark register), and no real-silicon boot was performed.
6. **EIP-93:** AES ECB/CBC/CTR via the Linux Crypto API is implemented and
   compile-checked. ahash and XFRM/IPsec ESP are not registered.
7. **xPON:** the seven-step T-CONT drain and netlink/xPON DP ops are present.
   The XG(S) stop address follows the spec with a verified SDK fallback; the
   EN7581 EPON `e_glb_sts1` offset and bits use the SDK truth. BOSA calibration
   parsing for UX3363/UX3320/GN28L95 is based on the clean-room TLV format
   because the SDK has no usable register map for those modules; EN7572 is
   the reference profile. PLOAM uplink registration ACKs are not complete.
8. **LuCI:** the six apps built, but source-MAC hardware binding and the IPTV
   multicast group table are not backed by CLI/driver commands yet. QDMA
   weight/shaper current values are unavailable for the same reason. LuCI was
   not exercised in a real browser/zh-CN session on a board.
9. **Host patches:** the OpenWrt target series already carried the direct
   firmware and coherent mailbox changes; patch 0001 closes the remaining
   INIT_WORK ordering and 256-byte alignment, patch 0002 removes the exact
   double-DSCP clobber, patch 0003 updates PCS rate adaptation/reset and
   patch 0004 exports the bus/RCU ops. They are compile/dry-run verified but
   were not executed on silicon.
10. **OpenWrt config note:** `CONFIG_AIROHA_SOC_BUS_EXPORT` is a non-prompting
    `default y` symbol. `CONFIG_HWMON=m` is required by `kmod-airoha-bosa`
    (the package depends on `kmod-hwmon-core`). The test kernel additionally
    had these values set when the package build was run.

The detailed register evidence and the spec-versus-SDK discrepancies are in
[HARDWARE_NOTES.md](HARDWARE_NOTES.md). The test harness contract and device
procedure are in [SELFTEST.md](SELFTEST.md) and the CLI/JSON ABI is in
[COMMON_CONTRACT.md](COMMON_CONTRACT.md).