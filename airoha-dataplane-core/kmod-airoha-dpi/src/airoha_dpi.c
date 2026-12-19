// SPDX-License-Identifier: GPL-2.0-only
/*
 * Airoha clean-room first-packet L7 DPI classifier (TLS SNI / HTTP / QUIC).
 *
 * Inspects un-classified TCP/UDP payload flows once, matches against registered
 * domain/app signatures, writes the class id into the top byte of ct->mark
 * (mask 0xff000000), and maintains per-class packet/byte statistics exported
 * at /proc/net/airoha_dpi.  Zero vendor hooks or private skb fields are used.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/skbuff.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/tcp.h>
#include <linux/udp.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/ctype.h>
#include <net/net_namespace.h>
#include <net/netfilter/nf_conntrack.h>

#define AIROHA_DPI_MARK_SHIFT	24
#define AIROHA_DPI_MARK_MASK	0xFF000000U
#define AIROHA_DPI_MAX_RULES	32U
#define AIROHA_DPI_MAX_NAME	32U

struct airoha_dpi_rule {
	bool used;
	u8 app_id;
	char pattern[AIROHA_DPI_MAX_NAME];
	u64 packets;
	u64 bytes;
};

static DEFINE_SPINLOCK(dpi_lock);
static struct airoha_dpi_rule dpi_rules[AIROHA_DPI_MAX_RULES];
static struct proc_dir_entry *dpi_proc_entry;

static bool ci_substr(const u8 *hay, size_t hlen, const char *needle)
{
	size_t nlen = strlen(needle), i, j;

	if (!nlen || hlen < nlen)
		return false;
	for (i = 0; i + nlen <= hlen; i++) {
		for (j = 0; j < nlen; j++) {
			if (tolower(hay[i + j]) != tolower((unsigned char)needle[j]))
				break;
		}
		if (j == nlen)
			return true;
	}
	return false;
}

static bool extract_tls_sni(const u8 *p, size_t len, const u8 **sni_out,
			    size_t *sni_len_out)
{
	size_t pos, hs_len, ext_end;
	u8 sid_len;
	u16 cs_len, ext_total;

	/* TLS Record: ContentType=22 (Handshake), Version 0x03xx, ClientHello=1 */
	if (len < 43 || p[0] != 0x16 || p[1] != 0x03 || p[5] != 0x01)
		return false;
	hs_len = ((size_t)p[6] << 16) | ((size_t)p[7] << 8) | p[8];
	pos = 43;
	if (pos > len || hs_len + 9 > len + 64)
		pos = 43;
	if (pos >= len)
		return false;
	sid_len = p[pos++];
	if (pos + sid_len + 2 > len)
		return false;
	pos += sid_len;
	cs_len = ((u16)p[pos] << 8) | p[pos + 1];
	pos += 2 + cs_len;
	if (pos >= len)
		return false;
	/* compression methods length */
	if (pos + 1 + p[pos] + 2 > len)
		return false;
	pos += 1 + p[pos];
	ext_total = ((u16)p[pos] << 8) | p[pos + 1];
	pos += 2;
	ext_end = min_t(size_t, len, pos + ext_total);

	while (pos + 4 <= ext_end) {
		u16 etype = ((u16)p[pos] << 8) | p[pos + 1];
		u16 elen = ((u16)p[pos + 2] << 8) | p[pos + 3];

		pos += 4;
		if (pos + elen > ext_end)
			break;
		if (etype == 0x0000 && elen >= 5) {
			u16 name_len = ((u16)p[pos + 3] << 8) | p[pos + 4];

			if (p[pos + 2] == 0x00 && 5 + (size_t)name_len <= elen) {
				*sni_out = p + pos + 5;
				*sni_len_out = name_len;
				return true;
			}
		}
		pos += elen;
	}
	return false;
}

static u8 dpi_match_payload(const u8 *payload, size_t plen, bool is_udp,
			    u16 dport, u32 pkt_len)
{
	const u8 *sni = NULL;
	size_t sni_len = 0;
	unsigned int i;
	bool have_sni = false;
	u8 matched = 0;

	if (!is_udp && plen > 0)
		have_sni = extract_tls_sni(payload, plen, &sni, &sni_len);

	spin_lock(&dpi_lock);
	for (i = 0; i < AIROHA_DPI_MAX_RULES; i++) {
		if (!dpi_rules[i].used)
			continue;
		if (have_sni && ci_substr(sni, sni_len, dpi_rules[i].pattern)) {
			matched = dpi_rules[i].app_id;
		} else if (is_udp && dport == 443U &&
			   !strcasecmp(dpi_rules[i].pattern, "quic")) {
			matched = dpi_rules[i].app_id;
		} else if (!have_sni && plen >= 16 && !is_udp &&
			   (dport == 80U || dport == 8080U) &&
			   ci_substr(payload, min_t(size_t, plen, 256),
				     dpi_rules[i].pattern)) {
			matched = dpi_rules[i].app_id;
		}
		if (matched) {
			dpi_rules[i].packets++;
			dpi_rules[i].bytes += pkt_len;
			break;
		}
	}
	spin_unlock(&dpi_lock);
	return matched;
}

