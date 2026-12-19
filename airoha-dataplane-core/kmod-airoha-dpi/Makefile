# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=airoha-dpi-kmod
PKG_VERSION:=1.0.0
PKG_RELEASE:=1

include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/airoha-dpi
  SUBMENU:=Airoha SoC
  TITLE:=Airoha clean-room L7 first-packet DPI conntrack marker
  DEPENDS:=@TARGET_airoha +kmod-nf-conntrack
  MAINTAINER:=Airoha Open SoC Clean-Room Project
  FILES:=$(PKG_BUILD_DIR)/airoha_dpi.ko
  AUTOLOAD:=$(call AutoProbe,airoha_dpi)
endef

define KernelPackage/airoha-dpi/description
 Clean-room Netfilter L7 DPI engine inspecting initial TLS SNI, HTTP Host,
 and QUIC UDP/443 traffic to write application class IDs into the top byte
 of nf_conn->mark (0xff000000) for QoS v2 DSCP/queue steering and auditing.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)/include/airoha-soc
	$(CP) ./src/* $(PKG_BUILD_DIR)/
	$(CP) ../../airoha-soc-specs/include/*.h $(PKG_BUILD_DIR)/include/airoha-soc/
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" \
		EXTRA_CFLAGS="-I$(PKG_BUILD_DIR)/include/airoha-soc" \
		modules
endef

$(eval $(call KernelPackage,airoha-dpi))
