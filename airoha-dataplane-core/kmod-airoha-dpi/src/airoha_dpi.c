// SPDX-License-Identifier: GPL-2.0-only
/*
 * Airoha clean-room first-packet L7 DPI classifier:
 *   - structural TLS ClientHello SNI parser (extension 0x0000)
 *   - structural HTTP Host: header parser
 *   - QUIC v1 / v2 Long Header Initial detector
 *   - bounded BitTorrent / DHT / STUN / WebRTC & flow-shape heuristics
 *   - 256-entry bounded lock-safe audit ring at /proc/net/airoha_dpi_audit
 *
 * Writes the matched class id into the top byte of ct->mark (0xff000000),
 * strictly preserving MultiWAN's ct->mark[23:16] bits, and maintains the
 * backward-compatible /proc/net/airoha_dpi rule/stat interface.
 * Zero vendor hooks or private skb fields are used.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/skbuff.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/tcp.h>
#include <linux/udp.h>
#include <linux/in.h>
#include <linux/in6.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/ctype.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/atomic.h>
#include <net/net_namespace.h>
#include <net/netfilter/nf_conntrack.h>
#include <net/netfilter/nf_conntrack_acct.h>

#define AIROHA_DPI_MARK_SHIFT	24
#define AIROHA_DPI_MARK_MASK	0xFF000000U
#define AIROHA_DPI_MAX_RULES	32U
#define AIROHA_DPI_MAX_NAME	32U
#define AIROHA_DPI_AUDIT_SIZE	256U
#define AIROHA_DPI_AUDIT_MATCH	64U

#define QUIC_VERSION_1		0x00000001U
#define QUIC_VERSION_2		0x6b3343cfU
#define STUN_MAGIC_COOKIE	0x2112a442U

struct airoha_dpi_rule {
	bool used;
	u8 app_id;
	char pattern[AIROHA_DPI_MAX_NAME];
	u64 packets;
	u64 bytes;
};

struct airoha_dpi_audit_entry {
	u64 ts_ms;
	u8 pf;
	u8 proto;
	u8 app_id;
	u16 dport;
	union {
		__be32 v4;
		struct in6_addr v6;
	} src;
	union {
		__be32 v4;
		struct in6_addr v6;
	} dst;
	char match[AIROHA_DPI_AUDIT_MATCH];
};

static DEFINE_SPINLOCK(dpi_lock);
static DEFINE_SPINLOCK(dpi_audit_lock);
static struct airoha_dpi_rule dpi_rules[AIROHA_DPI_MAX_RULES];
static struct airoha_dpi_audit_entry dpi_audit[AIROHA_DPI_AUDIT_SIZE];
static u32 dpi_audit_head;
static u32 dpi_audit_count;
static struct proc_dir_entry *dpi_proc_entry;
static struct proc_dir_entry *dpi_audit_entry;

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
	size_t pos, rec_len, rec_end, hs_len, hs_end, ext_end;
	u8 sid_len, comp_len;
	u16 cs_len, ext_total;

	/*
	 * TLS Record Header (5B): ContentType=0x16 (Handshake),
	 *   legacy_record_version = 0x03 0x00..0x04, length (2B BE)
	 * Handshake Header (4B): msg_type=0x01 (ClientHello), length (3B BE)
	 * ClientHello body starts at offset 9: version(2) + random(32) = 34B
	 */
	if (len < 44 || p[0] != 0x16 || p[1] != 0x03 || p[2] > 0x04 ||
	    p[5] != 0x01)
		return false;

	rec_len = ((size_t)p[3] << 8) | p[4];
	if (rec_len < 39)
		return false;
	rec_end = min_t(size_t, len, 5 + rec_len);
	hs_len = ((size_t)p[6] << 16) | ((size_t)p[7] << 8) | p[8];
	if (hs_len < 35)
		return false;
	hs_end = min_t(size_t, rec_end, 9 + hs_len);

	pos = 43;
	if (pos >= hs_end)
		return false;
	sid_len = p[pos++];
	if (sid_len > 32 || pos + sid_len + 2 > hs_end)
		return false;
	pos += sid_len;

	cs_len = ((u16)p[pos] << 8) | p[pos + 1];
	pos += 2;
	if (cs_len < 2 || (cs_len & 1U) || pos + cs_len >= hs_end)
		return false;
	pos += cs_len;

	comp_len = p[pos++];
	if (comp_len == 0 || pos + comp_len + 2 > hs_end)
		return false;
	pos += comp_len;

	ext_total = ((u16)p[pos] << 8) | p[pos + 1];
	pos += 2;
	ext_end = min_t(size_t, hs_end, pos + ext_total);

	while (pos + 4 <= ext_end) {
		u16 etype = ((u16)p[pos] << 8) | p[pos + 1];
		u16 elen = ((u16)p[pos + 2] << 8) | p[pos + 3];

		pos += 4;
		if (pos + elen > ext_end)
			break;
		if (etype == 0x0000 && elen >= 5) {
			u16 list_len = ((u16)p[pos] << 8) | p[pos + 1];
			size_t spos = pos + 2;
			size_t send = min_t(size_t, pos + elen, spos + list_len);

			while (spos + 3 <= send) {
				u8 name_type = p[spos];
				u16 name_len = ((u16)p[spos + 1] << 8) |
					       p[spos + 2];

				spos += 3;
				if (spos + name_len > send)
					break;
				if (name_type == 0x00 && name_len > 0 &&
				    name_len <= 253) {
					*sni_out = p + spos;
					*sni_len_out = name_len;
					return true;
				}
				spos += name_len;
			}
		}
		pos += elen;
	}
	return false;
}

