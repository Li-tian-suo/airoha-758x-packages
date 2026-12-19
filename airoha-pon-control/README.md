<!-- SPDX-License-Identifier: GPL-2.0-only -->
# airoha-pon-control

Clean-room userspace control plane for Airoha AN7581 / AN7583 / AN7552
(EN7581 / EN7552) xPON systems.  It contains three independent binaries with
no Python or Node runtime dependency:

| Component | Language | Purpose |
| :--- | :--- | :--- |
| `airoha-omcid` | pure Rust (std + direct libc FFI, no crates) | G.988 OMCI ONU daemon, MIB server, one-shot OMCI/identity/PLOAM tools |
| `airoha-oamd` | C11 | IEEE 802.3av MPCP registration and CTC OAM discovery/auth/events/loopback daemon |
| `airoha-soc-ctl` | C11 | JSON-capable diagnostics and LuCI control CLI for all four Airoha Generic Netlink families |

All hardware access is through Generic Netlink or Linux `AF_PACKET`; the code
contains no direct register/MMIO access.

## Tree

```
airoha-pon-control/
├── Makefile                      OpenWrt package Makefile (@TARGET_airoha)
├── Makefile.host                 host build/test convenience targets
├── README.md
├── common/
│   ├── airoha_nl.c               shared raw Generic Netlink helper
│   └── airoha_nl.h
├── airoha-omcid/
│   ├── Cargo.toml, Cargo.lock
│   └── src/
│       ├── main.rs               daemon and one-shot CLI
│       ├── lib.rs, error.rs, uapi.rs
│       ├── netlink.rs            raw genl client + LE/NUL attribute codec
│       ├── omci.rs               G.988 baseline/extended framing
│       ├── me.rs                 ME definitions and class 171 VLAN rules
│       ├── vendor.rs             Huawei/ZTE/Nokia/Bell profiles + UNI choice
│       ├── identity.rs           ri/factory/bosa NVMEM + override writeback
│       ├── ploam.rs              G.984.3 / G.987.3 PLOAM framing
│       ├── transport.rs          AF_PACKET OMCC over EtherType 0x88e5
│       └── daemon.rs             MIB server, OLT-side client, daemon loop
├── airoha-oamd/
│   ├── Makefile
│   └── src/main.c
├── airoha-soc-ctl/
│   ├── Makefile
│   └── src/main.c
├── files/
│   ├── airoha-omcid.init, airoha-omcid.config
│   ├── airoha-oamd.init, airoha-oamd.config
│   └── omci-identity.conf, omci-identity.conf.example
```

## Verified build and test commands

Host:

```sh
cd airoha-pon-control/airoha-omcid
cargo test
cargo check --tests

cd ..
gcc -std=c11 -Wall -Wextra -Werror -Icommon -I../airoha-soc-specs/include \
    -o /tmp/airoha-oamd airoha-oamd/src/main.c common/airoha_nl.c
gcc -std=c11 -Wall -Wextra -Werror -Icommon -I../airoha-soc-specs/include \
    -o /tmp/airoha-soc-ctl airoha-soc-ctl/src/main.c common/airoha_nl.c

# shared clean-room gate (from airoha-packages)
bash scripts/check_cleanroom.sh
```

Cross check for the OpenWrt target:

```sh
cd airoha-omcid
cargo check --target aarch64-unknown-linux-musl
# Full static link was also exercised with the installed GNU cross linker:
CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_LINKER=aarch64-linux-gnu-gcc \
    cargo build --release --target aarch64-unknown-linux-musl
```

OpenWrt uses the top-level `Makefile`; it builds the Rust target with
`aarch64-unknown-linux-musl`, compiles both C tools against the shared helper
and installs the procd init scripts, UCI configs and binaries.

## `airoha-soc-ctl` CLI contract

The tool implements every command in `docs/COMMON_CONTRACT.md`:

- reads: `caps`, `xpon state`, `xpon auth`, `xpon tconts`, `xpon bosa`,
  `ppe overview`, `ifc counters`, `qdma queues`, `npu status`, `fe status`,
  `pcs`;
