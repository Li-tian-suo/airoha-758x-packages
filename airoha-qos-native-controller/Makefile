# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
PKG_NAME:=airoha-qos-native-controller
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)
include $(INCLUDE_DIR)/package.mk

define Package/airoha-qos-native-controller
  SECTION:=net
  CATEGORY:=Network
  TITLE:=PonWrt bounded scoped native application rate test controller
  DEPENDS:=@TARGET_airoha +ucode +ucode-mod-fs +luci-app-airoha-qos-compat +kmod-airoha-dpi-native +airoha-qos-scope-probe
endef

define Package/airoha-qos-native-controller/description
 Explicit root CLI for generation-guarded, bounded exact-address test only.
 No service, autoload or LuCI write RPC. Private guarded writer required at
 runtime; no stock nft writer fallback. Recovery only touches matching scope.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/native_proc_write.c $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -std=c11 -Wall -Wextra -Werror -o $(PKG_BUILD_DIR)/native-proc-write $(PKG_BUILD_DIR)/native_proc_write.c
endef

define Package/airoha-qos-native-controller/install
	$(CP) ./root/* $(1)/
	$(INSTALL_DIR) $(1)/usr/libexec
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/native-proc-write $(1)/usr/libexec/airoha-qos-native-proc-write
	chmod 0700 $(1)/usr/sbin/airoha-qos-native $(1)/usr/libexec/airoha-qos-native-controller.uc
endef

$(eval $(call BuildPackage,airoha-qos-native-controller))
