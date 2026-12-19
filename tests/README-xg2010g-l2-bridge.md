<!-- SPDX-License-Identifier: GPL-2.0-only -->
# XG2010G L2 bridge (lan1 <-> lan2) hardware-offload test

`xg2010g_l2_bridge_stress.py hw|sw [reps]` — run as root on a PC with two NICs
cabled to `lan1` (2.5G) and `lan2` (10G) of the router.

* TCP x4 streams, `reps` runs per direction, `nstat` deltas (OFOQueue / FastRetrans / ...).
* UDP, 4 flows with sequence numbers: separates **loss** from **reordering**;
  flows start fresh so the SW->HW bind transition is included.
* Never polls `/sys/kernel/debug/ppe/*` or runs ssh while traffic flows: scanning
  the PPE SRAM from debugfs during a transfer perturbs the result.

Single-PC (WSL2 mirrored) setup needs `SO_BINDTODEVICE` plus
`net.ipv4.conf.{eth2,eth4}.accept_local=1`; restore `eth4.accept_local=0`
afterwards. Sender and receiver share one host stack, so the SW-bridge run is
the noise floor (it shows ~65-110 reordered of 200k UDP packets on its own).

## xg2010g_extra_coverage.py

`ttl` (bridged TTL must stay 64, incl. pre-bind packets), `ipv6` (TCP + UDP seq + hop limit),
`pps` (64B x 100 kpps), `mcast` (broadcast/multicast), `soak` (~2 min), `v6reps N`,
`mix N` (interleaved IPv4/IPv6 with router-side and host-side drop counters).
Known open item: intermittent retransmit bursts on lan1->lan2 with 4 streams at ~2.3 Gbps
whose drop location is not visible from this single-host setup (see audit_report.md, A.3).
