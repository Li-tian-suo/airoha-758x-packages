# SPDX-License-Identifier: GPL-2.0-only
#
# OpenWrt package: kmod-airoha-wfo (host side of the WFO firmware plugin).
# Guarded by @TARGET_airoha.  The firmware-side plugin is compiled into the
# OpenNPU image by airoha-npu-firmware (WIFI != NOWIFI).

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=airoha-npu-wfo
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define KernelPackage/airoha-wfo
  SUBMENU:=Network Support
  TITLE:=Airoha OpenNPU WiFi offload site/queue control
  DEPENDS:=@TARGET_airoha
  FILES:=$(PKG_BUILD_DIR)/kernel/airoha-wfo.ko
  AUTOLOAD:=$(call AutoLoad,55,airoha-wfo)
endef

define KernelPackage/airoha-wfo/description
 Host side of the clean-room OpenNPU WFO plugin: per-station queue limit and
 CoDel site table, host-shared generic TX/RX descriptor rings and the narrow
 mt76-facing hook (station add/del, tx-done, descriptor submit).  Silicon
 RRO/BA ring programming is not provided.
endef

define Build/Prepare
	rm -rf $(PKG_BUILD_DIR)
	mkdir -p $(PKG_BUILD_DIR)/kernel
	$(CP) $(CURDIR)/kernel/* $(PKG_BUILD_DIR)/kernel/
	$(CP) $(CURDIR)/include $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(MAKE) -C $(LINUX_DIR) $(KERNEL_MAKE_FLAGS) \
		M="$(PKG_BUILD_DIR)/kernel" modules
endef

$(eval $(call KernelPackage,airoha-wfo))
