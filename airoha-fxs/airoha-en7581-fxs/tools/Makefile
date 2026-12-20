# SPDX-License-Identifier: GPL-2.0-only
#
# Build clean-room userspace diagnostic CLI (airoha-fxs-ctl).

CC      ?= gcc
CFLAGS  ?= -O2
CFLAGS  += -std=c11 -Wall -Wextra -Werror -I../include
LDFLAGS ?=

TARGET  := airoha-fxs-ctl

.PHONY: all clean

all: $(TARGET)

$(TARGET): airoha-fxs-ctl.c ../include/uapi/linux/airoha_fxs.h
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

clean:
	rm -f $(TARGET)
