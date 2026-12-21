# SPDX-License-Identifier: GPL-2.0-only
#
# Standalone zero-dependency C11 user-space helpers for Airoha AN7581/AN7583:
#   - airoha-iptv-msd: Multicast / FCC / RTSP to HTTP unicast hub
#   - airoha-iptv-m2u-joiner: IGMP group membership keeper for hardware M2U / proxy
#   - airoha-mwan-tcn: 1D-TCN Multi-WAN congestion forecaster with CBF guard
#   - airoha-fault-logd: Persistent flash hardware/PON anomaly blackbox daemon

include $(TOPDIR)/rules.mk

PKG_NAME:=airoha-toys
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Airoha Open SoC Enablement Stack

include $(INCLUDE_DIR)/package.mk

define Package/airoha-iptv-msd
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Airoha lightweight Multicast/FCC/RTSP to HTTP Unicast Hub
  DEPENDS:=@TARGET_airoha
endef

define Package/airoha-iptv-msd/description
  Zero-dependency C11 IPTV multicast-to-unicast HTTP hub combining a shared
  power-of-2 ring buffer (188-byte MPEG-TS sync precache and slow-client guard)
  with Telecom/Unicom/Huawei/ZTE FCC fast channel switching and RTSP replay.
endef

define Package/airoha-iptv-m2u-joiner
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Airoha IPTV IGMPv2/v3 group membership keeper
  DEPENDS:=@TARGET_airoha
endef

define Package/airoha-iptv-m2u-joiner/description
  Lightweight IGMPv2/v3 IP_ADD_MEMBERSHIP group membership keeper for Airoha
  hardware multicast and NPU M2U offload.
endef

define Package/airoha-mwan-tcn
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Airoha Multi-WAN 1D-TCN congestion forecaster (pure C11)
  DEPENDS:=@TARGET_airoha
endef

define Package/airoha-mwan-tcn/description
  Zero-dependency pure C11 362-parameter 1D-TCN congestion forecaster with
  idle-time L2-anchored fine-tuning and 3-layer CBF safety shield for Airoha
  Multi-WAN adaptive load balancing.
endef

define Package/airoha-fault-logd
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Airoha persistent flash hardware/PON anomaly blackbox daemon
  DEPENDS:=@TARGET_airoha +procd
endef

define Package/airoha-fault-logd/description
  Zero-dependency pure C11 background watcher that persists xPON/GDM2/FE
  recovery events, PBUS/RBUS bus faults, thermal trips, and kernel crashes
  into a bounded, wear-protected JSONL blackbox on flash.
endef

define Package/airoha-fault-logd/conffiles
/etc/config/airoha_fault_log
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)/src $(PKG_BUILD_DIR)/files
	$(CP) ./src/. $(PKG_BUILD_DIR)/src/
	$(CP) ./files/. $(PKG_BUILD_DIR)/files/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) \
		-std=gnu11 -O2 -Wall -Wextra -Werror \
		-o $(PKG_BUILD_DIR)/airoha-iptv-msd \
		$(PKG_BUILD_DIR)/src/iptv-msd.c
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) \
		-std=gnu11 -O2 -Wall -Wextra -Werror \
		-o $(PKG_BUILD_DIR)/airoha-iptv-m2u-joiner \
		$(PKG_BUILD_DIR)/src/m2u-joiner.c
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) \
		-std=gnu11 -O2 -Wall -Wextra -Werror \
		-o $(PKG_BUILD_DIR)/airoha-mwan-tcn \
		$(PKG_BUILD_DIR)/src/mwan-tcn.c -lm
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) \
		-std=gnu11 -O2 -Wall -Wextra -Werror \
		-o $(PKG_BUILD_DIR)/airoha-fault-logd \
		$(PKG_BUILD_DIR)/src/fault-logd.c
endef

define Package/airoha-iptv-msd/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/airoha-iptv-msd $(1)/usr/sbin/airoha-iptv-msd
endef

define Package/airoha-iptv-m2u-joiner/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/airoha-iptv-m2u-joiner $(1)/usr/sbin/airoha-iptv-m2u-joiner
endef

define Package/airoha-mwan-tcn/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/airoha-mwan-tcn $(1)/usr/sbin/airoha-mwan-tcn
endef

define Package/airoha-fault-logd/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config $(1)/etc/airoha
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/airoha-fault-logd $(1)/usr/sbin/airoha-fault-logd
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/files/airoha-fault-logd.init $(1)/etc/init.d/airoha-fault-logd
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/files/airoha_fault_log.config $(1)/etc/config/airoha_fault_log
endef

$(eval $(call BuildPackage,airoha-iptv-msd))
$(eval $(call BuildPackage,airoha-iptv-m2u-joiner))
$(eval $(call BuildPackage,airoha-mwan-tcn))
$(eval $(call BuildPackage,airoha-fault-logd))
