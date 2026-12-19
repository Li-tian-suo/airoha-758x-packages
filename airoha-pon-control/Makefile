# SPDX-License-Identifier: GPL-2.0-only
#
# OpenWrt package definition for the Airoha clean-room userspace control plane.
# Host builds use Makefile.host or the component Makefiles directly.

include $(TOPDIR)/rules.mk

PKG_NAME:=airoha-pon-control
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Team <airoha-open-soc@example.invalid>
PKG_BUILD_PARALLEL:=1
PKG_FLAGS:=nonshared
PKG_BUILD_DEPENDS:=airoha-soc-specs

PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)

# The target is the ARM64 Airoha SoC family (AN7581/AN7583/AN7552).  The
# OpenWrt Rust toolchain is expected to provide this musl target.
RUST_TARGET:=aarch64-unknown-linux-musl
# Host cargo with the aarch64-unknown-linux-musl std target installed.
# Override on the make command line when cargo is not on PATH.
RUST_CARGO?=cargo

include $(INCLUDE_DIR)/package.mk

define Package/airoha-common
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Shared OpenWrt dependencies for Airoha PON userspace
  DEPENDS:=@TARGET_airoha
endef

define Package/airoha-common/description
  Common package marker for the Airoha OMCI, OAM and SoC control tools.
endef

define Package/airoha-omcid
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Airoha G.988 OMCI daemon and utility
  DEPENDS:=@TARGET_airoha +procd +airoha-common
endef

define Package/airoha-omcid/description
  Clean-room Rust OMCI daemon for Airoha xPON ONUs.  It speaks the
  airoha_xpon Generic Netlink ABI, provides G.988 baseline/extended framing,
  an ONU-side MIB server for the mandatory managed entities, vendor
  interoperability profiles, NVMEM identity reading and PLOAM key rotation.
endef

define Package/airoha-oamd
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Airoha 10G-EPON MPCP/CTC OAM daemon
  DEPENDS:=@TARGET_airoha +procd +airoha-common
endef

define Package/airoha-oamd/description
  Clean-room C11 daemon implementing IEEE 802.3av MPCP registration,
  IEEE 802.3ah/CTC OAM discovery, LOID/password authentication, event
  notification, remote loopback and post-authentication provisioning over
  the airoha_xpon Generic Netlink family.
endef

define Package/airoha-soc-ctl
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Airoha SoC/xPON/PPE/NPU diagnostics CLI
  DEPENDS:=@TARGET_airoha +airoha-common
endef

define Package/airoha-soc-ctl/description
  JSON-capable diagnostic and control CLI for airoha_xpon, airoha_qos,
  airoha_npu and airoha_soc Generic Netlink families.  It implements the
  COMMON_CONTRACT CLI commands and human-readable PPE/IFC/QDMA/NPU/BOSA
  formatting without libnl.
endef

define Build/Prepare
	rm -rf $(PKG_BUILD_DIR)
	mkdir -p $(PKG_BUILD_DIR)/airoha-omcid/src
	mkdir -p $(PKG_BUILD_DIR)/airoha-oamd/src
	mkdir -p $(PKG_BUILD_DIR)/airoha-soc-ctl/src
	mkdir -p $(PKG_BUILD_DIR)/common
	mkdir -p $(PKG_BUILD_DIR)/files
	$(CP) ./airoha-omcid/Cargo.toml ./airoha-omcid/Cargo.lock $(PKG_BUILD_DIR)/airoha-omcid/
	$(CP) ./airoha-omcid/src/. $(PKG_BUILD_DIR)/airoha-omcid/src/
	$(CP) ./airoha-oamd/src/main.c $(PKG_BUILD_DIR)/airoha-oamd/src/
	$(CP) ./airoha-soc-ctl/src/main.c $(PKG_BUILD_DIR)/airoha-soc-ctl/src/
	$(CP) ./common/airoha_nl.h ./common/airoha_nl.c $(PKG_BUILD_DIR)/common/
	$(CP) ./files/. $(PKG_BUILD_DIR)/files/
endef

define Build/Compile
	( cd $(PKG_BUILD_DIR)/airoha-omcid && \
		CARGO_TARGET_DIR=$(PKG_BUILD_DIR)/cargo-target \
		CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_LINKER="$(TARGET_CC)" \
		$(RUST_CARGO) build --release --locked --offline --target $(RUST_TARGET) )
	$(TARGET_CC) $(TARGET_CFLAGS) -std=c11 -Wall -Wextra \
		-I$(PKG_BUILD_DIR)/common \
		-I$(STAGING_DIR)/usr/include/airoha-soc \
		-o $(PKG_BUILD_DIR)/airoha-oamd.bin \
		$(PKG_BUILD_DIR)/airoha-oamd/src/main.c \
		$(PKG_BUILD_DIR)/common/airoha_nl.c \
		$(TARGET_LDFLAGS)
	$(TARGET_CC) $(TARGET_CFLAGS) -std=c11 -Wall -Wextra \
		-I$(PKG_BUILD_DIR)/common \
		-I$(STAGING_DIR)/usr/include/airoha-soc \
		-o $(PKG_BUILD_DIR)/airoha-soc-ctl.bin \
		$(PKG_BUILD_DIR)/airoha-soc-ctl/src/main.c \
		$(PKG_BUILD_DIR)/common/airoha_nl.c \
		$(TARGET_LDFLAGS)
endef

define Package/airoha-common/conffiles
/etc/config/airoha-xpon
endef

define Package/airoha-common/install
	$(INSTALL_DIR) $(1)/usr/lib/airoha-packages
	$(INSTALL_DATA) ./files/airoha-package-marker $(1)/usr/lib/airoha-packages/pon-control
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d $(1)/etc/uci-defaults
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/files/airoha-xpon.config $(1)/etc/config/airoha-xpon
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/files/airoha-xpon.init $(1)/etc/init.d/airoha-xpon
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/files/03_pon_data $(1)/etc/uci-defaults/03_pon_data
endef

define Package/airoha-omcid/conffiles
/etc/config/airoha-omcid
/etc/airoha/omci-identity.conf
endef

define Package/airoha-omcid/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/cargo-target/$(RUST_TARGET)/release/airoha-omcid \
		$(1)/usr/sbin/airoha-omcid
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/files/airoha-omcid.init $(1)/etc/init.d/airoha-omcid
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/files/airoha-omcid.config $(1)/etc/config/airoha-omcid
	$(INSTALL_DIR) $(1)/etc/airoha
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/files/omci-identity.conf $(1)/etc/airoha/omci-identity.conf
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/files/omci-identity.conf.example $(1)/etc/airoha/omci-identity.conf.example
endef

define Package/airoha-oamd/conffiles
/etc/config/airoha-oamd
endef

define Package/airoha-oamd/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/airoha-oamd.bin $(1)/usr/sbin/airoha-oamd
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/files/airoha-oamd.init $(1)/etc/init.d/airoha-oamd
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/files/airoha-oamd.config $(1)/etc/config/airoha-oamd
endef

define Package/airoha-soc-ctl/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/airoha-soc-ctl.bin $(1)/usr/sbin/airoha-soc-ctl
endef

$(eval $(call BuildPackage,airoha-common))
$(eval $(call BuildPackage,airoha-omcid))
$(eval $(call BuildPackage,airoha-oamd))
$(eval $(call BuildPackage,airoha-soc-ctl))
