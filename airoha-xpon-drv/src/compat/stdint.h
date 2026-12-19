/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Kernel-build compatibility shim: the clean-room ABI headers under
 * airoha-soc-specs/include are shared with host-side C11 tools and include
 * <stdint.h>/<stdbool.h>.  The kernel build uses -nostdinc, so map those
 * standard names onto the fixed-width Linux kernel types for this module
 * directory only.  Nothing here is exported or shipped to user space.
 */
#ifndef AIROHA_KMOD_COMPAT_STDINT_H
#define AIROHA_KMOD_COMPAT_STDINT_H

#include <linux/types.h>

typedef s8  int8_t;
typedef u8  uint8_t;
typedef s16 int16_t;
typedef u16 uint16_t;
typedef s32 int32_t;
typedef u32 uint32_t;
typedef s64 int64_t;
typedef u64 uint64_t;

#endif /* AIROHA_KMOD_COMPAT_STDINT_H */
