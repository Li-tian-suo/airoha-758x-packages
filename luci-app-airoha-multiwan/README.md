<!-- SPDX-License-Identifier: GPL-2.0-only -->
# luci-app-airoha-multiwan

Native LuCI cockpit (JavaScript view + rpcd/ucode backend) for multi-WAN on
Airoha optical + 10G copper platforms.

## Features

- Optical and 10G copper link overview: xPON line state, mode and netdev from
  `xpon state`, plus the PCS port table from `pcs` (port, link, speed,
  rate adaptation, global digital reset count).
- Multi-dial: creates standard netifd interfaces (`pppoe`, `dhcp`, `dhcpv6`)
  on a parent device chosen from the provisioned network devices and the xPON
  netdev. A VLAN above 0 creates an `8021q` device (`<parent>.<vid>`) and binds
  the interface to it. Dials can be deleted (dial protocols only) and the
  network is reloaded through `ubus call network reload`.
- Bridge / hybrid control: attaches a parent device or a new 802.1Q device to
  any configured bridge (`config device` type `bridge`, or legacy bridge
  interface) and detaches ports again; unused 802.1Q devices are cleaned up.
- Source-MAC binding: maintains `config binding` sections in
  `/etc/config/airoha_multiwan` (`mac`, `wan`, `enabled`) with add/update and
  delete.
- Explicit `unavailable` rendering for missing/failed CLI telemetry and for
  unreadable or unloadable network configuration.

## Backend contract

The rpcd ucode plugin `/usr/share/rpcd/ucode/luci.airoha-multiwan` exposes the
ubus object `luci.airoha-multiwan` with `overview`, `addDial`, `deleteDial`,
`attachBridge`, `detachBridge`, `addBinding` and `delBinding`.

Read commands from `docs/COMMON_CONTRACT.md`: `caps`, `xpon state`, `pcs`
(`{"ports":[...]}`). Interface operational state comes from
`ubus call network.interface dump`.

## Limitation

The control contract defines no CLI command to program the hardware
source-MAC binding table. This package persists binding rules in
`/etc/config/airoha_multiwan` and displays them; a dataplane consumer for that
table is outside the LuCI package. The binding adds are validated (MAC syntax,
interface existence) but hardware enforcement was not implemented or tested.

## Validation

Static validation only: JSON parse, `node --check` for the view, `ucc -o` with
`dynlink=uci` for the ucode backend, `msgfmt -c` and `po2lmo` for the catalog.
The netifd edits and view were not exercised on a real OpenWrt target.
