# SPDX-License-Identifier: GPL-2.0-only
#
# Airoha Open SoC xPON driver package: kmod-airoha-bosa, kmod-airoha-pon-phy
# and kmod-airoha-xpon.  All three packages are restricted to @TARGET_airoha.
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=airoha-xpon-drv
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_DEPENDS:=airoha-soc-specs

include $(INCLUDE_DIR)/package.mk

define KernelPackage/airoha-bosa
  SUBMENU:=Airoha SoC
  TITLE:=Airoha SIF I2C BOSA/DDMI driver with NVMEM calibration
  DEPENDS:=@TARGET_airoha +kmod-hwmon-core
  FILES:=$(PKG_BUILD_DIR)/airoha-bosa.ko
  AUTOLOAD:=$(call AutoProbe,airoha-bosa)
endef

define KernelPackage/airoha-bosa/description
 SIF I2C master at 0x1fbf8000 for A0h/A2h optical modules, hwmon DDMI
 attributes, NVMEM "bosa" calibration synthesis for UX3363/UX3320/GN28L95/
 EN7572, and dual software/hardware TX_DISABLE lockout.
endef

define KernelPackage/airoha-pon-phy
  SUBMENU:=Airoha SoC
  TITLE:=Airoha PON PHY page, digital guard and sync/burst calibration driver
  DEPENDS:=@TARGET_airoha
  FILES:=$(PKG_BUILD_DIR)/airoha-pon-phy.ko
  AUTOLOAD:=$(call AutoProbe,airoha-pon-phy)
endef

define KernelPackage/airoha-pon-phy/description
 Per-SoC PON/XFI SerDes page bases for AN7581/AN7583/AN7552, the 0x1faf0000
 digital offset guard, and XG-PON/XGS-PON/10G-EPON/GPON synchronisation and
 burst-calibration state machines.
endef

define KernelPackage/airoha-xpon
  SUBMENU:=Airoha SoC
  TITLE:=Airoha xPON MAC platform driver and Generic Netlink control
  DEPENDS:=@TARGET_airoha +kmod-airoha-bosa +kmod-airoha-pon-phy +kmod-airoha-ppe-ext +kmod-airoha-en7572
  FILES:=$(PKG_BUILD_DIR)/airoha-xpon.ko
  AUTOLOAD:=$(call AutoProbe,airoha-xpon)
endef

define KernelPackage/airoha-xpon/description
 xPON MAC platform driver: pon0 netdev, PLOAM/MPCP interrupt handling,
 active mode/auth/T-CONT tables, 7-step T-CONT drain, PLOAM key rotation,
 airoha_xpon_dp_ops registration and the "airoha_xpon" Generic Netlink family.
endef

define Build/Prepare
	rm -rf $(PKG_BUILD_DIR)
	mkdir -p $(PKG_BUILD_DIR)/include/airoha-soc
	$(CP) $(CURDIR)/src/* $(PKG_BUILD_DIR)/
	$(CP) $(CURDIR)/../airoha-soc-specs/include/*.h $(PKG_BUILD_DIR)/include/airoha-soc/
endef

define Build/Compile
	$(MAKE) -C "$(LINUX_DIR)" \
		ARCH="$(LINUX_KARCH)" \
		CROSS_COMPILE="$(TARGET_CROSS)" \
		M="$(PKG_BUILD_DIR)" \
		modules
endef

$(eval $(call KernelPackage,airoha-bosa))
$(eval $(call KernelPackage,airoha-pon-phy))
$(eval $(call KernelPackage,airoha-xpon))
