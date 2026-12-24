# SPDX-License-Identifier: GPL-2.0-only
#
# LuCI cockpit for Airoha AN7581 / AN7583 Smart Hardware SQM, DPI, and Offload.

include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-qos
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack

LUCI_TITLE:=LuCI Airoha Smart Hardware SQM & Live Cockpit
LUCI_DESCRIPTION:=Airoha AN7581/AN7583 hardware SQM cockpit featuring first-packet L7 DPI (TLS/QUIC SNI, HTTP Host, OpenAppFilter custom rules, anti-BT), 8-queue QDMA WRR weights and shapers, live conntrack inspection, per-device and per-app rate limiting, RTT autorate, behavior audit with WebDAV NAS / Syslog exporters, and SoC offload/crypto diagnostics.
LUCI_DEPENDS:=@TARGET_airoha +kmod-airoha-dpi +kmod-airoha-ifc-qos +luci-base +luci-lib-airoha-ui +tc +kmod-sched-core +kmod-sched-ets +kmod-sched-flower +kmod-sched-act-police +rpcd-mod-ucode +ucode-mod-fs +ucode-mod-uci +ucode-mod-socket +airoha-soc-ctl +curl +ethtool
LUCI_PKGARCH:=all
LUCI_MAINTAINER:=Airoha Open SoC Enablement Stack

define Package/luci-app-airoha-qos/conffiles
/etc/config/airoha_qos
/etc/config/airoha_audit_syslog
/etc/config/airoha_audit_nas
/etc/airoha-qos/custom_oaf.cfg
/etc/airoha-qos/app_signatures.json
endef



include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
