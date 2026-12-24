/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DPI_NATIVE_PAIR_H
#define DPI_NATIVE_PAIR_H
#include <linux/netfilter.h>
#include <linux/mutex.h>
#include <linux/if_ether.h>

extern struct mutex dpi_native_control_lock;
int dpi_native_pair_init(void);
void dpi_native_pair_exit(void);
bool dpi_native_pair_ready(void);
bool dpi_native_armed(void);
int dpi_native_arm(const char *txid, bool arm);
int dpi_native_direction(const struct nf_hook_state *state);
const char *dpi_native_wan_name(void);
bool dpi_native_owner(bool observed, const u8 *mac);
void dpi_native_note_identity_miss(void);
u64 dpi_native_identity_misses(void);
#endif
