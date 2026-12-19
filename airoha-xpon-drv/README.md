<!-- SPDX-License-Identifier: GPL-2.0-only -->
# airoha-xpon-drv — clean-room xPON, PON PHY and BOSA kernel modules

Three out-of-tree modules for Airoha AN7581 / AN7583 / AN7552 on Linux 6.18:

| Package | Module | Source |
| --- | --- | --- |
| `kmod-airoha-bosa` | `airoha-bosa.ko` | `src/bosa_sif.c`, `src/bosa_nvmem.c`, `src/airoha_bosa.c` |
| `kmod-airoha-pon-phy` | `airoha-pon-phy.ko` | `src/pon_phy.c`, `src/pon_phy_sync.c` |
| `kmod-airoha-xpon` | `airoha-xpon.ko` | `src/xpon_main.c`, `src/xpon_tcont.c`, `src/xpon_netlink.c` |

The OpenWrt `Makefile` defines the three `KernelPackage` sections, each
guarded by `DEPENDS:=@TARGET_airoha`.  All sources carry
`SPDX-License-Identifier: GPL-2.0-only`.

## Building / syntax checking

Out-of-tree build against the host 6.8 headers (the real target is 6.18):

```sh
make -C /usr/src/linux-headers-6.8.0-155-generic \
     M=/home/crysister/airoha-work/airoha-packages/airoha-xpon-drv/src modules
```

`src/compat/` supplies kernel-only replacements for `<stdint.h>` and
`<stdbool.h>` because the shared clean-room headers in
`airoha-soc-specs/include/` are also compiled by host C11 tools and the
kernel build uses `-nostdinc`.  No shared header is modified.

The shared clean-room gate:

```sh
bash /home/crysister/airoha-work/airoha-packages/scripts/check_cleanroom.sh
```

## Device tree binding

### BOSA (`airoha,airoha-bosa`, `airoha,an7581-bosa`, ...)

```dts
bosa: bosa@1fbf8000 {
    compatible = "airoha,an7581-bosa";
    reg = <0x1fbf8000 0x100>;
    clock-frequency = <100000>;          /* optional, default 100 kHz */
    nvmem-cells = <&bosa_cal>;
    nvmem-cell-names = "bosa";
};
```

The SIF I2C master is at `0x1fbf8000` and addresses the module at A0h
(7-bit `0x50`) and A2h (`0x51`).  The NVMEM `bosa` cell format is defined in
`src/bosa_nvmem.h`: a 16-byte little-endian header
(`magic "BOSA"`, version 1, vendor 0..3 = UX3363/UX3320/GN28L95/EN7572,
header length 16, payload length, CRC-32 over the payload) followed by
TLVs `{__le16 type; __le16 len; u8 value[len]}`.  Numeric TLV payloads are
4 bytes.  No per-board calibration data is stored in Git.

The driver synthesises a per-channel linear table
`physical = ((raw * gain_q16) >> 16) + offset_phys` from the TLV gain and
offset records.  Temperature is signed; Vcc/bias/TX/RX are unsigned.
If the CRC, required TLVs or range checks fail, calibration is marked
invalid and TX stays locked.

hwmon attributes (`airoha_bosa`): `temp1_input` (mC), `in0_input` (mV),
`curr1_input` (mA, hwmon ABI), `power1_input` (TX, uW), `power2_input`
(RX, uW), `tx_disable`, `bosa_vendor`, `calibration_valid`.
The GET_BOSA netlink reply reports bias in microamps.

TX_DISABLE lockout: probe asserts the software flag and the A2h byte 110
soft-disable bit (`0x40`).  `tx_disable=0` is accepted only when the
calibration table is valid; the driver clears the software flag and bit 6,
then verifies that the hardware state bit 7 is clear, restoring the software
lockout on failure.

`kmod-airoha-bosa` exports `airoha_bosa_get_ops()`; the GET_BOSA handler of
the `airoha_xpon` Generic Netlink family in `kmod-airoha-xpon` resolves that
provider through `symbol_get()` (there is one netlink family only, so the
BOSA module never registers a duplicate "airoha_xpon" family).

### PON PHY (`airoha,an7581-pon-phy`, `airoha,an7583-pon-phy`, `airoha,an7552-pon-phy`)

The driver maps the 8 KiB digital window at `0x1faf0000` and the per-SoC
PON/XFI ANA/PMA pages.  Every digital access checks
`airoha_pon_phy_dig_offset_valid()` so the documented `0x000..0x0fc` hole is
never touched.  `set_mode`, `start_sync`, `burst_calibrate` and `get_status`
are exported through `airoha_pon_phy_get_ops()`; kmod-airoha-xpon resolves
that with `symbol_get()`.  The delayed-work state machine polls synchronisation
and commits burst calibration (round-trip delay for GPON/1G-EPON, burst
adjustment for XG(S)-PON, start/end span for 10G-EPON).

### xPON MAC (`airoha,airoha-xpon-mac`, `airoha,an7581-xpon-mac`, ...)

```dts
xpon: xpon@1fb60000 {
    compatible = "airoha,an7581-xpon-mac";
    reg = <0x1fb60000 0x8000>;
    interrupts = <GIC_SPI 42 IRQ_TYPE_LEVEL_HIGH>;
    airoha,netdev-name = "pon0";          /* optional */
    airoha,tcont-table = <0 1 100 1>;     /* ch gem vid flags, optional */
    airoha,omci-channel = <0>;            /* optional */
    airoha,omci-gem = <1>;                /* optional */
};
```

