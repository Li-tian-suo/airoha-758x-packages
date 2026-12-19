<!-- SPDX-License-Identifier: GPL-2.0-only OR MIT -->
# airoha-npu-wfo — clean-room WiFi 6/7 WFO (WED/RRO) protocol and station CoDel

Two cooperating parts:

1. **Firmware plugin** (`firmware/airoha_wfo_app.c`, dual-licensed
   `GPL-2.0-only OR MIT`) compiled into the OpenNPU firmware only for
   `WIFI=MT7991/MT7992/MT7993` (Eagle profile) or `WIFI=MT7916/MT7996`
   (Kite profile).  `NOWIFI` builds do not compile it at all.
2. **Kernel module package** (`kmod-airoha-wfo`, `GPL-2.0-only`) built by the
   OpenWrt `Makefile` (guarded by `DEPENDS:=@TARGET_airoha`) plus a narrow
   mt76-facing hook (see `docs/mt76-hook.md`).

No vendor code and no mt76 patch are included.

## Host-shared layout and protocol

Canonical layout: `include/wfo_layout.h` (absolute offsets in the 64 KiB NPU
shared SRAM at `0x1e900000`); these mirror `npu_shared.h` in
airoha-npu-firmware and are static-asserted at firmware compile time.

| offset | region |
|---:|---|
| `0x2280` | 32 station sites x 96 B (`struct npu_wfo_site`) |
| `0x2e80` | generic TX descriptor ring, 64 x 32 B |
| `0x3680` | generic RX descriptor ring, 64 x 32 B |
| `0x3e80` | control/statistics, 256 B (`struct npu_wfo_ctrl`) |

`include/wfo_protocol.h` defines all structures, ring IDs, commands and
capability bits.  Key semantics:

- **Site table** (`npu_wfo_site`): the host configures `valid`, `flags`
  (`VALID`, `LIMIT_EN`, `TARGET_EN`, `DELAY_EN`), `limit_frames`,
  `target_frames`, `interval_us`, `delay_us`, `min_q`, `small_len`.  The
  firmware owns the CoDel/queue state (`first_above_us`, `drop_next_us`,
  `count`, `dropping`, `above`, `oldest_us`, `sent`, `limit_drops`,
  `aqm_drops`, `last_drop_us`); the host/hook increments `done` on tx-done.
  Queue depth is `q = sent - done`.  A host update must clear `valid`, write
  the config and set `valid` last (`wfo_store_site()` does this).
- **TX/RX descriptor rings**: host owns `tail`, firmware owns `head`;
  descriptors are 32 bytes, `flags` bit 0 = valid, firmware writes `status`
  and `done_seq` before advancing `head`.  Indices are free-running modulo 64.
- **Station limit/CoDel decision** (firmware, `algo_wfo.c`): hard limit on
  `q >= limit_frames`; standing queue when `q >= target_frames` or estimated
  queue delay `(now - oldest_us) >= delay_us` with `q >= min_q`; CoDel enters
  dropping after `interval_us` and drops at `interval / sqrt(count)`
  (RFC 8289 control law); frames `<= small_len` bypass AQM drops but still
  count toward the hard limit.  `oldest_us` is set when the first frame of an
  empty station queue is admitted and cleared at `q == 0`.

### Mailbox commands (MFUNC_WIFI, slot `cmd_opcode` = command)

The request payload is `struct wfo_cmd` (32 bytes) and the response is
`struct wfo_cmd_rsp` (48 bytes); site get uses `struct wfo_site_rsp`.

| cmd | name | supported by |
|---:|---|---|
| 0 | GET_CAPS (returns supported/unsupported caps, version, profile) | both apps |
| 1 | RING_CFG (ring_id, action) | RX accepted only for GENERIC_RX, TX only for GENERIC_TX |
| 2 | SITE_SET (site_id + config) | TX app |
| 3 | SITE_GET | TX app |
| 4 | SITE_RESET (keeps config, clears state/counters) | TX app |
| 5 | GET_STATS | both apps |

