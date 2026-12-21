# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=airoha-eip93-kmod
PKG_VERSION:=1.0.0
PKG_RELEASE:=1

include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/airoha-eip93
  SUBMENU:=Airoha SoC
  TITLE:=Airoha EIP-93 AES skcipher crypto engine driver
  DEPENDS:=@TARGET_airoha
  MAINTAINER:=Airoha Open SoC Clean-Room Project
  CONFLICTS:=kmod-eip93 kmod-crypto-hw-eip93
  FILES:=$(PKG_BUILD_DIR)/airoha_eip93.ko
  AUTOLOAD:=$(call AutoProbe,airoha_eip93)
endef

define KernelPackage/airoha-eip93/description
 Clean-room EIP-93 packet engine driver at 0x1fb70000 registering
 ecb(aes), cbc(aes) and ctr(aes) with the Linux Crypto API.  ahash and
 XFRM/IPsec ESP offload are not registered in this revision.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)/include/airoha-soc $(PKG_BUILD_DIR)/include/kshim
	$(CP) ./src/* $(PKG_BUILD_DIR)/
	$(CP) ../../airoha-soc-specs/include/*.h $(PKG_BUILD_DIR)/include/airoha-soc/
	$(CP) ../../airoha-dataplane-core/include/kshim/*.h $(PKG_BUILD_DIR)/include/kshim/
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" \
		EXTRA_CFLAGS="-I$(PKG_BUILD_DIR)/include/airoha-soc -I$(PKG_BUILD_DIR)/include/kshim" \
		modules
endef

$(eval $(call KernelPackage,airoha-eip93))
