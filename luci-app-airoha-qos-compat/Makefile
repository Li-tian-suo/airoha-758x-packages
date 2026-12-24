# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-qos-compat
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
LUCI_TITLE:=Airoha QoS - PonWrt compatibility diagnostics
LUCI_DESCRIPTION:=Read-only app recognition and catalog diagnostics; no hardware or firewall control.
LUCI_DEPENDS:=@TARGET_airoha +luci-base +rpcd-mod-ucode +ucode-mod-fs
LUCI_PKGARCH:=all
include $(TOPDIR)/feeds/luci/luci.mk
