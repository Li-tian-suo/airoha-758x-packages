# SPDX-License-Identifier: GPL-2.0-only
#
# LuCI cockpit for the Airoha xPON line: protocol, authentication,
# optical DDMI telemetry and PPE/T-CONT overview.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-pon
LUCI_TITLE:=LuCI Airoha xPON cockpit
LUCI_DESCRIPTION:=xPON line protocol, authentication, 5 second optical DDMI dashboard, T-CONT table and PPE offload overview for Airoha SoCs
LUCI_DEPENDS:=@TARGET_airoha +luci-base +rpcd-mod-ucode +airoha-soc-ctl
LUCI_PKGARCH:=all
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
