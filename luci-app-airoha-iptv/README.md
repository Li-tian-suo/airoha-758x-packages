<!-- SPDX-License-Identifier: GPL-2.0-only -->
# luci-app-airoha-iptv

Native LuCI interface (JavaScript views using `luci-lib-airoha-ui` + rpcd/ucode
backend) for Airoha IPTV multicast, Error-1302 bridge anti-MAC-flap protection,
four unicast proxy engines, batch M3U/TXT playlist conversion, `omcproxy`
orchestration, DHCP Option 60/61/121/249 handling, and OpenNPU M2U offload.

## Menu Structure

Mounted under `admin/onu/iptv` (`order: 50`) with a backward-compatible alias
at `admin/network/airoha-iptv`:

- `Overview` (`airoha-iptv/overview`)
- `Unicast Proxy` (`airoha-iptv/proxy`)
- `M2U Offload` (`airoha-iptv/m2u`)

## Backend Contract

The rpcd ucode plugin `/usr/share/rpcd/ucode/luci.airoha-iptv` exposes the ubus
object `luci.airoha-iptv` with:

- Read: `overview`
- Write: `setIgmpSnooping`, `setRole`, `setMsdConfig`, `setFusionConfig`,
  `setProxyConfig`, `setM2uConfig`, `savePlaylist`

Runtime state lives under `/var/run/airoha-iptv/` and UCI configuration under
`/etc/config/airoha_iptv`.

## Validation

Static validation only: JSON parse, `node --check` on views, `sh -n` on shell
scripts, and `msgfmt -c` on translations.
