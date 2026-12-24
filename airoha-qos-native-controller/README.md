# PonWrt native scope controller (bounded experimental test)

This root CLI is a **candidate for real-device acceptance, not a persistent production QoS service**. It never starts at boot and there is no LuCI write RPC. The LuCI r4 original-app preview and “原生完整预检（只读）” button call only the fixed check entry.

## Entry points

- `airoha-qos-native check JSON`: validates HG5585F-CT board, exact Linux 6.18.60 APK kernel ABI, package availability, absent conflicting module/journal, selected explicit owner's current inventory, exact fw4 sole flow-add surface, original domain policy, guarded nft check bound to observed full generation, and read-only CT/PPE old-flow snapshot. No module loading, no gate apply.
- `airoha-qos-native test JSON`: explicit authorization and target availability required. A **10–60 second exact address scope test** with bounded supervision; installs only two unique scoped flow-admission rules in a generation-protected transaction; no global flush. Requires two consecutive complete zero CT/PPE offload samples before load and again before arm. Stages a disarmed native module with exact device MAC/IP and routed pair, writes complete domain rules through single-write helper, verifies rate/policy readback, arms by matching token. Monitors generation, exact owner, kernel status and new scoped offload flags; disarms/unloads own module and restores only exact owned gate on expiry or failure.
- `airoha-qos-native recover [transaction-id]`: only trusted local root-owned atomic journal; never arbitrary rule removal. Unverified partial/conflicting rules or foreign module are left alone. Token-specific watchdog runs before any mutation, retries exact cleanup after bounded process timeout.

Documentation-only example using reserved addresses, not a real device:

```json
{"mac":"02:00:00:00:00:01","ipv4":["192.0.2.2"],"ipv6":["2001:db8::2"],"wan":"lan1","app_ids":["04056"],"up_kbps":1000,"down_kbps":768,"seconds":40,"accept_exact_snapshot":true}
```

The actual selected address set must exactly match observed neighbour/lease inventory, even when it differs from the example. No promise of full IPv6 privacy address, QUIC/ECH classification or unrepresented vendor fast paths. CT/PPE absence snapshots are necessary, not sufficient proof. The fw4 lock is held for the bounded test (can defer a firewall reload); independent nft writer uses full kernel batch generation, not the stock nft mutation command. Guarded generation cannot stop later policy reload, so monitor and rollback. Target kernel and real-world behavior of all new paths still require authorized acceptance. An incomplete journal survives process death in volatile root-only state; on reboot kernel module and volatile gate disappear as normal. No persistent UCI/firewall modifications.

Tests exercise the actual Ucode transaction and CLI with isolated fixed-command fixtures: normal and ambiguous writes, stale generation, old flows, invalid owner, module/rollback refusal, journal retention, readback, and wrapper check-only path. These tests do not represent a real router deployment.
