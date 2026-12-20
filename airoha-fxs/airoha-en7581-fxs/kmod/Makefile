# SPDX-License-Identifier: GPL-2.0-only
#
# Standalone out-of-tree Kbuild wrapper for airoha-en7581-fxs.ko.

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

.PHONY: all clean

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
