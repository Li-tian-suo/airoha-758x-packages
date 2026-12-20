# SPDX-License-Identifier: GPL-2.0-only
#
# LuCI cockpit for Airoha IFC, DPI, QDMA QoS v2.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-qos-v2
LUCI_TITLE:=LuCI Airoha QoS v2 cockpit
LUCI_DESCRIPTION:=IFC 64-slot hardware classifier audit, first-packet DPI application rate limiting and QDMA 32x8 weights and shaping hot adjustment
LUCI_DEPENDS:=@TARGET_airoha +luci-base +rpcd-mod-ucode +ucode-mod-uci +ucode-mod-fs +airoha-soc-ctl +kmod-airoha-dpi
LUCI_PKGARCH:=all
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

define Package/luci-app-airoha-qos-v2/conffiles
/etc/config/airoha_qos_v2
/etc/config/airoha_audit_nas
/etc/config/airoha_audit_syslog
/etc/airoha-qos-v2/dpi.json
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
