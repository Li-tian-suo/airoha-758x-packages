# SPDX-License-Identifier: GPL-2.0-only OR MIT
HOSTCC ?= gcc
CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -I../include \
          -I../../airoha-npu-wfo/include \
          -I../../airoha-soc-specs/include
ALGO_SRC := ../src/algo_tunnel.c ../src/algo_sqm.c ../src/algo_dba.c \
            ../src/algo_m2u.c ../src/algo_wfo.c ../src/algo_dpi.c \
            ../src/algo_tr471.c

all: test_algo

test_algo: test_algo.c $(ALGO_SRC) $(wildcard ../include/*.h) $(wildcard ../../airoha-npu-wfo/include/*.h)
	$(HOSTCC) $(CFLAGS) test_algo.c $(ALGO_SRC) -o test_algo

run: test_algo
	./test_algo

clean:
	rm -f test_algo

.PHONY: all run clean
