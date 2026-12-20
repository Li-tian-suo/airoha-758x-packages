# SPDX-License-Identifier: GPL-2.0-only
#
# OpenWrt / ImmortalWrt package Makefile for the clean-room, zero-blob
# Airoha EN7581 / AN7581 + Si32192 FXS/POTS driver stack.

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=airoha-en7581-fxs
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_DEPENDS:=airoha-soc-specs

SOC_SPECS_INC:=$(realpath $(CURDIR))/../../airoha-soc-specs/include

include $(INCLUDE_DIR)/package.mk

define KernelPackage/airoha-en7581-fxs
  SUBMENU:=Airoha SoC
  TITLE:=Airoha EN7581 / Si32192 zero-blob FXS/POTS driver
  DEPENDS:=@TARGET_airoha
  MAINTAINER:=Airoha Open SoC Clean-Room Project
  FILES:=$(PKG_BUILD_DIR)/kmod/airoha-en7581-fxs.ko
  AUTOLOAD:=$(call AutoProbe,airoha-en7581-fxs)
endef

define KernelPackage/airoha-en7581-fxs/description
  Clean-room, pure GPL-2.0-only, zero-binary-blob Linux kernel driver for the
  Airoha EN7581 / AN7581 PCM1/ISI-SPI controller and Skyworks/Silicon Labs
  Si32192-A-FM1 SLIC (built-in ROM DSP mode) on the Gemtek XG2010G gateway.
  Exposes /dev/fxs0 (8 kHz S16_LE PCM + FXS_IOC_* ioctls), /sys/class/fxs/fxs0/
  controls (including Bell 202 Type-I caller ID via ring_cid), optional LED
  trigger "fxs0", and optional ALSA PCM support without any firmware blobs.
endef

define Package/airoha-fxs-tools
  SECTION:=utils
  CATEGORY:=Utilities
  SUBMENU:=Telephony
  TITLE:=Userspace diagnostic CLI for Airoha EN7581 FXS driver
  DEPENDS:=@TARGET_airoha +kmod-airoha-en7581-fxs
endef

define Package/airoha-fxs-tools/description
  Clean-room userspace diagnostic CLI (airoha-fxs-ctl) for querying status,
  controlling linefeed/ringing/tones/AC impedance, running PCM digital
  loopback self-tests, and monitoring hook events on /dev/fxs0.
endef

define Build/Prepare
	rm -rf $(PKG_BUILD_DIR)
	mkdir -p $(PKG_BUILD_DIR)/include
	$(CP) ./include ./kmod ./tools $(PKG_BUILD_DIR)/
	if [ -f "$(STAGING_DIR)/usr/include/airoha-soc/airoha_en7581_pcm_hw.h" ]; then \
		$(CP) "$(STAGING_DIR)/usr/include/airoha-soc/airoha_en7581_pcm_hw.h" \
		      "$(STAGING_DIR)/usr/include/airoha-soc/si3219x_hw.h" \
		      $(PKG_BUILD_DIR)/include/; \
	else \
		$(CP) "$(SOC_SPECS_INC)/airoha_en7581_pcm_hw.h" \
		      "$(SOC_SPECS_INC)/si3219x_hw.h" \
		      $(PKG_BUILD_DIR)/include/; \
	fi
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)/kmod" modules
	$(MAKE) -C "$(PKG_BUILD_DIR)/tools" \
		CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS) -std=c11 -Wall -Wextra -Werror -I../include" \
		LDFLAGS="$(TARGET_LDFLAGS)"
endef

define Package/airoha-fxs-tools/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/tools/airoha-fxs-ctl $(1)/usr/sbin/airoha-fxs-ctl
endef

$(eval $(call KernelPackage,airoha-en7581-fxs))
$(eval $(call BuildPackage,airoha-fxs-tools))
