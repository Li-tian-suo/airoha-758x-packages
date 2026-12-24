# PonWrt compatibility diagnostics and scoped rate preview

Native LuCI entry using the original 378-entry catalog, upstream group allocator and actual DPI counters. No init, hotplug, configuration writes, system-wide offload cleanup or hardware control. Menu: Network / Smart SQM (PonWrt compatibility).

Select a currently observed LAN device (MAC, IPv4 and IPv6 snapshot), catalog applications and separate upstream/downstream rates. The server rejects ambiguous address ownership, unconfirmed leases, port-only apps and unknown firewall shapes. It constructs the scoped rules with the original allocator, sends the generated batch to `nft -c -f -` only, and returns the actual check result. No policy is applied; this is a preview, not a functioning control switch. Privacy-address coverage, existing CT/PPE offload and atomic installation/revert must be validated before activation. No credentials, destination logs or host names are collected by this preview.

The build stages only the upstream pure Ucode compiler/parser into its own namespace, never the original apply service. A separate experimental APK can be built with scripts/build-ponwrt-compat-inspection-apk.py.

For the standalone unsigned inspection APK, run the build script in an isolated root-mapped user namespace or fakeroot so all package metadata is root:root. A normal non-root build intentionally fails. Standard firmware package builds use the OpenWrt package tooling.
