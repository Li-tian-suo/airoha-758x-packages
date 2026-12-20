# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

LUCI_TITLE:=Airoha AN7581/AN7583 Hardware-Accelerated PON L2 Bridge Assistant
LUCI_DESCRIPTION:=Lightweight, standalone LuCI plugin for configuring \
  hardware-offloaded PON (EPON/GPON/XG-PON) to LAN L2 bridging on Airoha AN7581/AN7583 \
  ONUs without needing the full Multi-WAN suite. Automatically manages \
  vlan_filtering=0 bridges, single-line tagged multiplexing, firewall4 \
  hardware flowtable zone bindings (required by airoha_ppe_offload), \
  IPTV hardware multicast (IGMP snooping), LAN lockout protection, snapshot \
  rollback, and live PPE bridge flow diagnostics.
LUCI_DEPENDS:=@TARGET_airoha +luci-base +luci-lib-airoha-ui +rpcd-mod-ucode \
  +ucode-mod-fs +ucode-mod-uci +ucode-mod-ubus
LUCI_PKGARCH:=all
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-or-later

define Package/luci-app-airoha-pon-bridge/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || {
	rm -f /tmp/luci-indexcache.*
	rm -rf /tmp/luci-modulecache/
	/etc/init.d/rpcd reload 2>/dev/null
	/etc/init.d/airoha-pon-bridge enable 2>/dev/null || true
}
exit 0
endef

define Package/luci-app-airoha-pon-bridge/postrm
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || {
	rm -f /tmp/luci-indexcache.*
	rm -rf /tmp/luci-modulecache/
	/etc/init.d/rpcd reload 2>/dev/null
}
exit 0
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