static unsigned int dpi_nf_hook(void *priv, struct sk_buff *skb,
				const struct nf_hook_state *state)
{
	enum ip_conntrack_info ctinfo;
	struct nf_conn *ct;
	u16 dport = 0;
	bool is_udp = false;
	int data_off = 0, l4_off = 0;
	u8 app_id = 0;
	u8 buf[384];
	size_t copy_len;
	u8 existing;

	if (!skb || skb_is_nonlinear(skb))
		return NF_ACCEPT;
	ct = nf_ct_get(skb, &ctinfo);
	if (!ct)
		return NF_ACCEPT;

#ifdef CONFIG_NF_CONNTRACK_MARK
	existing = (u8)((READ_ONCE(ct->mark) & AIROHA_DPI_MARK_MASK) >>
			AIROHA_DPI_MARK_SHIFT);
	if (existing) {
		unsigned int i;

		spin_lock(&dpi_lock);
		for (i = 0; i < AIROHA_DPI_MAX_RULES; i++) {
			if (dpi_rules[i].used && dpi_rules[i].app_id == existing) {
				dpi_rules[i].packets++;
				dpi_rules[i].bytes += skb->len;
				break;
			}
		}
		spin_unlock(&dpi_lock);
		return NF_ACCEPT;
	}
#else
	(void)existing;
#endif

	if (state->pf == NFPROTO_IPV4) {
		const struct iphdr *iph = ip_hdr(skb);

		if (!iph || iph->ihl < 5)
			return NF_ACCEPT;
		l4_off = skb_network_offset(skb) + iph->ihl * 4;
		if (iph->protocol == IPPROTO_TCP) {
			struct tcphdr th;

			if (skb_copy_bits(skb, l4_off, &th, sizeof(th)) < 0)
				return NF_ACCEPT;
			dport = ntohs(th.dest);
			data_off = l4_off + th.doff * 4;
		} else if (iph->protocol == IPPROTO_UDP) {
			struct udphdr uh;

			if (skb_copy_bits(skb, l4_off, &uh, sizeof(uh)) < 0)
				return NF_ACCEPT;
			dport = ntohs(uh.dest);
			is_udp = true;
			data_off = l4_off + sizeof(uh);
		} else {
			return NF_ACCEPT;
		}
	} else if (state->pf == NFPROTO_IPV6) {
		const struct ipv6hdr *ip6h = ipv6_hdr(skb);

		if (!ip6h)
			return NF_ACCEPT;
		l4_off = skb_network_offset(skb) + sizeof(*ip6h);
		if (ip6h->nexthdr == IPPROTO_TCP) {
			struct tcphdr th;

			if (skb_copy_bits(skb, l4_off, &th, sizeof(th)) < 0)
				return NF_ACCEPT;
			dport = ntohs(th.dest);
			data_off = l4_off + th.doff * 4;
		} else if (ip6h->nexthdr == IPPROTO_UDP) {
			struct udphdr uh;

			if (skb_copy_bits(skb, l4_off, &uh, sizeof(uh)) < 0)
				return NF_ACCEPT;
			dport = ntohs(uh.dest);
			is_udp = true;
			data_off = l4_off + sizeof(uh);
		} else {
			return NF_ACCEPT;
		}
	} else {
		return NF_ACCEPT;
	}

	if (data_off <= 0 || data_off >= skb->len)
		return NF_ACCEPT;
	copy_len = min_t(size_t, skb->len - data_off, sizeof(buf));
	if (skb_copy_bits(skb, data_off, buf, copy_len) < 0)
		return NF_ACCEPT;

	app_id = dpi_match_payload(buf, copy_len, is_udp, dport, skb->len);
#ifdef CONFIG_NF_CONNTRACK_MARK
	if (app_id) {
		u32 m = (READ_ONCE(ct->mark) & ~AIROHA_DPI_MARK_MASK) |
			((u32)app_id << AIROHA_DPI_MARK_SHIFT);
		WRITE_ONCE(ct->mark, m);
	}
#endif
	return NF_ACCEPT;
}