static bool extract_http_host(const u8 *p, size_t len, const u8 **host_out,
			      size_t *host_len_out)
{
	static const char *const methods[] = {
		"GET ", "POST ", "HEAD ", "PUT ", "DELETE ", "OPTIONS ",
		"PATCH ", "CONNECT ",
	};
	bool is_http = false;
	size_t i, pos = 0;

	if (len < 16)
		return false;
	for (i = 0; i < ARRAY_SIZE(methods); i++) {
		size_t ml = strlen(methods[i]);

		if (len > ml && !memcmp(p, methods[i], ml)) {
			is_http = true;
			break;
		}
	}
	if (!is_http)
		return false;

	/* Advance past the request line. */
	while (pos < len && p[pos] != '\n')
		pos++;
	if (pos >= len)
		return false;
	pos++;

	while (pos < len) {
		size_t line_start = pos;
		size_t line_end = pos;

		while (line_end < len && p[line_end] != '\n')
			line_end++;
		if (line_end == line_start ||
		    (line_end == line_start + 1 && p[line_start] == '\r'))
			break; /* End of HTTP headers */

		if (line_end - line_start >= 5 &&
		    tolower(p[line_start]) == 'h' &&
		    tolower(p[line_start + 1]) == 'o' &&
		    tolower(p[line_start + 2]) == 's' &&
		    tolower(p[line_start + 3]) == 't' &&
		    p[line_start + 4] == ':') {
			size_t vstart = line_start + 5;
			size_t vend = line_end;
			size_t colon;

			while (vstart < vend &&
			       (p[vstart] == ' ' || p[vstart] == '\t'))
				vstart++;
			while (vend > vstart &&
			       (p[vend - 1] == '\r' || p[vend - 1] == ' ' ||
				p[vend - 1] == '\t'))
				vend--;
			/* Strip optional :port suffix for IPv4/hostname values. */
			if (vstart < vend && p[vstart] != '[') {
				for (colon = vstart; colon < vend; colon++) {
					if (p[colon] == ':') {
						vend = colon;
						break;
					}
				}
			}
			if (vend > vstart) {
				*host_out = p + vstart;
				*host_len_out = vend - vstart;
				return true;
			}
			return false;
		}
		pos = (line_end < len) ? line_end + 1 : len;
	}
	return false;
}

static const char *detect_quic_initial(const u8 *p, size_t len)
{
	u32 version;
	u8 ptype, dcid_len, scid_len;

	/* Long Header (bit 7 = 1) + Fixed Bit (bit 6 = 1), min 7 bytes. */
	if (len < 7 || (p[0] & 0xc0U) != 0xc0U)
		return NULL;
	version = ((u32)p[1] << 24) | ((u32)p[2] << 16) |
		  ((u32)p[3] << 8) | p[4];
	ptype = (p[0] >> 4) & 0x03U;
	dcid_len = p[5];
	if (dcid_len > 20 || (size_t)6 + dcid_len >= len)
		return NULL;
	scid_len = p[6 + dcid_len];
	if (scid_len > 20 || (size_t)7 + dcid_len + scid_len > len)
		return NULL;

	if (version == QUIC_VERSION_1 && ptype == 0x00U)
		return "quic-v1";
	if (version == QUIC_VERSION_2 && ptype == 0x01U)
		return "quic-v2";
	return NULL;
}

static const char *detect_heuristic(const u8 *p, size_t len, bool is_udp,
				    struct nf_conn *ct)
{
	if (!is_udp && len >= 20 && p[0] == 19 &&
	    !memcmp(p + 1, "BitTorrent protocol", 19))
		return "bittorrent";

