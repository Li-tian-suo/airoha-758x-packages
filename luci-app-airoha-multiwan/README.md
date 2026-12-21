<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# luci-app-airoha-multiwan

Full-featured Multi-WAN, Policy Routing, Auto-Pilot, 1D-TCN Congestion Forecaster & PON Service Orchestrator for Airoha AN7581 / AN7583 (e.g. Gemtek XG2010G).

## Key Capabilities

- **Zero-Drop WAN Adoption & Same-VLAN Multi-Dial**: Adopt existing native OpenWrt WANs without dropping connections (`existing` mode), import with snapshot rollback, or stack `8021q + macvlan(vepa)` dials with automatic parent-OUI MAC derivation for AN7581 FE LMIN/LMAX & IPv6 UPDMEM hardware offload.
- **Hybrid PON L2 Bridging & Single-Line Multiplexing**: Hardware-offloaded L2 bridges (`vlan_filtering=0`, `firewall4` bridge flowtable `@fb`), downstream port isolation, LAN lockout protection, and `<vid>:<bridge_svc>` tagged port multiplexing.
- **7 Load-Balancing Pool Algorithms**: Zero-rehash sliding-timeout `src_dst_sticky` / `src_sticky`, `pcc_src_dst`, `per_conn`, `overflow`, `lowest_latency`, and `failover` with IPv4/IPv6 PBR and transparent proxy compatibility (`proxy_compat`, 32-bit `ctmark` `[31:24]` DPI / `[23:16]` Multi-WAN / `[15:0]` Proxy isolation).
- **App Catalog, Split DNS & China ISP CIDRs**: Reuses `/usr/share/airoha-qos/app_signatures.json` (378 apps), `dnsmasq --nftset`, Per-WAN Split DNS, and 5 China ISP CIDR tables (`ct`, `cu`, `cm`, `cernet`, `cn`).
- **L1–L4 Self-Learning, 1D-TCN & Auto-Pilot**: Streams `/proc/airoha_dpi/{audit_log,flows}` for DoH/QUIC backfill with Shared CDN collision guard, safe `/24` promotion, P2P/Elephant acceleration, pure-C11 1D-TCN (`airoha-mwan-tcn`) with 3-layer CBF safety shield, and Auto-Pilot TCP RTT trials.
- **AN7581 Hardware Offload Integration**: Line-rate per-WAN 64-bit QDMA `ACNT_G1` hardware accounting (`WAN IDs 1..15`), PPE FOE telemetry (`/sys/kernel/debug/ppe/{bind,acnt,mac_range}`), and selective `conntrack -D` + `/proc/airoha_dpi/config` `flush_offload` failover eviction.
