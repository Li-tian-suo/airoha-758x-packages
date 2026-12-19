<!-- SPDX-License-Identifier: GPL-2.0-only OR MIT -->
# airoha-npu-firmware — OpenNPU RV32IMAC multi-hart microkernel

Clean-room bare-metal microkernel for the Airoha AN7552 (2 harts), AN7583
(6 harts) and AN7581 (8 harts) RISC-V 32-bit NPU cluster.  Only
`GPL-2.0-only OR MIT` sources; no vendor SDK code is included.

## Build

```sh
make SOC=AN7552 WIFI=NOWIFI
make SOC=AN7583 WIFI=MT7992
make SOC=AN7581 WIFI=NOWIFI
make test
```

The default cross prefix is `riscv64-unknown-elf-`; the C flags use
`-march=rv32imac_zicsr_zifencei -mabi=ilp32 -mcmodel=medany`.  The Makefile
rejects an `npu_rv32.bin` of 48 KiB or larger; the linker script also asserts
that the L2 image stays inside the smallest 384 KiB ISRAM and that the shared
tables fit their documented windows.

Build outputs (current tree):

| profile | npu_rv32.bin | npu_data.bin |
|---|---:|---:|
| AN7552_NOWIFI | 11396 B | 16384 B |
| AN7583_MT7992 | 13892 B | 16384 B |
| AN7581_NOWIFI | 11396 B | 16384 B |

## Host loading contract

1. Copy `npu_rv32.bin` to the reserved DDR firmware window at `0x84000000`
   (matching `npu_an758x.ld` and `CR_NPU_MIB10/11` silicon boot setup).
2. Copy the 16 KiB `npu_data.bin` to shared DSRAM physical `0x1e900000`.
   This is a real initialized table (`.shared_dsram` is PROGBITS), not a
   NOLOAD section.  The remaining shared DSRAM is scratch/zero-unused:
   the M2U packet pool is a NOLOAD region at `0x1e904000` (16 x 1600 B).
3. Write the entry (`0x84000000`) to `BOOT_BASE(h)`, trigger hart 0, wait for
   `CR_NPU_MIB13 == 0x4F4E5055`, then wake secondary harts one by one.

`npu_data.bin` layout (see `include/npu_shared.h`, all offsets static-asserted):

| offset | content |
|---:|---|
| `0x0000` | `hart_heartbeat[8]` (host watchdog reads these at `shared + 4*h`) |
| `0x0020` | `chip_family` |
| `0x0024` | `chip_rev` |
| `0x0028` | `mbox_rx_cnt[8]` |
| `0x0048` | `mbox_notify_cnt[8]` |
| `0x0068` | `ready_mask` (hart 0 sets bit 0 at the end of its init) |
| `0x006c` | `boot_sync` (written by boot.S: `0` -> BSS clear -> `BOOT` magic) |
| `0x0070` | `magic` (`0x4F4E5055`), `abi_version` = 1 |
| `0x0078` | `active_harts`, `wifi_profile` (0 none, 1 Eagle, 2 Kite) |
| `0x0080` | `role_id[8]` (host `airoha_npu_role` values; host can set via NOTIFY 0x0001) |
| `0x00a0` | `last_status`, `last_func`, `notify_dropped`, `traps`, `last_mcause`, `last_mepc`, `apps_count` |
| `0x0180` | per-hart non-blocking completion queues (drained by hart 0 to MBQ8) |
| `0x0400` | DBA host waterline table, 32 x 16 B |
| `0x0600` | DBA reports, 32 x 32 B |
| `0x0a00` | DBA control/statistics, 64 B |
| `0x0a40` | M2U subscriber table, 64 x 32 B |
| `0x1240` | M2U control/statistics, 64 B |
| `0x1280` | per-hart software egress descriptors, 8 x 16 x 32 B |
| `0x2280` | WFO site table (32 x 96 B) |
| `0x2e80` | WFO generic TX descriptor ring (64 x 32 B) |
| `0x3680` | WFO generic RX descriptor ring (64 x 32 B) |
| `0x3e80` | WFO control/statistics, 256 B |
| `0x3f80` | SQM configuration, 64 B |

