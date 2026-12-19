<!-- SPDX-License-Identifier: GPL-2.0-only -->
# luci-app-airoha-iptv-v2

Native LuCI cockpit (JavaScript view + rpcd/ucode backend) for hardware
1-to-N multicast and the NPU 0-CPU M2U (multicast-to-unicast) fusion centre.

## Features

- NPU M2U fusion centre: shows every hart whose role is IPTV M2U / FQ-CoDel
  (role 6) or whose application name reports M2U, with online state, clock,
  heartbeat, per-poll heartbeat delta, faults, mailbox timeouts and
  application state. The role can be assigned or released live with
  `npu set-role <hart> <role>`.
- Hardware 1-to-N multicast: lists bridge devices and bridge interfaces from
  `/etc/config/network`, their ports and their `igmp_snooping` state, and
  toggles `igmp_snooping` on the selected bridge (UCI update, commit and
  `ubus call network reload`).
- Forwarding engine health from `fe status`: P2 IQ count, total IQ count,
  GDMA2 RX good/dropped counters and QDMA0/QDMA1 free descriptors.
- IFC classifier activity from `ifc counters`: active slot count, total hits
  and the eight busiest slots.
- Explicit `unavailable` rendering when `airoha-soc-ctl` is missing, fails or
  returns invalid JSON, or when `/etc/config/network` cannot be read.

## Backend contract

The rpcd ucode plugin `/usr/share/rpcd/ucode/luci.airoha-iptv-v2` exposes the
ubus object `luci.airoha-iptv-v2` with the methods `overview`,
`setIgmpSnooping` and `setRole`. Telemetry uses `caps`, `npu status`,
`ifc counters` and `fe status` from `docs/COMMON_CONTRACT.md`; `setRole` uses
`npu set-role <hart> <role>`.

The multicast group table itself is programmed by OMCI / IGMP snooping in the
dataplane and is not exposed by the current CLI contract; this panel controls
the bridge snooping state and the M2U hart role, and displays the available
hardware telemetry instead of inventing group entries.

## Validation

Static validation only: JSON parse, `node --check` for the view, `ucc -o` with
`dynlink=uci` for the ucode backend (the host build has no `uci` module),
`msgfmt -c` and `po2lmo` for the catalog. UCI bridge handling and the view
were not executed on a real OpenWrt target.
