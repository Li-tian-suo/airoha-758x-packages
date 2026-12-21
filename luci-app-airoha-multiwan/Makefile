# SPDX-License-Identifier: GPL-2.0-or-later
#
# Full-featured Multi-WAN, Policy Routing, Auto-Pilot & PON Service Orchestrator for Airoha AN7581/AN7583.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-multiwan
PKG_VERSION:=2.4.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-or-later

LUCI_TITLE:=LuCI Airoha AN7581/AN7583 Multi-WAN & Service Orchestrator
LUCI_DESCRIPTION:=Zero-drop multi-WAN load balancing (7 pool algorithms with zero-rehash sticky sessions), same-VLAN macvlan multi-dial, PON L2 hardware bridging, 5-ISP CIDR & 378-app Split DNS routing, L1-L4 DPI self-learning, 1D-TCN congestion forecasting, Auto-Pilot, and AN7581 PPE/ACNT_G1 hardware offload integration.
LUCI_DEPENDS:=@TARGET_airoha +luci-base +rpcd-mod-ucode +ucode-mod-fs +ucode-mod-uci +ucode-mod-ubus +ip-full +kmod-macvlan +nftables-json +conntrack +airoha-mwan-tcn +airoha-soc-ctl
LUCI_PKGARCH:=all

define Package/luci-app-airoha-multiwan/conffiles
/etc/config/airoha_multiwan
/etc/airoha-multiwan/
endef

define Package/luci-app-airoha-multiwan/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] && exit 0
rm -f /etc/nftables.d/80-airoha-multiwan.nft
rm -rf /tmp/luci-indexcache /tmp/luci-indexcache.* /tmp/luci-modulecache/
/etc/init.d/rpcd reload >/dev/null 2>&1 || true
exit 0
endef

define Package/luci-app-airoha-multiwan/prerm
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] && exit 0
[ "$$1" = "upgrade" ] && exit 0
/etc/init.d/airoha-multiwan stop >/dev/null 2>&1 || true
[ -x /usr/libexec/airoha-multiwan-apply ] && /usr/libexec/airoha-multiwan-apply cleanup >/dev/null 2>&1 || true
exit 0
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
