/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef DPI_RATE_LAB_H
#define DPI_RATE_LAB_H
#ifdef DPI_RATE_LAB_USER
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef uint64_t u64;
typedef uint32_t u32;
#else
#include <linux/types.h>
#endif

/* L3-byte policer, not a shaper or a hardware meter. One exact application
 * ID across all clients, separate LAN->WAN and WAN->LAN buckets.
 */
#define DPI_RATE_ID_LEN 32U
#define DPI_RATE_RULE_CAP 128U
#define DPI_RATE_NS 1000000000ULL
#define DPI_RATE_MAX_BPS 1000000000ULL /* bytes/sec (8 Gb/s) */
#define DPI_RATE_MAX_BURST (16U * 1024U * 1024U)
enum dpi_rate_dir { DPI_RATE_UP, DPI_RATE_DOWN, DPI_RATE_DIRS };
enum dpi_rate_decision { DPI_RATE_UNCONFIGURED, DPI_RATE_ALLOW, DPI_RATE_DROP, DPI_RATE_INVALID };
struct dpi_rate_bucket {
	u64 bytes_ps, cap, credit, last_ns;
	u64 passed_bytes, dropped_bytes, passed_pkts, dropped_pkts;
};
int dpi_rate_configure(const char *id, enum dpi_rate_dir dir, u64 bytes_ps,
		       u32 burst, u64 now);
enum dpi_rate_decision dpi_rate_check(const char *id, enum dpi_rate_dir dir,
				     u64 charge, u64 now);
int dpi_rate_snapshot(const char *id, enum dpi_rate_dir dir, struct dpi_rate_bucket *out);
int dpi_rate_charge_metadata(u32 len, u32 hdr, u32 gso_size, u32 reported_segs,
			     bool dodgy, u64 *charge);
#ifndef DPI_RATE_LAB_USER
struct sk_buff;
int dpi_rate_charge_l3(const struct sk_buff *skb, u64 *charge);
#endif
#endif
