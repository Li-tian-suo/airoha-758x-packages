# SPDX-License-Identifier: GPL-2.0-only
#
# LuCI cockpit for the AN7583 native FTTR OLT (HAS_FTTR_OLT).

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-fttr
LUCI_TITLE:=LuCI Airoha FTTR cockpit
LUCI_DESCRIPTION:=Runtime HAS_FTTR_OLT capability view for the AN7583 native FTTR OLT MAC at 0x1fbe4000 with boot-time menu auto-detection
LUCI_DEPENDS:=@TARGET_airoha +luci-base +luci-lib-airoha-ui +rpcd-mod-ucode +airoha-soc-ctl
LUCI_PKGARCH:=all
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

define Package/luci-app-airoha-fttr/conffiles
/etc/config/airoha_fttr
endef

include $(TOPDIR)/feeds/luci/luci.mk


# call BuildPackage - OpenWrt buildroot signature
