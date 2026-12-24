# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
PKG_NAME:=airoha-qos-scope-probe
PKG_VERSION:=1.0.0
PKG_RELEASE:=2
PKG_LICENSE:=GPL-2.0-only
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)
include $(INCLUDE_DIR)/package.mk

define Package/airoha-qos-scope-probe
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Scoped read-only conntrack offload probe
  DEPENDS:=@TARGET_airoha +kmod-nf-conntrack-netlink
endef

define Package/airoha-qos-scope-probe/description
 Query exactly one IPv4 or IPv6 source in each conntrack direction and report
 software and hardware offload counts, without deleting or modifying flows.
 No service or automatic activation.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/ct_scope_probe.c ./src/ppe_scope_probe.c ./src/nft_gen_probe.c $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -std=c11 -Wall -Wextra -Werror -o $(PKG_BUILD_DIR)/ct-scope-probe $(PKG_BUILD_DIR)/ct_scope_probe.c
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -std=c11 -Wall -Wextra -Werror -o $(PKG_BUILD_DIR)/ppe-scope-probe $(PKG_BUILD_DIR)/ppe_scope_probe.c
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -std=c11 -Wall -Wextra -Werror -o $(PKG_BUILD_DIR)/nft-gen-probe $(PKG_BUILD_DIR)/nft_gen_probe.c
endef

define Package/airoha-qos-scope-probe/install
	$(INSTALL_DIR) $(1)/usr/libexec
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/ct-scope-probe $(1)/usr/libexec/airoha-qos-ct-scope-probe
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/ppe-scope-probe $(1)/usr/libexec/airoha-qos-ppe-scope-probe
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/nft-gen-probe $(1)/usr/libexec/airoha-qos-nft-gen-probe
endef

$(eval $(call BuildPackage,airoha-qos-scope-probe))