- controls: `xpon set-mode`, `xpon set-auth`, `xpon set-tx-disable`,
  `npu set-role`, `npu reset`, `npu set-power`, `qos set-dpi`,
  `qos del-dpi`, `qos set-wrr`, `qos set-shaper`.

`--json` prints exactly one JSON object on stdout.  Read-command failures go to
stderr with a non-zero exit.  Control failures print
`{"ok":false,"error":"..."}` and controls succeed with `{"ok":true}`.  JSON
fields follow the stable shapes in `docs/COMMON_CONTRACT.md`, including
`npu status` top-level `ready_magic` + `harts[]` and `pcs` `ports[]`.

Human-readable output includes the 64-slot IFC MIB table, a 32-channel ×
8-queue QDMA packet/byte matrix, per-hart NPU status with role names, BOSA
DDMI in engineering units, PPE SRAM/DRAM capacity and unbind age, FE status
counters and the PCS port table.  `GET_IFC_COUNTERS`, `GET_HARTS` and
`GET_PLUGINS` are requested as dumpit operations (`NLM_F_DUMP`); all other
operations are doit requests.  `GET_QUEUE_STATS` and `SET_SHAPER` are wired to
the ABI but the current dataplane peer returns `-EOPNOTSUPP`, so those commands
report that error truthfully.

### Netlink ABI notes

The v1 ABI uses family-specific attributes only on success.  Error replies are
standard `NLMSG_ERROR` with `-errno` and an extended-ACK message where the
kernel supplies one.  Attributes are encoded little-endian, strings are NUL
terminated.  Family IDs are resolved through `nlctrl`/`GENL_ID_CTRL`; multicast
group IDs are parsed from `CTRL_ATTR_MCAST_GROUPS`.

## `airoha-omcid`

### OMCI framing and MIB server

Baseline messages are exactly 48 bytes: transaction correlation id, message
type with AR/AK/action bits, device identifier `0x0a`, 4-byte managed-entity
identifier (class + instance), 32-byte content and the 8-byte AAL5-style
trailer (reserved, CPCS-SDU length `0x0028`, CRC-32).  Extended messages use
device identifier `0x0b`, an explicit 2-byte content length and a trailing
4-byte MIC/CRC.  The codec covers create, delete, set, get, MIB upload, MIB
upload next, MIB reset, get-next helpers and transaction ids.

The daemon implements the ONU side of the MIB:

- default instances for ONU-G (256), ONU2-G (257), ANI-G (263), adaptive
  VEIP (329) or PPTP Ethernet UNI (11), autonomous T-CONTs, priority queues;
- OLT-created entries for GEM port network CTP (268), multicast GEM
  interworking TP (281) and extended VLAN tagging class 171;
- create/delete/set/get, MIB upload latching and chunked MIB upload-next
  responses, MIB reset, and result-reason/execution-mask handling;
- ONU-G identity attributes populated from NVMEM, including LOID/password
  fields and serial number.

Class 171 implements the 16-byte received frame VLAN tagging operation table:
filter outer/inner priority, VID and TPID/DEI selectors, EtherType/extended
criteria, tag removal count, and outer/inner treatment priority, VID and
TPID/DEI.  Input and output TPIDs are validated against `0x8100`, `0x88a8` and
`0x9100`; tag add, strip and single-tag translation helpers are included.
Baseline Set content is fixed 32 bytes, so table padding is trimmed to complete
16-byte rows; extended Set messages use the exact content length.

### Vendor profiles

`huawei`, `zte`, `nokia`, `bell` and `generic` profiles capture vendor IDs,
managed-entity display names, instance-id seed styles, queue/T-CONT/GEM
counts, default VLAN TPID, extended-OMCI preference and VEIP preference.
`select_uni()` observes which of VEIP/PPTP UNI exists in the MIB and applies
the profile preference with fallback; an explicit `--prefer-veip 0|1` overrides
the policy.

### OMCC transport

