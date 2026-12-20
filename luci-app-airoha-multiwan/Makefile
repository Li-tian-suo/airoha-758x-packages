# SPDX-License-Identifier: GPL-2.0-only
#
# LuCI cockpit for Airoha optical / 10G copper multi-WAN.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-multiwan
LUCI_TITLE:=LuCI Airoha Multi-WAN cockpit
LUCI_DESCRIPTION:=Optical and 10G copper multi-dial, bridge and hybrid control, link health failover daemon (trackd), 1D-TCN congestion predictor and hardware source-MAC steering (ctmark 0x00ff0000)
LUCI_DEPENDS:=@TARGET_airoha +luci-base +luci-lib-airoha-ui +rpcd-mod-ucode +ucode-mod-fs +ucode-mod-uci +ucode-mod-ubus +airoha-soc-ctl +airoha-mwan-tcn +ip-full +nftables-json +kmod-macvlan
LUCI_PKGARCH:=all
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

define Package/luci-app-airoha-multiwan/conffiles
/etc/config/airoha_multiwan
endef

include $(TOPDIR)/feeds/luci/luci.mk


# call BuildPackage - OpenWrt buildroot signature