static const struct nf_hook_ops dpi_nf_ops[] = {
	{
		.hook = dpi_nf_hook,
		.pf = NFPROTO_IPV4,
		.hooknum = NF_INET_POST_ROUTING,
		.priority = NF_IP_PRI_LAST,
	},
	{
		.hook = dpi_nf_hook,
		.pf = NFPROTO_IPV6,
		.hooknum = NF_INET_POST_ROUTING,
		.priority = NF_IP6_PRI_LAST,
	},
};

static int dpi_proc_show(struct seq_file *m, void *v)
{
	unsigned int i;

	spin_lock_bh(&dpi_lock);
	for (i = 0; i < AIROHA_DPI_MAX_RULES; i++) {
		if (!dpi_rules[i].used)
			continue;
		seq_printf(m, "id=%u pattern=%s packets=%llu bytes=%llu\n",
			   dpi_rules[i].app_id, dpi_rules[i].pattern,
			   dpi_rules[i].packets, dpi_rules[i].bytes);
	}
	spin_unlock_bh(&dpi_lock);
	return 0;
}

static ssize_t dpi_proc_write(struct file *file, const char __user *ubuf,
			      size_t count, loff_t *ppos)
{
	char line[96], pat[AIROHA_DPI_MAX_NAME];
	unsigned int id = 0, i;

	if (count == 0 || count >= sizeof(line))
		return -EINVAL;
	if (copy_from_user(line, ubuf, count))
		return -EFAULT;
	line[count] = '\0';

	if (!strncmp(line, "clear", 5)) {
		spin_lock_bh(&dpi_lock);
		memset(dpi_rules, 0, sizeof(dpi_rules));
		spin_unlock_bh(&dpi_lock);
		return count;
	}
	if (sscanf(line, "add %u %31s", &id, pat) == 2 && id >= 1 && id <= 255) {
		spin_lock_bh(&dpi_lock);
		for (i = 0; i < AIROHA_DPI_MAX_RULES; i++) {
			if (!dpi_rules[i].used || !strcmp(dpi_rules[i].pattern, pat)) {
				dpi_rules[i].used = true;
				dpi_rules[i].app_id = (u8)id;
				strscpy(dpi_rules[i].pattern, pat,
					sizeof(dpi_rules[i].pattern));
				break;
			}
		}
		spin_unlock_bh(&dpi_lock);
		return count;
	}
	if (sscanf(line, "del %31s", pat) == 1) {
		spin_lock_bh(&dpi_lock);
		for (i = 0; i < AIROHA_DPI_MAX_RULES; i++) {
			if (dpi_rules[i].used && !strcmp(dpi_rules[i].pattern, pat))
				memset(&dpi_rules[i], 0, sizeof(dpi_rules[i]));
		}
		spin_unlock_bh(&dpi_lock);
		return count;
	}
	return -EINVAL;
}

static int dpi_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, dpi_proc_show, NULL);
}

static const struct proc_ops dpi_proc_ops = {
	.proc_open = dpi_proc_open,
	.proc_read = seq_read,
	.proc_write = dpi_proc_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int __init airoha_dpi_init(void)
{
	static const struct {
		u8 id;
		const char *pat;
	} defaults[] = {
		{ 1, "youtube" }, { 2, "netflix" }, { 3, "tiktok" },
		{ 4, "zoom" },    { 5, "quic" },    { 6, "steampowered" },
	};
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(defaults); i++) {
		dpi_rules[i].used = true;
		dpi_rules[i].app_id = defaults[i].id;
		strscpy(dpi_rules[i].pattern, defaults[i].pat,
			sizeof(dpi_rules[i].pattern));
	}
	ret = nf_register_net_hooks(&init_net, dpi_nf_ops, ARRAY_SIZE(dpi_nf_ops));
	if (ret)
		return ret;
	dpi_proc_entry = proc_create("airoha_dpi", 0644, init_net.proc_net,
				     &dpi_proc_ops);
	return 0;
}

static void __exit airoha_dpi_exit(void)
{
	if (dpi_proc_entry)
		proc_remove(dpi_proc_entry);
	nf_unregister_net_hooks(&init_net, dpi_nf_ops, ARRAY_SIZE(dpi_nf_ops));
}

module_init(airoha_dpi_init);
module_exit(airoha_dpi_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Airoha Open SoC Clean-Room Project");
MODULE_DESCRIPTION("Airoha clean-room first-packet L7 DPI conntrack marker");
