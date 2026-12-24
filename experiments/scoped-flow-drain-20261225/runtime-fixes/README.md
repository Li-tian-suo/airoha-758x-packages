# Actual device runtime corrections (2026-12-25, UTC+8)
Booted test FIT 8becc184, original kernel image, DTB, Wi-Fi/NPU files and
saved network/firewall/wireless config hashes identical. Confirmed new
scope export and tc-full. Found IPv6 ctnetlink filter used !ipv6_addr_cmp
in source and destination; exact equal was rejected, unequal returned.
Two-character logical correction compiled for ARM64 and tested on actual
device by non-forced temporary reload only of nf_conntrack_netlink
(refcnt 0, no holders). Original file intact; nf_conntrack and nf_flow_table
remain loaded. Scoped IPv6 query changed from incomplete to complete.
Found actual target Ucode regex rejects noncapturing groups; replaced
three with equivalent capturing groups. Actual nft 1.1.7 ct.key emits
"ip saddr"/"ip6 saddr" and dir rather than separate family key. Added strict
acceptance of both exact representations. First bounded test stopped before
arming, then exact rollback succeeded after readback repair; stock nft
semantic hash matched before and after exactly. Actual JSON fixture passed.
No limiter active, no global offload flush. User reports throughput decrease:
paused limit tests; LAN2/PC wired path currently 1Gbps, wireless driver
and NPU firmware file SHA identical to original; physical speed not yet
verified. Both router and PC iperf servers ready. New CT signed module and
LuCI/controller r5 APKs built and verified, not installed persistently.
