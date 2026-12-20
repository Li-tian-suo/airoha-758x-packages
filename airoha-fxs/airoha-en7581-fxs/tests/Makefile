# SPDX-License-Identifier: GPL-2.0-only
#
# Host C11 unit test runner (builds inside a temporary directory to keep the
# repository 100% free of compiled binary artifacts).

CC         ?= gcc
SOC_SPECS  := ../../../airoha-soc-specs/include
CFLAGS     := -O2 -std=c11 -Wall -Wextra -Werror -I$(SOC_SPECS) -I../include -I../kmod
SANITIZERS ?= -fsanitize=address,undefined
LDLIBS     := -lm

.PHONY: check test

check: test

test:
	@tmpdir=$$(mktemp -d); trap 'rm -rf "$$tmpdir"' EXIT; \
	$(CC) $(CFLAGS) $(SANITIZERS) test_fxs_abi_and_dsp.c -o "$$tmpdir/test_fxs_abi_and_dsp" $(LDLIBS) && \
	"$$tmpdir/test_fxs_abi_and_dsp"
