<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Airoha Open SoC — Clean-Room Agent Contract

This file is a working contract for the implementation wave. The authoritative
architecture and hardware truth remain `AIROHA_OPEN_SOC_ENABLEMENT_SPEC.md` in
the workspace root. Read it before changing a module.

## Workspace and isolation

- Linux working tree (native ext4): `/home/crysister/airoha-work/airoha-packages`
- References (read-only): `/home/crysister/airoha-work/reference_readonly/airoha_sdk`
  and `/home/crysister/airoha-work/reference_readonly/ClankerNPU`
- Mainline Linux 6.18.52 source excerpt for host patches:
  `/home/crysister/airoha-work/.sources/mainline/linux-6.18.52`
- Toolchain: `gcc`, `riscv64-unknown-elf-gcc`, `clang`, `cargo` 1.99 with
  `aarch64-unknown-linux-musl`, host kernel headers 6.8 for syntax checks.
- Do not edit files outside your assigned directories. Common contracts and
  headers in `airoha-soc-specs/include/` are owned by the lead.
- Do not commit. The lead integrates and runs the final gate.

## Clean-room rules

1. Every source, script, Makefile, stylesheet and Markdown file starts with an
   SPDX identifier in its first eight lines:
   - kernel modules: `GPL-2.0-only`
   - hardware headers and RV32 firmware: `GPL-2.0-only OR MIT`
   - user space and LuCI: `GPL-2.0-only`
2. Do not copy vendor SDK implementation code. Registers, bit positions and
   sequences may be re-derived from the reference tree and cited in comments.
   Never include a reference tree in the package tree or Git index.
3. Do not use the banned vendor hook symbols, user-space raw MMIO access, or a system-reset
   write on `0x1fb00040`. `scripts/check_cleanroom.sh` enforces the ban.
4. Do not create fabricated offsets. Use named macros from
   `airoha-soc-specs/include/*.h`. If a new offset is needed, verify it in the
   SDK header and report the exact file and line to the lead.
5. No empty functions, fake returns or placeholder micro-apps. A driver may
   return an error when hardware is absent, but every advertised operation
   must have a real implementation path. Hardware-unverified behavior must be
   reported as unverified, never as passed.

## Shared ABI files

- `airoha_soc_map.h` — MMIO map, IRQs, PSE force ports.
- `airoha_hw_extra.h` — verified QDMA/FE/SCU/PON-PHY guard facts.
- `airoha_foe_hw.h` — 80-byte FOE layout, including the silicon split:
  IPv4 HNAPT `info_blk2` at `0x10`, L2_BRIDGE/IPv6_5T at `0x2C`.
- `airoha_ifc_hw.h`, `airoha_qdma_hw.h`, `airoha_npu_mbox.h`,
  `airoha_xpon_contract.h`.
- `airoha_netlink_uapi.h` — Generic Netlink families and attributes.
- `airoha_soc_bus_export.h` — host-patch bus handle, `get/put` and RCU xPON ops.
- `airoha_ppe_export.h` — `airoha_ppe_evict_tcont()` and entry diagnostics.

## Generic Netlink ABI v1 rule

Family-specific attribute enums start at value 1 and the reserved common
attribute enum also starts at 1. Never mix `AIROHA_NL_A_*` attributes with a
family's top-level attributes in the same message. Success and dump payloads
use family-specific attributes only. The version is the compile-time
`AIROHA_NL_VERSION`. Errors use `NLMSG_ERROR` with a negative errno and
optional extack text; clients must enable `NETLINK_EXT_ACK` and must not wait
for an error attribute inside a success-format payload.

## Cross-module contracts

- `kmod-airoha-xpon` registers a `struct airoha_xpon_dp_ops` with
  `airoha_register_xpon_dp_ops()`; `kmod-airoha-ppe-ext` reads it under
  `rcu_read_lock()` with `airoha_get_xpon_dp_ops()`.
- `kmod-airoha-ppe-ext` exports `airoha_ppe_evict_tcont()`. The xPON T-CONT
  retirement state machine calls it for step 3, after closing QDMA1 queues.
- `kmod-airoha-ifc-qos` owns IFC TCAM slots 0..7 (VIP cage) and exposes slots
  8..63 through `AIROHA_NL_QOS_FAMILY`.
- `kmod-airoha-npu` owns boot, coherent mailbox slots, per-core watchdog and
  the `AIROHA_NL_NPU_FAMILY` Generic Netlink handlers.