	if (is_udp) {
		if (len >= 20 && (p[0] & 0xc0U) == 0x00U) {
			u32 cookie = ((u32)p[4] << 24) | ((u32)p[5] << 16) |
				     ((u32)p[6] << 8) | p[7];
			u16 msg_len = ((u16)p[2] << 8) | p[3];

			if (cookie == STUN_MAGIC_COOKIE &&
			    (size_t)20 + msg_len <= len)
				return "stun";
		}
		if (len >= 12 && p[0] == 'd' &&
		    (ci_substr(p, min_t(size_t, len, 64), "1:q") ||
		     ci_substr(p, min_t(size_t, len, 64), "1:t")))
			return "dht";
	}

	if (ct) {
		struct nf_conn_acct *acct = nf_conn_acct_find(ct);

		if (acct) {
			s64 pkts = atomic64_read(&acct->counter[IP_CT_DIR_ORIGINAL].packets) +
				   atomic64_read(&acct->counter[IP_CT_DIR_REPLY].packets);
			s64 bytes = atomic64_read(&acct->counter[IP_CT_DIR_ORIGINAL].bytes) +
				    atomic64_read(&acct->counter[IP_CT_DIR_REPLY].bytes);

			if (pkts >= 64 && bytes >= pkts * 1000LL)
				return "elephant";
			if (is_udp && pkts >= 8 && pkts < 64 &&
			    bytes <= pkts * 320LL)
				return "game";
		}
	}
	return NULL;
}

static void dpi_audit_record(u8 pf, u8 proto, u16 dport, u8 app_id,
			     const void *src, const void *dst,
			     const u8 *match, size_t match_len)
{
	struct airoha_dpi_audit_entry *e;
	unsigned long flags;
	size_t clen;

	spin_lock_irqsave(&dpi_audit_lock, flags);
	e = &dpi_audit[dpi_audit_head];
	e->ts_ms = ktime_to_ms(ktime_get_boottime());
	e->pf = pf;
	e->proto = proto;
	e->dport = dport;
	e->app_id = app_id;
	if (pf == NFPROTO_IPV4) {
		memcpy(&e->src.v4, src, sizeof(e->src.v4));
		memcpy(&e->dst.v4, dst, sizeof(e->dst.v4));
	} else {
		memcpy(&e->src.v6, src, sizeof(e->src.v6));
		memcpy(&e->dst.v6, dst, sizeof(e->dst.v6));
	}
	clen = min_t(size_t, match_len, AIROHA_DPI_AUDIT_MATCH - 1);
	if (match && clen)
		memcpy(e->match, match, clen);
	e->match[clen] = '\0';

	dpi_audit_head = (dpi_audit_head + 1U) % AIROHA_DPI_AUDIT_SIZE;
	if (dpi_audit_count < AIROHA_DPI_AUDIT_SIZE)
		dpi_audit_count++;
	spin_unlock_irqrestore(&dpi_audit_lock, flags);
}