`boot.S`: hart 0 invalidates `boot_sync`, clears `.bss`, executes fences and
publishes `BOOT`; other harts spin with an acquire fence until `BOOT` is
visible, then `fence rw,rw; fence.i` before entering C.  The host starts
secondary harts only after hart 0 reports ready, so a single-hart warm reboot
also passes the barrier.  A trap vector records `mcause/mepc` in shared SRAM.

## Telemetry and console

Hart 0 reads `CHIP_ID` (`0x1fb00064`) and `CHIP_VARIANT` (`0x1fb00284`) only
for `chip_family`/`chip_rev` telemetry.  The firmware never writes the System
SCU reset register and has no chip-stepping whitelist.  Console output goes to
UART0 (`0x1fbf0000`) and every character first checks `CR_NPU_MIB21`; a
non-zero MIB21 silences the console.

## Mailbox RPC

- MBQ0..7 at `0x1ec0c030 + 16*core`.  CTRL0 = 256-byte aligned slot physical
  address, CTRL1 = payload byte length (`<= 240` in practice, validated
  `<= 256`), CTRL2 = kick sequence, CTRL3 = `mboxArg_t`.  The receiver is
  polled from each hart's fast loop (no PLIC interrupt wiring is used).
- Before reading host data the firmware invalidates the 256-byte slot with
  the vendor `0xFC2` D-cache line instruction and `fence r,rw`; after the
  handler it stores `status_code`, fences, cleans+invalidates with `0xFC0`,
  then `fence rw,io`.
- `func_id` is `(CTRL3 >> 12) & 0xf`; `block_mode` is bit 0, `done_bit` bit 1,
  `ret_status` bits 4:2, `static_buff` bit 5.  `static_buff` is treated as
  slot-lifetime information and never suppresses dispatch.
- Status values: 0 fail, 1 OK, 2 EINVAL, 3 ENOTSUP, 4 EBUSY, 5 ENOMEM,
  6 EIO, 7 EPERM (see `include/npu_app.h`).
- Blocking request (`block_mode=1`): the reply is written to MBQn CTRL3 with
  the handler status and `done_bit=1`, preserving all other arg bits.
- Notification request (`block_mode=0`): MBQn CTRL3 is left alone; the status
  reply is queued and hart 0 (the only MBQ8 writer) sends it: CTRL0 = source
  core id, CTRL1 = payload length, CTRL3 = arg with status and `done_bit=0`,
  then CTRL2 is incremented last.  Hart 0 waits for the host to set
  `done_bit` in MBQ8 CTRL3 before the next notification (bounded spin, timeout
  counted).  Host code should ack with `arg | (1<<1)` as kmod-airoha-npu does.
- Slot ABI: `struct airoha_npu_mbox_slot` (`cmd_opcode`, `seq_cookie`,
  `status_code`, `payload_bytes`, `payload[240]`).  The slot header at the
  physical address is always available; CTRL1 is the payload length.

## Applications and roles

`struct npu_hart_app` is exactly the spec 3.4 interface.  Apps export
themselves through the `.npu_apps` linker section; the core binds each app to
`preferred_hart` (with a small-SoC fallback) and calls init/on_mbox/on_packet/
poll_tick.

| app | file | func | preferred hart | role |
|---|---|---:|---:|---|
| notify | `src/app_notify.c` | NOTIFY (2) | 0 | supervisor/system, reachable from every hart |
| wfo-rx | `../airoha-npu-wfo/firmware/airoha_wfo_app.c` | WIFI (0) | 1 | WFO/WED descriptor protocol (WIFI profiles only) |
| wfo-tx | same | WIFI (0) | 2 | per-station queue limit/CoDel (WIFI profiles only) |
| dba | `src/app_dba.c` | DBA (3) | 3 | DBA assistance reports |
| tunnel | `src/app_tunnel.c` | TUNNEL (1) | 4 | VXLAN / SRv6 / MAP-T |
| m2u | `src/app_m2u.c` | M2U (5) | 5 | multicast-to-unicast |
| sqm | `src/app_sqm.c` | SQM (6) | 5 | FQ-CoDel / WRR / shaper |

