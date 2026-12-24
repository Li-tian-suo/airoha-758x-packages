# Independent HG5585F QoS compatibility candidate

Source: crysister/airoha-758x-packages, commit 437f6daa1228a9e4d028fe1c319b1d4f5a729d66 (2026-12-22). Original AN7581/AN7583 LuCI and 378-entry source catalog preserved. Not a deployable package.

## Actual build evidence
* Existing PonWrt Linux 6.18.60 / GCC 14.4: unmodified DPI fails missing linux/airoha_soc_bus.h; unmodified IFC/QoS module links (SHA256 17b08dffcefa7d72ccb305fc5b5d3900d7005a533e160d37836365bbe3f5e22a).
* Conditional header only compiles out optional ACNT integration; existing NPU mailbox protocol not validated, default RPC bridge disabled. Direct upstream DPI then links: SHA256 442220a0a3652a0d8607ba2f0655b473c2ee431cbee0ef9a784250de59573c39. This is compile evidence, not hardware acceptance.
* Do not install the modules: upstream shared conntrack high byte conflicts with PonWrt PassWall/full-width CONNMARK restoration. Its netfilter flow-table gate uses the same shared mark. Existing test branch private nf_conn identity has already corrected that conflict; must port those semantics across both kernel and ucode, not simply copy upstream kernel patches.
* IFC driver may program a control-plane cage and hardware resource registers. Independent build does not prove hardware safety/driver coexistence. No autoload, install-time service startup or hardware changes. Default UCI global/DPI/audit and tuning disabled. Real hardware, mark contract, existing queue path and selective PPE exclusion/invalidation still need validation before deployment.

## Already validated on HG5585F with independent test classifier
* Full library 879 domains and 25 byte signatures loaded, 326 active app slots.
* User-authorized single test handset IPv4 only: Bilibili detected with default offload, but bulk software visibility poor. Temporary per-source new IPv4 connection exclusion preserved others and IPv6. 65 new connections observed, 0 software/HW offload flags; Bilibili streaming and web entries 21/29 hits; downstream 1,709,335 L3 bytes within budget and 789,178 simulated over budget. No actual physical drops enforced.
* Temporary flowtable rule reverted to original and module/proc cleaned. Existing NPU, WAN and firewall acceleration remain intact.
* Original LuCI and direct upstream source are the port baseline; preserve original license headers and upstream attribution.

## Next
1. Review and port private CT storage/lifetime and generation-aware app classification; remove all shared mark writes from kernel and userspace.
2. Use actual AN7581 per-device flow exclusion and proven rate core, verify IPv4/IPv6, stale flow and hardware reconciliation.
3. Validate original LuCI RPC read paths on stock PonWrt; explicitly report unsupported hardware features, no fake counters. Hardware/IFC writes stay unavailable until board-level review. Build separate opt-in APKs, no autostart.
## Private conntrack state port

Direct upstream DPI now uses a bounded exact-connection table (16,384 entries with retained nf_conn references), rather than writing the high byte of the shared mark. The flow cache owns the actual connection reference: no five-tuple re-resolution for update, late/evicted entries cannot modify a reused CT. Admission rejects unsupported net namespaces/zones and dying connections; resource pressure is explicit. The private table handles epoch wrap, partial block removal, and GC/unload reference release. The optional ACNT path only reads the pre-existing lower MultiWAN bits and combines private QoS bits; no shared mark writes and no global conntrack sweep.

Actual ARM64 GCC14.4 Linux 6.18.60 link of five objects passed (SHA256 f33e608b9d11700e2076f545fc2f951212d4481c315f6c829618170f58fcef2d). Host tests compile the exact state engine with kernel mocks; capacity, mask isolation, exact CT references, OOM, partial release, epoch wrap, identity helpers, GC and teardown passed. Identity helper behavior is tested in isolation, not yet wired to every direct classifier match. No new module was loaded.

The original ucode still emits shared CT mark operations; its offload gate, runtime flush/transition policy, per-host/per-group physical enforcement and IFC/PPE driver integration remain blocked. Keep default activation off, and do not install this candidate as-is.
