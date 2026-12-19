# SPDX-License-Identifier: GPL-2.0-only
#
# LuCI cockpit for Airoha IPTV v2 hardware multicast and NPU M2U.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-iptv-v2
LUCI_TITLE:=LuCI Airoha IPTV v2 cockpit
LUCI_DESCRIPTION:=Hardware 1-to-N multicast bridge control, NPU 0-CPU M2U fusion centre, built-in FCC/RTSP/MSD unicast hub and Telecom/Unicom Option 121 isolated routing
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