`airoha_xpon` classifies EtherType `0x88e5` on the PON netdev as OMCI control
and maps it to the OMCI T-CONT/GEM.  The Rust transport opens an `AF_PACKET`
raw socket on the selected netdev (from `GET_STATE` or `--netdev`), emits a
14-byte Ethernet header followed by the G.988 PDU, and trims Ethernet padding
on receive.  Destination MAC defaults to broadcast and is configurable with
`--omcc-mac`.

### Daemon loop

`airoha-omcid --daemon` (the procd-managed mode) does the following:

- resolves the `airoha_xpon` family and subscribes to its `events` multicast
  group, with 1 Hz `GET_STATE` polling as the fallback;
- treats `LINE_UP` / `LINE_DOWN` notifications as session boundaries and
  retries OMCC session setup with exponential backoff;
- serves incoming OMCI requests, recovers from malformed PDUs and transmit
  errors by restarting the session;
- requests PLOAM key rotation through `AIROHA_XPON_CMD_PLOAM_KEY_ROTATE` with
  `AIROHA_XPON_A_KEY_SLOT`, retrying with backoff and honouring
  `KEY_ROTATED` events;
- runs an I.610-style continuity monitor: periodic state polls with a
  configurable keepalive interval/retry threshold, falling back to a closed
  session when the control-plane continuity check fails.

One-shot commands:

```sh
airoha-omcid identity show [--ri PATH --factory PATH --bosa PATH --identity-override PATH]
airoha-omcid identity set --opt-in --override-file PATH --vendor HWTC --serial HWTC12345678 ...
airoha-omcid identity writeback --opt-in --override-file PATH --loid ... --password ...
airoha-omcid identity apply --opt-in [--identity-override PATH]
airoha-omcid omci decode HEX
airoha-omcid omci encode --type create --class 277 --instance 1 --tci 42 --data HEX
airoha-omcid omci describe [--class 171]
airoha-omcid omci mib
airoha-omcid omci mib-upload --netdev pon0
airoha-omcid omci mib-get --class 171 --instance 1 --mask 0x0400 --netdev pon0
airoha-omcid omci create|set|delete --class N --instance I ... --netdev pon0
airoha-omcid omci vlan-rule add --vid 100 --pcp 5
airoha-omcid omci vlan-rule strip
airoha-omcid omci vlan-rule translate --in-vid 100 --out-vid 200 --pcp 3
airoha-omcid omci me171 --instance 1 --association 10 --pointer 256 --in-tpid 0x88a8 --out-tpid 0x8100
airoha-omcid ploam rotate-key --slot 0
airoha-omcid ploam state
```

`omci mib-upload`, `get/create/set/delete` and `identity apply` talk to the live
kernel/driver.  `omci mib` is a local bootstrap-MIB view and `omci describe`,
`encode`, `decode`, `vlan-rule` and `me171` are offline codec/diagnostic modes.

### NVMEM identity and opt-in override

Identity loading looks for cells named `ri`, `factory` and `bosa` at these
sysfs paths (or explicit `--ri/--factory/--bosa` files):

```
/sys/firmware/airoha/nvmem/{cell}
/sys/firmware/airoha/nvmem/cells/{cell}
/sys/firmware/airoha/{cell}
/sys/bus/nvmem/devices/{cell}/nvmem
/sys/class/nvmem/{cell}/nvmem
```

Supported content includes generic key=value text (with `#` comments and NUL
separators), the Nokia XG-040G RI v1 layout (12-byte ASCII serial at offset 26,
board MAC at 62, raw VSSN copy at 88), compact factory serial offsets at
96/162, a conservative known-vendor + 8-byte-serial binary scan, and BOSA
module detection for UX3363/UX3320/GN28L95/EN7572.  The override file is
applied last and has the highest precedence.  Writeback (`identity set` /
`writeback`) requires `--opt-in`, refuses symlink/directory targets, writes an
atomically renamed 0600 regular file, and only targets the path the
administrator supplied.  There is no sysfs or MMIO write path.

## `airoha-oamd`

`airoha-oamd` is a foreground daemon suitable for procd.  It:

- resolves the xPON netdev/mode from `GET_STATE` (overridable with `--netdev`
  and `--mode 4|5|6|...`), and reads credentials from `GET_AUTH` unless
  overridden on the command line;
