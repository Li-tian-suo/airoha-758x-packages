// SPDX-License-Identifier: GPL-2.0-only
/* Explicit immutable compatibility scope: an empty list observes nothing.
 * No user can accidentally activate global DPI through a UI toggle. */
#include <linux/module.h>
#include <linux/inet.h>
#include <linux/ipv6.h>
#include <linux/slab.h>
#include <net/ipv6.h>
#include <net/netfilter/nf_conntrack.h>
#include "airoha-dpi.h"

#define DPI_SCOPE_MAX 64
static char scope_ipv4[16 * DPI_SCOPE_MAX];
static char scope_ipv6[40 * DPI_SCOPE_MAX];
module_param_string(ponwrt_scope_ipv4, scope_ipv4, sizeof(scope_ipv4), 0444);
module_param_string(ponwrt_scope_ipv6, scope_ipv6, sizeof(scope_ipv6), 0444);
MODULE_PARM_DESC(ponwrt_scope_ipv4, "Explicit owned-device IPv4 address list; empty default");
MODULE_PARM_DESC(ponwrt_scope_ipv6, "Explicit owned-device global/ULA IPv6 address list; empty default");

static __be32 scoped4[DPI_SCOPE_MAX];
static struct in6_addr scoped6[DPI_SCOPE_MAX];
static unsigned int n4, n6;

static bool valid4(__be32 a)
{
	u32 host = ntohl(a);
	u8 first = host >> 24;

	return first && first != 127 && first < 224 &&
	       (host & 0xffff0000U) != 0xa9fe0000U;
}

static bool valid6(const struct in6_addr *a)
{
	/* Only global unicast or unique-local addresses. */
	return (a->s6_addr[0] & 0xe0) == 0x20 ||
	       (a->s6_addr[0] & 0xfe) == 0xfc;
}

static int parse_scope(const char *input, bool v6)
{
	char *copy, *cur, *item;
	int ret = 0;

	if (!input[0])
		return 0;
	copy = kstrdup(input, GFP_KERNEL);
	if (!copy)
		return -ENOMEM;
	cur = copy;
	while ((item = strsep(&cur, ",")) != NULL) {
		const char *end = NULL;
		unsigned int i;
		bool duplicate = false;

		if (!*item) {
			ret = -EINVAL;
			break;
		}
		if (v6) {
			struct in6_addr a;

			if (!in6_pton(item, -1, a.s6_addr, -1, &end) ||
			    !end || *end || !valid6(&a)) {
				ret = -EINVAL;
				break;
			}
			for (i = 0; i < n6; i++)
				if (ipv6_addr_equal(&scoped6[i], &a))
					duplicate = true;
			if (duplicate)
				continue;
			if (n6 >= DPI_SCOPE_MAX) {
				ret = -E2BIG;
				break;
			}
			scoped6[n6++] = a;
		} else {
			__be32 a;

			if (!in4_pton(item, -1, (u8 *)&a, -1, &end) ||
			    !end || *end || !valid4(a)) {
				ret = -EINVAL;
				break;
			}
			for (i = 0; i < n4; i++)
				if (scoped4[i] == a)
					duplicate = true;
			if (duplicate)
				continue;
			if (n4 >= DPI_SCOPE_MAX) {
				ret = -E2BIG;
				break;
			}
			scoped4[n4++] = a;
		}
	}
	kfree(copy);
	return ret;
}

int dpi_scope_init(void)
{
	int ret;

	n4 = 0;
	n6 = 0;
	ret = parse_scope(scope_ipv4, false);

	if (!ret)
		ret = parse_scope(scope_ipv6, true);
	if (ret) {
		n4 = 0;
		n6 = 0;
	}
	return ret;
}

static bool tuple_match(const struct nf_conntrack_tuple *t)
{
	unsigned int i;

	if (t->src.l3num == NFPROTO_IPV4) {
		for (i = 0; i < n4; i++)
			if (t->src.u3.ip == scoped4[i])
				return true;
	} else if (t->src.l3num == NFPROTO_IPV6) {
		for (i = 0; i < n6; i++)
			if (ipv6_addr_equal(&t->src.u3.in6, &scoped6[i]))
				return true;
	}
	return false;
}

bool dpi_scope_match_ct(const struct nf_conn *ct)
{
	if (!ct || !dpi_ct_supported_zone(ct) || nf_ct_is_dying(ct))
		return false;
	/* Original source covers egress NAT, reply source covers incoming DNAT. */
	return tuple_match(&ct->tuplehash[IP_CT_DIR_ORIGINAL].tuple) ||
	       tuple_match(&ct->tuplehash[IP_CT_DIR_REPLY].tuple);
}

unsigned int dpi_scope_count(bool v6)
{
	return v6 ? n6 : n4;
}
