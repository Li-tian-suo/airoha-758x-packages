# SPDX-License-Identifier: GPL-2.0-only
#
# Airoha AN7581/AN7583 SoC temperature & board capability row for LuCI Status Overview.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-status-temp
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack

LUCI_TITLE:=Airoha SoC temperature row for LuCI Status Overview
LUCI_DESCRIPTION:=Inserts an Airoha AN7581/AN7583 SoC thermal & BOSA transceiver \
  temperature row into LuCI Status Overview via luci.airoha-system ubus RPC, \
  without modifying feeds/luci. Also exports runtime board capabilities \
  (wifi_profile, has_xpon, has_fttr_olt, has_npu).
LUCI_DEPENDS:=@TARGET_airoha +luci-mod-status +luci-lib-airoha-ui +rpcd-mod-ucode +ucode-mod-fs
LUCI_PKGARCH:=all
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

define Package/luci-app-airoha-status-temp/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || {
	rm -f /tmp/luci-indexcache.*
	rm -rf /tmp/luci-modulecache/
	/etc/init.d/rpcd reload 2>/dev/null || true
}
exit 0
endef

define Package/luci-app-airoha-status-temp/postrm
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || {
	rm -f /tmp/luci-indexcache.*
	rm -rf /tmp/luci-modulecache/
	/etc/init.d/rpcd reload 2>/dev/null || true
}
exit 0
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
