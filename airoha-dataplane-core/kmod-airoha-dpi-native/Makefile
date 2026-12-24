# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
PKG_NAME:=airoha-dpi-native-kmod
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

NATIVE_ROOT:=$(realpath $(CURDIR)/../..)
NATIVE_M:=$(PKG_BUILD_DIR)/native-src/airoha-dataplane-core/kmod-airoha-dpi/src
PKG_FILE_DEPENDS += $(NATIVE_ROOT)/scripts/prepare-native-scoped-module.py \
	$(wildcard $(NATIVE_ROOT)/airoha-dataplane-core/kmod-airoha-dpi/src/*) \
	$(wildcard $(CURDIR)/src/*)

define KernelPackage/airoha-dpi-native
  SUBMENU:=Airoha SoC
  TITLE:=PonWrt explicitly scoped native application DPI and rate meter
  DEPENDS:=@TARGET_airoha +kmod-nf-conntrack
  CONFLICTS:=kmod-airoha-dpi
  FILES:=$(NATIVE_M)/airoha_dpi_native.ko
  # Deliberately no AUTOLOAD: controller must stage and arm a scope.
endef

define KernelPackage/airoha-dpi-native/description
 Aggregate app recognition and native host/application rate control for an
 explicitly configured device MAC and IP scope on one exact LAN/WAN pair.
 Disarmed by default. No hardware RPC, global flow flush, local DNS audit or
 per-flow log export. Requires independently verified offload gate.
endef

define Build/Prepare
	python3 $(NATIVE_ROOT)/scripts/prepare-native-scoped-module.py $(NATIVE_ROOT) $(PKG_BUILD_DIR)/native-src
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(NATIVE_M)" modules
endef

$(eval $(call KernelPackage,airoha-dpi-native))
