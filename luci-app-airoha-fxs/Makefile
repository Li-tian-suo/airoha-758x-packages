# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI management interface for Airoha EN7581 FXS telephony & optional 56k dial-up
LUCI_DESCRIPTION:=Zero-blob ARM64 FXS voice & telephony management interface for Airoha AN7581/EN7581 \
  (Si32192 ISI + PCM Gen2): live SLIC/VBAT telemetry, ring & tone diagnostics, hardware gain trim, \
  H.248/MEGACO carrier gateway, SIP/IMS client, and optional retro 56k dial-up PPP server.
LUCI_DEPENDS:=@TARGET_airoha +luci-base +kmod-airoha-en7581-fxs +airoha-fxs-tools +ucode +ucode-mod-fs +ucode-mod-uci +ucode-mod-ubus +rpcd +rpcd-mod-ucode
LUCI_PKGARCH:=all
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
# CSSTidy 1.3 breaks CSS custom properties and color-mix rules.
CONFIG_LUCI_CSSTIDY:=

define Package/luci-app-airoha-fxs/postinst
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