- The NPU firmware mailbox ABI is the 256-byte slot in `airoha_npu_mbox.h`.
  Host-to-NPU queues are MBQ0..7; notifications use MBQ8.

## CLI JSON contract (Agent-4 -> Agent-5)

`airoha-soc-ctl --json <command>` prints one JSON object to stdout and exits
zero on success. Errors go to stderr and a non-zero exit code. Supported
commands are:

- `caps` — chip family, revision, hart count, PPE2 and FTTR OLT presence.
- `xpon state` — mode, line state, netdev, PLOAM state.
- `xpon auth` — LOID, password redacted, serial number, reg id, vendor.
- `xpon tconts` — array of T-CONT records.
- `xpon bosa` — vendor, temperature, voltage, bias, TX/RX power, TX disable.
- `ppe overview` — PPE1/PPE2 entries, SRAM/DRAM usage, unbind age.
- `ifc counters` — array of 64 counter records.
- `qdma queues` — array of 32 channel x 8 queue records.
- `npu status` — array of per-hart records.
- `fe status` — P2 IQ, total IQ, GDM2 counters, free descriptors.
- `pcs` — port, link, speed, rate adaptation, global reset count.

Control commands used by LuCI (same JSON-capable CLI):

- `xpon set-mode <0..6>`
- `xpon set-auth --loid TEXT --password TEXT --sn HEX16 --reg-id N --vendor TEXT`
- `xpon set-tx-disable <0|1>`
- `npu set-role <hart> <role>`
- `npu reset <hart>`
- `npu set-power <hart> <0|1>`
- `qos set-dpi --app NAME --rate KBPS --dscp N`
- `qos del-dpi --app NAME`
- `qos set-wrr --channel CH --queue Q --weight W`
- `qos set-shaper --channel CH --queue Q --rate BPS`

All control commands return a one-line JSON object containing at least
`{"ok":true}` or `{"ok":false,"error":"..."}` when `--json` is present.

For `--json`, the object shape is stable enough for the LuCI rpcd layer and
the torture self-test:

```json
caps:          {"chip_family":0,"chip_revision":0,"hart_count":0,"has_ppe2":true,"has_fttr_olt":false,"driver_abi":0}
xpon state:    {"mode":0,"line_state":0,"ploam_state":0,"netdev":"pon0"}
xpon bosa:     {"bosa_vendor":"","temperature_mc":0,"voltage_mv":0,"bias_ua":0,"tx_power_uw":0,"rx_power_uw":0,"tx_disable":false}
xpon tconts:   {"tconts":[{"tcont":0,"gem_or_llid":0,"outer_vid":0,"valid":false}]}
ppe overview:  {"ppe1_present":true,"ppe2_present":true,"entries":0,"sram_entries":8192,"dram_entries":57344,"unbind_age":3}
ifc counters:  {"counters":[{"slot":0,"packets":0,"bytes":0,"hits":0}]}
npu status:    {"ready_magic":1329733717,"harts":[{"hart":0,"online":false,"clock_on":false,"heartbeat":0,"role":0,"faults":0,"app":""}]}
fe status:     {"p2_iq_pcnt":0,"total_iq_pcnt":0,"gdma2_rx_ok":0,"gdma2_rx_drop":0,"qdma0_free_dscp":0,"qdma1_free_dscp":0}
pcs:           {"ports":[{"port":0,"link":false,"speed_mbps":0,"rate_adaptation":false,"global_digital_reset_count":0}]}
```

Arrays contain one entry per hardware object (64 IFC slots, 32x8 QDMA queues,
up to 8 harts). Missing hardware must still produce the object with a
documented present/online flag, not an invented value.

The human-readable form is the default. LuCI must invoke the JSON form and
must render an explicit unavailable state if the CLI is absent.

## Required verification per wave

- The shared gate: `bash scripts/check_cleanroom.sh` must stay green.
- Firmware: release build for AN7552/NOWIFI, AN7583/MT7992, AN7581/NOWIFI;
  each `npu_rv32.bin` below 48 KiB.
- Rust: `cargo test` and `cargo check --tests` from the crate directory.
- C11: compile with `gcc -std=c11 -Wall -Wextra -Werror`.
- Kernel modules: compile or syntax-check against host kernel headers; report
  the exact command and any remaining unresolved symbol. Do not claim a
  runtime test that was not performed.