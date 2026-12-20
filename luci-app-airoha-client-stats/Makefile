# SPDX-License-Identifier: GPL-2.0-only
#
# Per-client IPv6 / rate / traffic columns for LuCI DHCP Leases table.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-client-stats
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack

LUCI_TITLE:=Airoha per-client IPv6, rate and traffic columns for DHCP leases
LUCI_DESCRIPTION:=Appends IPv6 address, upload rate, download rate and total \
  traffic columns to the LuCI Status Overview DHCP lease table using an \
  in-process ucode RPC backed by neighbor and conntrack accounting. \
  Zero feeds/luci patching; wraps view.status.include.40_dhcp at runtime.
LUCI_DEPENDS:=@TARGET_airoha +luci-mod-status +luci-lib-airoha-ui +rpcd-mod-ucode +ucode-mod-fs
LUCI_PKGARCH:=all
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

define Package/luci-app-airoha-client-stats/install
	$(INSTALL_DIR) $(1)/etc/sysctl.d
	$(INSTALL_DATA) ./root/etc/sysctl.d/90-airoha-client-stats.conf \
		$(1)/etc/sysctl.d/90-airoha-client-stats.conf
endef

define Package/luci-app-airoha-client-stats/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] || {
	sysctl -w net.netfilter.nf_conntrack_acct=1 >/dev/null 2>&1 || true
	rm -f /tmp/luci-indexcache.*
	rm -rf /tmp/luci-modulecache/
	/etc/init.d/rpcd reload 2>/dev/null || true
}
exit 0
endef

define Package/luci-app-airoha-client-stats/postrm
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