AN7552 (2 harts) maps DBA to hart 0 and tunnel/M2U/SQM (and WFO if built) to
hart 1.  AN7583 (6 harts) uses harts 0..5; AN7581 (8 harts) uses all 8, with
harts 6/7 reserved for TR-471/custom apps (no TR-471 micro-app is included;
those harts only heartbeat and poll mailboxes).  `NOWIFI` builds do not compile
the WFO plugin at all (their extra cost is zero) and harts 1/2 are idle.

## Micro-app details and input paths

- **DBA** (`app_dba.c`): periodic sample (every 4096 poll steps or on
  `NPU_DBA_CMD_SNAPSHOT`) of QDMA1WAN.  Verified read-only registers:
  `QDMA_CSR_CHNL_QUEUE_EMPTY(base, chnl)` at `base + 0x1280 + (chnl & 0xfc)`
  with one byte per channel (`(chnl & 3)*8`, bit q = queue q empty) and
  `QDMA_CSR_DBG_LMGR_STATUS(base)` at `base + 0x10f0`, free count mask
  `0x1ffff`.  Sources: vendor `private/qdma/qdma_wan/qdma_reg_7583.h:359`
  and `:1418-1419`, `:334` and `:1265-1266`; identical offsets in
  `qdma_reg_7580.h:379,1512-1513,354,1358-1359`.  **No per-T-CONT byte
  watermark register exists in those headers**, so byte watermarks come from
  the host-filled shared table `npu_shared.dba_wl[t]` (valid entry carries
  `NPU_DBA_WATERLINE_MAGIC`, `backlog_bytes`, `queue_mask`, `min_grant_bytes`).
  The hardware empty bitmap is merged into every report; an active hardware
  queue without a host byte count is flagged `NPU_DBA_REP_UNMEASURED` rather
  than inventing bytes.  Reports include a budgeted suggested grant
  (`dba_ctrl.budget_bytes`, default 38880).  This is an assistance/telemetry
  report path; it does not program the PON MAC/FTTR scheduler.
- **Tunnel** (`app_tunnel.c` + `algo_tunnel.c`): `on_packet` operation is
  `pkt->tunnel_id & 0xf` (0 VXLAN encap, 1 decap, 2 SRv6 encap, 3 decap,
  4 MAP-T encap, 5 decap).  Encapsulation expects 128 bytes of headroom.
  VXLAN is 50 bytes with IPv4/UDP checksum recomputation.  SRv6 supports up
  to four segments (40-byte IPv6 + 8+16*n SRH, RFC 8754 segment-list order).
  MAP-T uses a clean-room stateless 64-bit prefix + IPv4 suffix mapping
  (full RFC 7599 EA-bit/PSID sharing is not implemented).  MTU is checked
  against the configured value (default 1500, settable via mailbox).
- **M2U** (`app_m2u.c` + `algo_m2u.c`): host fills `npu_shared.m2u_subs[64]`
  (valid, group_id, dst_mac, dst_fport, vlan_mode/vlan_id, flags, ipv4_dst).
  `on_packet` matches `pkt->stag_or_gem == group_id`, copies each frame into
  the NOLOAD shared pool (`__shared_pool_start` = 0x1e904000, 16 x 1600 B),
  rewrites destination MAC / existing VLAN VID / optional IPv4 destination
  with checksum fix, and emits one descriptor per subscriber through the
  per-hart `pkt_out` ring.  Buffer release is signalled by the consumer
  clearing the ring slot's valid bit; no host action is involved in the
  duplication path.  `on_packet` itself has no verified PSE FP_NPU/bridge
  ingress driver yet (see limitations).