- opens an `AF_PACKET` raw socket on the PON netdev and classifies
  EtherType `0x8808` as MPCP and `0x8809`/subtype 3 as OAM;
- implements MPCP discovery GATE parsing with 10G/1G discovery-window checks,
  REGISTER_REQ (1G, 10G/1G and 10G/10G Discovery Information encodings),
  REGISTER/REGISTER_ACK, deregister/reregister handling and periodic REPORT
  frames with zero backlog (queue reports can be extended from the netlink
  stats interface);
- synchronizes the local 32-bit MPCP timestamp (16 ns time quanta) from
  received MPCPDUs and schedules REGISTER_REQ inside the granted window;
- implements IEEE 802.3ah active OAM discovery using Information OAMPDUs with
  Local Information and reflected Remote Information TLVs, Local/Remote
  Evaluating/Stable flags and a 5 s peer continuity timeout;
- advertises and negotiates CTC extended OAM through the Organization
  Specific Information TLV (OUI configurable, default `11:11:11`);
- handles CTC organization-specific OAMPDUs: Auth_Request (0x05/0x01) is
  answered with Auth_Response (LOID padded to 24 bytes and Password padded to
  12 bytes with leading NULs, as specified), Auth_Success transitions to
  authenticated and Auth_Failure is recorded;
- after auth success, provisions the service through `AIROHA_XPON_CMD_SET_AUTH`
  (LOID, password, 8-byte serial, registration id, vendor) and enables the
  transmitter with `SET_TX_DISABLE(0)`;
- parses Event Notification OAMPDUs (sequence number and Event TLVs),
  records critical flags (Link Fault, Dying Gasp, Critical Event), handles
  OAM Remote Loopback enable/disable commands by echoing non-OAM data frames
  back on the wire and reflects the loopback parser action in the Local
  Information TLV;
- follows xPON `LINE_UP`, `LINE_DOWN`, `TCONT_RETIRED` and `KEY_ROTATED`
  multicast events, falling back to periodic `GET_STATE` polling when the
  event group is unavailable.

## Verification status

Verified in this workspace:

- Rust `cargo test`: 37 tests passed (34 library + 3 CLI parsing).
- Rust `cargo check --tests`: clean, no warnings.
- Rust `cargo check --target aarch64-unknown-linux-musl`: clean.
- Rust aarch64-musl release link with the installed GNU cross linker:
  statically linked AArch64 ELF.
- Both C tools compile with `gcc -std=c11 -Wall -Wextra -Werror`; procd init
  scripts pass `sh -n`.
- Shared `scripts/check_cleanroom.sh`: all four gates passed.
- Unit tests cover OMCI baseline/extended encode/decode, command message types,
  MIB upload/get/set/create/latch paths, ME171 word layout (including a public
  16-byte table-entry vector), VLAN add/strip/translate, TPID validation,
  baseline table padding, vendor profile selection and adaptive VEIP/PPTP
  selection, NVMEM text/Nokia RI/binary/BOSA parsing, override precedence and
  opt-in writeback, netlink attribute encoding/decoding and malformed-input
  rejection.  A loopback transport test exercises the OLT-side OMCI client
  against the ONU-side MIB server without hardware.

Not verified (no AN7581/AN7583/AN7552 board, no loaded Airoha kernel modules):
live Generic Netlink family resolution, AF_PACKET OMCC traffic, **MPCP/OAM
frames on a real PON link**, BOSA DDMI values, NPU/PPE/QDMA counters, PCS
status, PLOAM key rotation acknowledgement, procd supervision on target, and
OpenWrt cross-package build.  The `airoha_soc` family has no registered kernel
handler in this wave's peer modules, so `caps`, `fe status` and `pcs` return
the transport error until that family is supplied.  `GET_QUEUE_STATS` and
`SET_SHAPER` return `-EOPNOTSUPP` from the current dataplane peer.  All
hardware-facing paths above are code-complete and compile-checked only and
must be treated as unverified until bring-up testing is performed.