`airoha,tcont-table` is a u32 array in groups of four:
`channel (0..31)`, `gem_or_llid (12/16-bit)`, `outer_vid (0..4095)`,
`flags` (bit0 = valid, bits 10:8 = default QDMA1 queue, bit7 = pbit override
enable, bits 6:4 = override P-bit).  PLOAM Assign_Alloc-ID/Deassign_Alloc-ID
messages then add/remove channels at runtime.

The netdev is `pon0` unless `airoha,netdev-name` is supplied.  TX uses the
host bus `qdma1_tx_xpon()` hook; RX is accounted through
`qdma1_rx_register()`.  A raw frame with EtherType `0x88e5` on the netdev is
routed to the OMCI T-CONT/GEM with `oam=true, nodrop=true` (user-space OMCI
path); normal frames resolve via outer VLAN.

The GIC SPI 42 interrupt is requested as a threaded IRQ; the handler reads
and clears the active engine's interrupt status, consumes the PLOAM FIFO for
GPON/XG(S)-PON (Assign Alloc-ID, Assign ONU-ID, Deactivate, Disable Serial
Number) and handles MPCP discovery/LLID/timeout bits for EPON.

## T-CONT retirement (spec 2.3)

`src/xpon_tcont.c` implements the mandatory order:

1. fence `tconts[ch].valid = false`;
2. close all 8 queues through `AIROHA_QDMA_QUEUE_CLOSE_REG(ch)` /
   `AIROHA_QDMA_QUEUE_CLOSE_MASK(ch)`;
3. call `airoha_ppe_evict_tcont()` (resolved through `symbol_get`);
4. bounded 5 ms drain wait (observing `AIROHA_QDMA_LMGR_FREE_DSCP_CNT` at
   `0x10f0`, stable-two-samples or deadline);
5. assert MBI+MPI TX stop and poll both stop-done bits:
   GPON `0x1fb64160`, XG(S) spec `0x1fb65160` with verified `0x1fb65004`
   fallback, EPON `e_glb_cfg` at `0x1fb66000` + `e_glb_sts1` at `0x1fb66008`;
6. rewrite T-CONT/GEM tables only while stopped (GPON 12-bit T-CONT/GEM,
   XG 14-bit T-CONT and 16-bit GEM command interface);
7. release the stop, reopen the queues, publish the final valid state.

No reset register is written anywhere in this path.  Key rotation uses the
same drain (begin/finish) around the GPON shadow-key switch or the XG(S)-PON
AES key slot write before emitting `KEY_ROTATED`.

## Generic Netlink "airoha_xpon" (ABI v1)

Success replies contain only xpon-specific top-level attributes.  The common
`AIROHA_NL_A_*` enum is not mixed in because its ids 1/2/3 overlap the xpon
attrs.  Errors set extack text and return `-errno` (standard `NLMSG_ERROR`;
enable `NETLINK_EXT_ACK` for the text).

| Command | Request attrs | Reply attrs |
| --- | --- | --- |
| `GET_STATE` | — | `MODE`, `LINE_STATE`, `PLOAM_STATE`, `NETDEV`, `TX_DISABLE` |
| `SET_MODE` | `MODE` u32 0..6 | `MODE` |
| `SET_AUTH` | `LOID`, `PASSWORD`, `SERIAL_NUMBER` (8B), `REG_ID`, `VENDOR` (any subset) | `AUTH_VALID` |
| `GET_AUTH` | — | `LOID`, `PASSWORD`, `SERIAL_NUMBER`, `REG_ID`, `VENDOR`, `AUTH_VALID` |
| `GET_TCONTS` | — | 32 repeated groups in channel order: `TCONT`, `GEM_OR_LLID`, `OUTER_VID`, `TCONT_VALID` |
| `GET_STATS` | — | `LINE_STATE`, `TX_PACKETS`, `TX_BYTES`, `RX_PACKETS`, `RX_BYTES` (u64) |
| `SET_TX_DISABLE` | `TX_DISABLE` u8 | `TX_DISABLE` |
| `GET_BOSA` | — | `BOSA_VENDOR`, `TEMPERATURE_MC` s32, `VOLTAGE_MV`, `BIAS_UA`, `TX_POWER_UW`, `RX_POWER_UW`, `TX_DISABLE` |
| `PLOAM_KEY_ROTATE` | optional `KEY_SLOT` u32 (0/1) | `KEY_SLOT` = new active slot |
| `EVENT` | optional `EVENT` u32 1..4 | `EVENT`; with attr dispatches that event to the multicast group, without attr returns the last event |

Multicast group `events` carries `EVENT` plus context attrs (`LINE_STATE` for
LINE_UP/LINE_DOWN, `TCONT`+`GEM_OR_LLID` for TCONT_RETIRED, `KEY_SLOT` for
KEY_ROTATED).  Write commands and `GET_AUTH` require `CAP_NET_ADMIN`.

## Verification status

- Host-header compile/syntax check: see the report delivered with the task.
- `scripts/check_cleanroom.sh`: see the report.
- No hardware validation was performed.  All hardware behaviour claims are
  from the cited SDK headers/offsets and clean-room design; the XG(S)
  drain register (`0x1fb65160` vs verified `0x1fb65004`) and the EN7581
  EPON stop-done location (`0x1fb66008`, bits 26/28 vs the shared header's
  `+0x0004`, bits 28/30) need on-hardware confirmation.
