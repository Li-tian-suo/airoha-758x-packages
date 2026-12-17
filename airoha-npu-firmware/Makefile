# SPDX-License-Identifier: GPL-2.0-only OR MIT
SOC  ?= AN7581
WIFI ?= NOWIFI

CROSS_COMPILE ?= riscv32-unknown-elf-
CC      := $(CROSS_COMPILE)gcc
OBJCOPY := $(CROSS_COMPILE)objcopy
OBJDUMP := $(CROSS_COMPILE)objdump

BUILD_DIR := build/$(SOC)_$(WIFI)
INCLUDES  := -I../airoha-soc-specs/include

CFLAGS := -march=rv32imac_zicsr -mabi=ilp32 -mcmodel=medany \
          -Os -ffreestanding -fno-builtin -fno-stack-protector \
          -Wall -Wextra -Werror -std=c11 \
          -DSOC_$(SOC) -DWIFI_$(WIFI) $(INCLUDES)

LDFLAGS := -nostdlib -Wl,-T,npu_an758x.ld -Wl,--gc-sections

all: $(BUILD_DIR)/npu_rv32.bin $(BUILD_DIR)/npu_data.bin

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/npu_rv32.elf: src/npu_core.c npu_an758x.ld | $(BUILD_DIR)
	$(CC) $(CFLAGS) src/npu_core.c $(LDFLAGS) -o $@

$(BUILD_DIR)/npu_rv32.bin: $(BUILD_DIR)/npu_rv32.elf
	$(OBJCOPY) -O binary -R .shared_dsram $< $@

$(BUILD_DIR)/npu_data.bin: $(BUILD_DIR)/npu_rv32.elf
	$(OBJCOPY) -O binary -j .shared_dsram $< $@

clean:
	rm -rf build
