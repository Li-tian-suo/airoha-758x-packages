# HG5585F-CT scoped flow drain experiment (2026-12-25)

**Not production-ready; no new hardware enforcement result.** Current live
firmware 8a031c84/Linux 6.18.60 exposes both inet fw4 ft and bridge fw4 fb.
Previously installed controller correctly refused OTHER_FLOW_OFFLOAD_PATH,
and CT/PPE probes found existing hardware flows and unresolved learning rows.
No global firewall/NPU change or connection deletion was performed.

Apply the r2 controller patch to this repository's 676390b base before the
controller-drain patch. The native-optional-flow-drain patch applies to the
exact generated native module source (after prepare-native-scoped-module.py).
The core patch applies to the Linux 6.18.60 tree matching 8a031c84; it needs a
new firmware build, not a live replacement of nf_flow_table.ko. The PPE patch
applies to the scope-probe source from 676390b. Do not integrate into production
feeds or auto-enable until physical acceptance.

- Core scans the current netns flowtable list under its existing mutex and
  iterator lifetime. Match the original/reply source IPv4/IPv6 of the explicit
  scope, default CT zones, and exact LAN bridge/port + WAN pair. Unsupported
  matches are reported, never marked. Existing flow_offload_teardown marks
  the flow; normal GC and driver hardware teardown do the rest. Conntrack
  survives, no other flows are intentionally deleted. Read-only mode works
  separately. The returned counts are snapshots.
- Native control uses dynamic symbol_get; old kernel cleanly refuses when
  export is unavailable. Exact transaction ID, immutable address/owner
  snapshot, module must be disarmed for mark. Query remains read-only while
  armed. No global cleanup fallback.
- Controller defaults to strict behavior. Explicit allow_scope_drain requires
  exact gates, journal, module readback, zero remaining software/CT offload,
  and exact rollback. Explicit allow_routed_unbound additionally requires
  read-only TC qdisc/class/filter inspection for all local interfaces and
  separately validated PPE BND/FIN zero. UNB learning rows are counted and
  not treated as active, only under that routed test mode. Unknown active
  rows, unsupported zone/pair, new software flow, TC filter/shared block or
  owner/generation change abort. Intra-BSS acceleration is a separate
  same-AP-peer path; this mode is routed LAN-to-WAN only, not LAN/L2
  enforcement. No claim of complete IPv6 privacy/ECH/QUIC coverage.
- Linux core and native AArch64 modules linked; target vermagic matched.
  Missing MODULE_DESCRIPTION modpost warnings present; no link errors.
  Actual extracted C match/zone/interface tests + UBSan, Ucode transaction
  strict/dual/drain/routed TC and rollback tests, local actual tc JSON probe,
  PPE C parser UBSan all passed. The new modules have not been loaded into
  the live router, no target flows were observed or modified in this pass.

For the next dedicated test build, include tc-full and the patched
nf_flow_table, native module r2, probe r3, controller r4. Do not hot-swap
nf_flow_table on a live router. Test explicit routed scope with limited
10-60s action only, monitor old flow counters and real Bilibili drops,
then exact rollback. Keep ordinary offload active for all other devices.
