# SPDX-License-Identifier: GPL-2.0-only
obj-m += airoha-bosa.o airoha-pon-phy.o airoha-xpon.o

airoha-bosa-y := bosa_sif.o bosa_nvmem.o airoha_bosa.o
airoha-pon-phy-y := pon_phy.o pon_phy_pma.o pon_phy_sync.o
airoha-xpon-y := xpon_main.o xpon_tcont.o xpon_xgpon.o xpon_netlink.o

ccflags-y += -I$(src)/compat
ccflags-y += -I$(src)/include/airoha-soc
ccflags-y += -I$(STAGING_DIR)/usr/include/airoha-soc
