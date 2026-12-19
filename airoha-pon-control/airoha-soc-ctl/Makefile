# SPDX-License-Identifier: GPL-2.0-only
CC ?= gcc
CFLAGS ?= -O2 -g
WARNINGS := -std=c11 -Wall -Wextra -Werror
CPPFLAGS := -I../common -I../../airoha-soc-specs/include
LDFLAGS ?=
SRCS := src/main.c ../common/airoha_nl.c

.PHONY: all clean
all: airoha-soc-ctl

airoha-soc-ctl: $(SRCS) ../common/airoha_nl.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -o $@ $(SRCS) $(LDFLAGS)

clean:
	rm -f airoha-soc-ctl
