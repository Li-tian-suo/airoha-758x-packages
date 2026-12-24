# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-airoha-qos-compat
PKG_VERSION:=1.0.0
PKG_RELEASE:=4
PKG_LICENSE:=GPL-2.0-only
LUCI_TITLE:=Airoha QoS - PonWrt compatibility diagnostics
LUCI_DESCRIPTION:=Native recognition, device inventory and scoped app-rate preview; no activation.
LUCI_DEPENDS:=@TARGET_airoha +luci-base +rpcd-mod-ucode +ucode-mod-fs +nftables-json
LUCI_PKGARCH:=all
# Keep the original allocator/parser in a private namespace. No original
# init/hotplug, RPC services, UCI or hardware apply program are copied.
COMPAT_SRC:=$(realpath $(CURDIR)/../luci-app-airoha-qos/root/usr/share/ucode/airoha)
PKG_FILE_DEPENDS += $(wildcard $(COMPAT_SRC)/*.uc) $(CURDIR)/../scripts/stage-ponwrt-compat-modules.py
define Build/Prepare/luci-app-airoha-qos-compat
	python3 $(CURDIR)/../scripts/stage-ponwrt-compat-modules.py $(COMPAT_SRC) $(PKG_BUILD_DIR)/root/usr/share/ucode/airoha_compat
endef
include $(TOPDIR)/feeds/luci/luci.mk
