# SPDX-License-Identifier: GPL-2.0-only
#
# LuCI interface for Airoha IPTV hardware multicast and NPU M2U.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-iptv
LUCI_TITLE:=LuCI Airoha IPTV
LUCI_DESCRIPTION:=Airoha IPTV control: routed/bridge/single-wire modes, Error-1302 anti-MAC-flap guard, 4 unicast proxy engines, batch M3U converter, omcproxy orchestration, DHCP Option 60/61/121/249, and NPU M2U control
LUCI_DEPENDS:=@TARGET_airoha +luci-base +luci-lib-airoha-ui +rpcd-mod-ucode +ucode-mod-fs +ucode-mod-uci +airoha-soc-ctl +airoha-iptv-msd +airoha-iptv-m2u-joiner
LUCI_PKGARCH:=all
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

define Package/luci-app-airoha-iptv/conffiles
/etc/config/airoha_iptv
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
