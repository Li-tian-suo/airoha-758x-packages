# PonWrt compatibility diagnostics

A separate read-only, native LuCI entry while the full upstream QoS package is being adapted. It preserves the exact original signature catalog, reports only counters actually exposed by the existing DPI module, and does not claim physical QoS support. No auto-load, init script, hotplug, syslog/NAS exporter, nft commands or mutation RPC. The original full source and frontend remain unchanged in this repository for the eventual port.

Menu: Network / Smart SQM (PonWrt compatibility). The firmware's existing LuCI authentication and ACL apply. No new standalone HTTP listener.
