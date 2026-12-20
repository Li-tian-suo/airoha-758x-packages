<!-- SPDX-License-Identifier: GPL-2.0-only -->
# luci-app-airoha-qos-v2

Multi-tab native LuCI suite (JavaScript views + rpcd/ucode backend + POSIX daemons)
for the Airoha IFC 64-slot classifier, first-packet L7 DPI, 32-slot per-MAC host
policy mirror, QDMA 32x8 weights/shaping, time-of-day scheduler, RTT EWMA autorate,
and WebDAV NAS / Syslog audit exporters.

## Tabs & Views

- **Overview** (`overview.js`): subsystem status strip, global toggles (`enabled`,
  `dpi_gate`, `nft_dscp`, `nft_ratelimit`), IFC 64-slot counter heatmap (with
  `/proc/net/airoha_qos_stats` fallback), quick DPI rule form, and QDMA 32x8
  weights/shaper hot adjustment.
- **App & DPI Limits** (`applimit.js`): curated 64-app L7 signature catalog
  (`/usr/share/airoha-qos-v2/app_signatures.json`) with category tabs, search,
  DSCP/rate-limit/block policies, and live `/proc/net/airoha_dpi` hit counters.
- **Per-MAC Hosts** (`hosts.js`): 32-slot host bandwidth policy table mirrored to
  `/proc/net/airoha_qos_hosts` and enforced with live TX/RX byte counters via
  `nftables inet airoha_qos_v2`, plus DHCP lease quick picker.
- **Audit & Export** (`audit.js`): live `/proc/net/airoha_dpi_audit` viewer with
  filtering, WebDAV NAS batch archiver (`/etc/config/airoha_audit_nas`, disabled
  by default, `curl --config` 0600 temp file), and Syslog forwarder
  (`/etc/config/airoha_audit_syslog`, disabled by default, local/UDP/TCP).
- **Schedule & Autorate** (`schedule.js`): time-of-day `schedule` rules (including
  overnight wrap) and RTT EWMA autorate tuning (disabled by default).

## Services & Helpers

- `/etc/init.d/airoha-qos-v2` — applies DPI/host rules, WRR weights, and shapers.
- `/etc/init.d/airoha-qos-v2-sched` — procd supervisor for optional
  `/usr/libexec/airoha-qos-v2-scheduler` and `/usr/libexec/airoha-qos-v2-autorate`.
- `/etc/init.d/airoha-audit-nas` — procd supervisor for optional WebDAV NAS exporter.
- `/etc/init.d/airoha-audit-syslog` — procd supervisor for optional Syslog forwarder.
- `/usr/libexec/airoha-qos-v2-dpi-apply` — syncs `/proc/net/airoha_dpi`,
  `/proc/net/airoha_qos_hosts`, `inet airoha_qos_v2` nftables rules, and fw4 gate.

## Validation

Static validation performed on host: `sh -n` on all shell scripts, `node --check`
on all JS views, `python3 -m json.tool` on all JSON files, structural brace/token
checks on ucode files, `msgfmt -c` on `po/zh_Hans/airoha-qos-v2.po`, and clean-room
SPDX / banned-symbol audit. Kernel module compilation requires an OpenWrt/Linux
target kernel tree and was not invoked here.
