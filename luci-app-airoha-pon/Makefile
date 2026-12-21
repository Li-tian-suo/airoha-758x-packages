# SPDX-License-Identifier: GPL-2.0-only
#
# LuCI cockpit for the Airoha xPON line: protocol, authentication,
# optical DDMI telemetry, identity overrides, diagnostics, and CPU frequency control.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-pon
LUCI_TITLE:=LuCI Airoha xPON cockpit
LUCI_DESCRIPTION:=xPON line protocol, authentication, 5 second optical DDMI dashboard, OMCI/factory identity override manager, SoC hardware diagnostics, and CPU frequency/thermal control for Airoha SoCs
LUCI_DEPENDS:=@TARGET_airoha +luci-base +luci-lib-airoha-ui +rpcd-mod-ucode +airoha-soc-ctl +airoha-fault-logd
LUCI_PKGARCH:=all
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

define Package/luci-app-airoha-pon/conffiles
/etc/config/airoha_cpufreq
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
