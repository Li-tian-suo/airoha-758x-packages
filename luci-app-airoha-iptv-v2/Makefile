# SPDX-License-Identifier: GPL-2.0-only
#
# LuCI cockpit for Airoha IPTV v2 hardware multicast and NPU M2U.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-iptv-v2
LUCI_TITLE:=LuCI Airoha IPTV v2 cockpit
LUCI_DESCRIPTION:=Full Fusion Hub for Airoha IPTV v2: routed/bridge/single-wire modes, Error-1302 anti-MAC-flap guard, 4 unicast proxy engines, batch M3U converter, omcproxy orchestration, DHCP Option 60/61/121/249, and NPU 0-CPU M2U control
LUCI_DEPENDS:=@TARGET_airoha +luci-base +rpcd-mod-ucode +ucode-mod-fs +ucode-mod-uci +airoha-soc-ctl +airoha-iptv-msd +airoha-iptv-m2u-joiner
LUCI_PKGARCH:=all
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

define Package/luci-app-airoha-iptv-v2/conffiles
/etc/config/airoha_iptv_v2
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