static u8 dpi_match_payload(const u8 *payload, size_t plen, bool is_udp,
			    u16 dport, u32 pkt_len, struct nf_conn *ct,
			    const u8 **tok_out, size_t *tok_len_out)
{
	const u8 *sni = NULL, *host = NULL;
	size_t sni_len = 0, host_len = 0;
	const char *quic_tok = NULL, *heur_tok = NULL;
	unsigned int i;
	bool have_sni = false, have_host = false;
	u8 matched = 0;

	if (!is_udp && plen > 0) {
		have_sni = extract_tls_sni(payload, plen, &sni, &sni_len);
		if (!have_sni)
			have_host = extract_http_host(payload, plen, &host,
						      &host_len);
	} else if (is_udp && plen > 0) {
		quic_tok = detect_quic_initial(payload, plen);
	}
	heur_tok = detect_heuristic(payload, plen, is_udp, ct);

	*tok_out = NULL;
	*tok_len_out = 0;

	spin_lock(&dpi_lock);
	for (i = 0; i < AIROHA_DPI_MAX_RULES; i++) {
		if (!dpi_rules[i].used)
			continue;
		if (have_sni && ci_substr(sni, sni_len, dpi_rules[i].pattern)) {
			matched = dpi_rules[i].app_id;
			*tok_out = sni;
			*tok_len_out = sni_len;
		} else if (have_host &&
			   ci_substr(host, host_len, dpi_rules[i].pattern)) {
			matched = dpi_rules[i].app_id;
			*tok_out = host;
			*tok_len_out = host_len;
		} else if (quic_tok &&
			   (!strcasecmp(dpi_rules[i].pattern, "quic") ||
			    !strcasecmp(dpi_rules[i].pattern, quic_tok))) {
			matched = dpi_rules[i].app_id;
			*tok_out = (const u8 *)quic_tok;
			*tok_len_out = strlen(quic_tok);
		} else if (heur_tok &&
			   (!strcasecmp(dpi_rules[i].pattern, heur_tok) ||
			    (!strcmp(heur_tok, "stun") &&
			     !strcasecmp(dpi_rules[i].pattern, "webrtc")))) {
			matched = dpi_rules[i].app_id;
			*tok_out = (const u8 *)heur_tok;
			*tok_len_out = strlen(heur_tok);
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
	u8 proto = 0;
	bool is_udp = false;
	int data_off = 0, l4_off = 0;
	u8 app_id = 0;
	u8 buf[512];
	const u8 *tok = NULL;
	size_t tok_len = 0, copy_len;
	const void *src_ip = NULL, *dst_ip = NULL;
	u8 existing = 0;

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
		proto = iph->protocol;
		src_ip = &iph->saddr;
		dst_ip = &iph->daddr;
		l4_off = skb_network_offset(skb) + iph->ihl * 4;
		if (proto == IPPROTO_TCP) {
			struct tcphdr th;

			if (skb_copy_bits(skb, l4_off, &th, sizeof(th)) < 0)
				return NF_ACCEPT;
			dport = ntohs(th.dest);
			data_off = l4_off + th.doff * 4;
		} else if (proto == IPPROTO_UDP) {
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
		proto = ip6h->nexthdr;
		src_ip = &ip6h->saddr;
		dst_ip = &ip6h->daddr;
		l4_off = skb_network_offset(skb) + sizeof(*ip6h);
		if (proto == IPPROTO_TCP) {
			struct tcphdr th;

			if (skb_copy_bits(skb, l4_off, &th, sizeof(th)) < 0)
				return NF_ACCEPT;
			dport = ntohs(th.dest);
			data_off = l4_off + th.doff * 4;
		} else if (proto == IPPROTO_UDP) {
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

	app_id = dpi_match_payload(buf, copy_len, is_udp, dport, skb->len, ct,
				   &tok, &tok_len);
	if (app_id) {
#ifdef CONFIG_NF_CONNTRACK_MARK
		/* Only touch top byte 0xff000000; preserve MultiWAN [23:16]. */
		u32 m = (READ_ONCE(ct->mark) & ~AIROHA_DPI_MARK_MASK) |
			((u32)app_id << AIROHA_DPI_MARK_SHIFT);
		WRITE_ONCE(ct->mark, m);
#endif
		dpi_audit_record(state->pf, proto, dport, app_id,
				 src_ip, dst_ip, tok, tok_len);
	}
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

static int dpi_audit_show(struct seq_file *m, void *v)
{
	unsigned long flags;
	u32 i, start, count;

	spin_lock_irqsave(&dpi_audit_lock, flags);
	count = dpi_audit_count;
	start = (dpi_audit_head + AIROHA_DPI_AUDIT_SIZE - count) %
		AIROHA_DPI_AUDIT_SIZE;
	for (i = 0; i < count; i++) {
		const struct airoha_dpi_audit_entry *e =
			&dpi_audit[(start + i) % AIROHA_DPI_AUDIT_SIZE];
		const char *pname = (e->proto == IPPROTO_TCP) ? "tcp" :
				    (e->proto == IPPROTO_UDP) ? "udp" : "other";
		u64 sec = div_u64(e->ts_ms, 1000U);
		u32 ms = (u32)(e->ts_ms - sec * 1000U);

		if (e->pf == NFPROTO_IPV4) {
			seq_printf(m,
				   "ts=%llu.%03u src=%pI4 dst=%pI4 proto=%s dport=%u app=%u host=%s\n",
				   sec, ms, &e->src.v4, &e->dst.v4,
				   pname, e->dport, e->app_id, e->match);
		} else {
			seq_printf(m,
				   "ts=%llu.%03u src=%pI6c dst=%pI6c proto=%s dport=%u app=%u host=%s\n",
				   sec, ms, &e->src.v6, &e->dst.v6,
				   pname, e->dport, e->app_id, e->match);
		}
	}
	spin_unlock_irqrestore(&dpi_audit_lock, flags);
	return 0;
}

static int dpi_audit_open(struct inode *inode, struct file *file)
{
	return single_open(file, dpi_audit_show, NULL);
}

static const struct proc_ops dpi_audit_ops = {
	.proc_open = dpi_audit_open,
	.proc_read = seq_read,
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
	dpi_audit_entry = proc_create("airoha_dpi_audit", 0444,
				      init_net.proc_net, &dpi_audit_ops);
	return 0;
}

static void __exit airoha_dpi_exit(void)
{
	if (dpi_audit_entry)
		proc_remove(dpi_audit_entry);
	if (dpi_proc_entry)
		proc_remove(dpi_proc_entry);
	nf_unregister_net_hooks(&init_net, dpi_nf_ops, ARRAY_SIZE(dpi_nf_ops));
}

module_init(airoha_dpi_init);
module_exit(airoha_dpi_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Airoha Open SoC Clean-Room Project");
MODULE_DESCRIPTION("Airoha clean-room first-packet L7 DPI conntrack marker");
