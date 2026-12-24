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
## Native compatibility LuCI package

Separate luci-app-airoha-qos-compat is an opt-in read-only diagnostic view, not the full policy manager. Original upstream full UI and 378-entry catalog remain preserved; the compatibility package contains byte-identical catalog data (SHA256 8b10ca9a0826441d685c6c60d787aa3fec412faafe9c647f8e6db95b4adfaaa7). Actual ucode compiler and runtime fixture tests passed (absent module, real numeric counters, malformed row rejection, exact app rows), and Node syntax / JSON validation passed. The unsigned noarch APK was generated and re-extracted with identical file hashes (SHA256 149a7ba4d376eb1fc045950cc6d6a162bdc6717e0a430c658d119248c7c0990e). No router installation or activation. No synthetic hardware statistics, no writes, no raw domain history, no daemon, no extra listener. Full control integration is still pending.
## Native meter arithmetic

The original upstream host/group meter used whole-byte credit and allowed an oversized GRO/GSO aggregate once a bucket was full. The compatibility port now uses bounded fixed-point nano-byte credit, strict oversized rejection, exact L3 repeated-header accounting for supported GSO, and checks the meter result on the re-DONE path. Invalid accounting metadata fails closed only for a rate-limited host/group; nonlimited traffic remains unaffected. Same existing upstream host/group APIs and upstream LuCI source.
Actual ARM64 Linux 6.18.60 link passed (SHA256 75bef6112affe547b5afe104605f401ed0dda8e139efbb03b9809c587f05f35b). Host native-rate tests extracted the actual C functions and ran with UBSan: fractional refill, cap, oversized rejection, reverse time, high rate and GSO metadata passed. The existing combined host/group refund transaction, policy update serialization, unsupported directions, offload invalidation and physical enforcement require further real tests; no deployment authorized by these checks.
## Native scoped flow gate planner

The pure ucode module ponwrt_flow_gate.uc generates a two-rule fw4 batch only for the exact unmodified stock inet/forward flow add @ft expression. It accepts explicit validated, canonical IPv4 and IPv6 managed host addresses (GUA/ULA only), excludes both CT original and reply source tuples so DNAT replies are also covered, preserves other address families and traffic, and rejects unknown chain forms. No nft execution or runtime policy changes. The plan can never report ready until existing CT/software/PPE state is reconciled by a subsequent real verifier.

The native ucode tests passed on the actual OpenWrt host compiler/runtime. The generated dual-stack batch using documentation addresses passed nft -c on the physically connected HG5585F and the entire chain JSON was byte-equivalent as parsed before and after (no application). This establishes syntax and gate construction, not hardware offload removal or app enforcement. Full original mark-based control is still not enabled.