**Unsupported silicon rings are refused explicitly**: any ring id in
`WFO_RING_SILICON_EAGLE_*` (rxdmad, rx0/1, tx0/1, tx-done, MSDU page) or
`WFO_RING_SILICON_KITE_*` (rx, BA, reorder, TDMA, inode) returns
`WFO_ERR_UNSUPPORTED_RING` in the response and `NPU_RPC_ENOTSUP` in the
mailbox status.  The Eagle RRO/rxdmad register sequences and Kite BA tables are
not verified in the shared hardware headers, so this plugin never claims to
have programmed them.  `GET_CAPS` advertises `WFO_CAP_SILICON_RRO` only in the
`unsupported_rings` word.

## Kernel module `kmod-airoha-wfo`

Sources: `kernel/airoha_wfo_main.c`, `kernel/airoha_wfo_mt76.c`,
`kernel/airoha_wfo_internal.h`; UAPI `include/uapi/airoha_wfo_uapi.h`.

- On load the module `ioremap()`s the 64 KiB shared SRAM window and registers
  the misc device `/dev/airoha-wfo`.  It reports `firmware_ready` based on
  the WFO control magic/version; every ioctl returns `-ENODEV` until the
  firmware plugin has initialised.
- `AIROHA_WFO_IOC_GET_INFO` / `_GET_STATS`: control state and counters.
- `AIROHA_WFO_IOC_SITE_SET` / `_SITE_GET` / `_SITE_RESET`: real per-station
  site table access (96-byte records; config fields are copied, state is
  cleared on set/reset).
- `AIROHA_WFO_IOC_RING_CFG`: enables/disables only the generic TX/RX rings;
  every silicon ring id returns `-EOPNOTSUPP`.
- Module parameters give the default per-station policy: `limit_frames`
  (8192), `target_frames` (0), `interval_us` (100000), `delay_us` (10000),
  `min_q` (64), `small_len` (256).

### mt76-facing hook

See `docs/mt76-hook.md`.  Exported GPL symbols in `include/airoha_wfo_mt76.h`:

- `airoha_wfo_mt76_station_add(wcid, info)` — allocates a site (0..31) from
  the 1024-wcid map and applies defaults; returns the site index.
- `airoha_wfo_mt76_station_del(wcid)`
- `airoha_wfo_mt76_tx_done(wcid, frames)` — increments the firmware-read
  `done` counter.
- `airoha_wfo_mt76_tx_submit(wcid, cookie, dma_addr, len, flags)` and
  `_rx_submit(...)` — write a validated descriptor into the generic shared
  ring (tail bump with `wmb()` after the fields), returning `-ENOSPC` when
  the 64-entry ring is full.

## Build / compile checks

Firmware (includes the plugin for WIFI profiles):

```sh
cd ../airoha-npu-firmware
make SOC=AN7583 WIFI=MT7992          # AN7583 + plugin: 13892 B npu_rv32.bin
make SOC=AN7552 WIFI=NOWIFI          # plugin not compiled: 11396 B
```

Kernel module syntax/compile check against the installed host headers
(`/usr/src/linux-headers-6.8.0-155-generic`):

```sh
make -C /usr/src/linux-headers-6.8.0-155-generic \
     M=$PWD/kernel modules
```

Result observed on this host: `airoha_wfo_main.o`, `airoha_wfo_mt76.o`,
`airoha-wfo.ko` built and modpost completed with no errors (only the
compiler-version warning from the Ubuntu header package and the expected
"vmlinux unavailable, skipping BTF" note).  Remove build artifacts with
`make -C /usr/src/linux-headers-6.8.0-155-generic M=$PWD/kernel clean`.

## Limitations (unverified hardware paths)

- No hardware runtime validation was performed.  The descriptor protocol,
  site CoDel logic and kernel module are compile-tested / unit-tested only as
  described above; the firmware plugin was cross-compiled, not run on NPU
  silicon.
- Eagle RRO/rxdmad/MSDU-page/tx-done and Kite BA/reorder/TDMA/inode ring
  programming is intentionally absent and refused.  Only the generic
  host-shared software rings are implemented; a real WED/RRO integration
  requires verified register sequences (not present in the shared headers).
- The firmware's emitted pkt-out path is a software descriptor handoff; the
  TDMA/WiFi TX hardware path is not wired in this tree.
- `done` must be fed by the host hook; without it CoDel/queue depth only
  reflects `sent` and the hard limit behaves conservatively.