- **SQM** (`app_sqm.c` + `algo_sqm.c`): shared config at `npu_shared.sqm_ctrl`
  (or `SQM_CMD_SET_CONFIG`).  8 classes with WRR weights, 64 flows (8 per
  class) with hashed 5-tuple flow keys, 8-packet DRR flow queues, CoDel drop
  state (target 5 ms, interval 100 ms defaults), total/per-flow limits and a
  token-bucket shaper credit in Q8 bytes.  `on_packet` enqueues; `poll_tick`
  drains up to 16 frames into the `pkt_out` ring.  Time is `mcycle / MHz`
  (MHz configurable via NOTIFY 0x0012; default 800).
- **WFO plugin** lives in `../airoha-npu-wfo/firmware/airoha_wfo_app.c` and is
  compiled only when `WIFI != NOWIFI`.  See its README.

Mailbox commands (all on `slot->cmd_opcode`, payload at `slot->payload`):

- NOTIFY: `0x0001` SET_ROLE (u32 role, host contract), `0x0010` PING,
  `0x0011` GET_INFO, `0x0012` SET_CPU_MHZ.
- DBA: 0 SNAPSHOT, 1 GET_REPORT (u32 index), 2 GET_CTRL.
- TUNNEL: 0 SET_VXLAN, 1 SET_SRV6, 2 SET_MAPT, 3 SET_MTU, 4 GET_STATS.
- M2U: 0 GET_STATS, 1 SET_ENABLE (u32), 2 RESET_STATS.
- SQM: 0 GET_STATS, 1 RESET_STATS, 2 SET_CONFIG (`struct npu_sqm_ctrl`).

## Tests

`make test` compiles the host-testable algorithm files (`algo_tunnel.c`,
`algo_sqm.c`, `algo_dba.c`, `algo_m2u.c`, `algo_wfo.c`) with gcc and runs
`tests/test_algo.c`: **720 checks, 0 failures** (VXLAN/SRv6/MAP-T transforms
and checksums, CoDel/WRR/DRR/shaper, DBA budget math, M2U rewrite, WFO site
limit/CoDel).

## Unverified / unavailable hardware behavior

Runtime validation on silicon was not possible in this environment; nothing
below is claimed as hardware-passed:

- The NPU address map in `airoha-soc-map.h` is used directly (`0x1e9xxxxx`
  shared SRAM, MMIO as listed).  The reference firmware notes that NPU-side
  aliases (`0x3e9xxxxx` SRAM, `0x4xxxxxxx` uncached DRAM) and the host DMA
  translation may differ on real silicon; `NPU_HOST_DMA_XLAT` in
  `include/npu_internal.h` is the identity hook if a board requires an alias.
  The host mailbox slot physical address is used as provided.
- Mailbox receive is polled; no PLIC interrupt setup or vector registration
  is implemented (PLIC offsets are not in the shared hardware headers).
- `on_packet` has no verified PSE FP_NPU/NPU-bridge packet ingress driver, so
  the per-hart `pkt_out` ring is a documented software handoff, not a proven
  TDMA/bridge hardware egress.  The tunnel/M2U/SQM/WFO algorithms themselves
  are exercised by the host tests.
- QDMA1 exposes only per-queue empty bitmaps and the global LMGR free count;
  per-T-CONT byte watermarks require the host-filled shared table.
- DBA does not program FTTR bandwidth maps or any PON MAC register.
- WFO silicon RRO/rxdmad/TDMA/Kite BA rings are refused (`NPU_RPC_ENOTSUP`)
  rather than pretended; only the generic shared rings and site CoDel table
  are implemented.
- TR-471 micro-app is not implemented; harts 6/7 on AN7581 are custom slots.
- `algo_sqm.c` uses 64-bit division for shaper credit; the firmware links
  `-lgcc` for that helper.
