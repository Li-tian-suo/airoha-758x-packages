/* SPDX-License-Identifier: GPL-2.0-only
 * Read-only conntrack offload probe for ONE explicit routed host address.
 * Linux v6.18 ctnetlink filter uses host-endian CTA_FILTER_F_CTA_IP_SRC=1,
 * nested CTA_TUPLE_{ORIG,REPLY}/CTA_TUPLE_IP/CTA_IP_V{4,6}_SRC.
 * No deletion, status changes, global dump fallback, or destination logging.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <linux/netfilter/nf_conntrack_common.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netfilter/nfnetlink_conntrack.h>
#include <linux/netlink.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define SRC_FILTER_FLAG UINT32_C(1)
#define CT_MSG(t) ((NFNL_SUBSYS_CTNETLINK << 8) | (t))
#define MAX_DUMP_BYTES (64U*1024U*1024U)
struct scope { int family; unsigned char address[16]; size_t len; };
struct counts { uint64_t entries, sw, hw; };
struct request { struct nlmsghdr n; struct nfgenmsg g; unsigned char attrs[256]; };

static int scope_parse(struct scope *s, const char *arg)
{
	memset(s, 0, sizeof(*s));
	if (inet_pton(AF_INET, arg, s->address)==1) {
		if (!s->address[0] || s->address[0]==127 || s->address[0]>=224 ||
		    (s->address[0]==169 && s->address[1]==254)) return -1;
		s->family=AF_INET; s->len=4; return 0;
	}
	if (inet_pton(AF_INET6, arg, s->address)==1 &&
	    ((s->address[0]&0xe0)==0x20 || (s->address[0]&0xfe)==0xfc)) {
		s->family=AF_INET6; s->len=16; return 0;
	}
	return -1;
}

static struct nlattr *add_attr(struct request *r, uint16_t type,
			     const void *v, size_t len)
{
	size_t off=NLMSG_ALIGN(r->n.nlmsg_len), size=NLA_ALIGN(NLA_HDRLEN+len);
	struct nlattr *a;
	if (off+size>sizeof(*r)) return NULL;
	a=(void *)((unsigned char *)r+off);
	memset(a,0,size); a->nla_type=type; a->nla_len=NLA_HDRLEN+len;
	if (len) memcpy((unsigned char *)a+NLA_HDRLEN,v,len);
	r->n.nlmsg_len=off+size; return a;
}

static void finish_nest(struct request *r, struct nlattr *a)
{
	a->nla_len=(unsigned char *)r+r->n.nlmsg_len-(unsigned char *)a;
}

static int build_request(struct request *r, const struct scope *s,
			 int reply, uint32_t seq)
{
	struct nlattr *a,*b;
	uint32_t flag=SRC_FILTER_FLAG;
	memset(r,0,sizeof(*r));
	r->n.nlmsg_len=NLMSG_LENGTH(sizeof(r->g));
	r->n.nlmsg_type=CT_MSG(IPCTNL_MSG_CT_GET);
	r->n.nlmsg_flags=NLM_F_REQUEST|NLM_F_DUMP;
	r->n.nlmsg_seq=seq;
	r->g.nfgen_family=s->family; r->g.version=NFNETLINK_V0;
	a=add_attr(r,CTA_FILTER|NLA_F_NESTED,NULL,0);
	if (!a || !add_attr(r,reply?CTA_FILTER_REPLY_FLAGS:CTA_FILTER_ORIG_FLAGS,&flag,sizeof(flag))) return -1;
	finish_nest(r,a);
	a=add_attr(r,(reply?CTA_TUPLE_REPLY:CTA_TUPLE_ORIG)|NLA_F_NESTED,NULL,0);
	b=add_attr(r,CTA_TUPLE_IP|NLA_F_NESTED,NULL,0);
	if (!a || !b || !add_attr(r,s->family==AF_INET?CTA_IP_V4_SRC:CTA_IP_V6_SRC,s->address,s->len)) return -1;
	finish_nest(r,b); finish_nest(r,a);
	return 0;
}

/* Exact, duplicate-free requested attr; validate all TLV lengths before
 * passing a pointer, including any unknown attr to be skipped. */
static int find_attr(const void *buf, size_t len, uint16_t type,
		     const void **value, size_t *size)
{
	const unsigned char *p=buf;
	int seen=0;
	while (len) {
		const struct nlattr *a;
		size_t n,aligned;
		if (len<NLA_HDRLEN) return -1;
		a=(const void *)p; n=a->nla_len;
		if (n<NLA_HDRLEN || n>len) return -1;
		aligned=NLA_ALIGN(n);
		if (aligned>len) return -1;
		if ((a->nla_type&NLA_TYPE_MASK)==type) {
			if (seen++) return -1;
			*value=p+NLA_HDRLEN; *size=n-NLA_HDRLEN;
		}
		p+=aligned; len-=aligned;
	}
	return seen==1?0:-1;
}

static int count_entry(const struct nlmsghdr *h,const struct scope *s,
		       int reply,struct counts *c)
{
	const struct nfgenmsg *g;
	const void *attrs,*tuple,*ip,*src,*status;
	size_t len,tuple_len,ip_len,src_len,st_len;
	uint32_t bits;
	if (h->nlmsg_type!=CT_MSG(IPCTNL_MSG_CT_NEW) ||
	    !(h->nlmsg_flags&NLM_F_DUMP_FILTERED) ||
	    h->nlmsg_len<NLMSG_LENGTH(sizeof(*g))) return -1;
	g=NLMSG_DATA(h);
	if (g->nfgen_family!=s->family || g->version!=NFNETLINK_V0) return -1;
	attrs=(const unsigned char *)g+NLMSG_ALIGN(sizeof(*g));
	len=h->nlmsg_len-NLMSG_LENGTH(sizeof(*g));
	if (find_attr(attrs,len,reply?CTA_TUPLE_REPLY:CTA_TUPLE_ORIG,&tuple,&tuple_len) ||
	    find_attr(tuple,tuple_len,CTA_TUPLE_IP,&ip,&ip_len) ||
	    find_attr(ip,ip_len,s->family==AF_INET?CTA_IP_V4_SRC:CTA_IP_V6_SRC,&src,&src_len) ||
	    src_len!=s->len || memcmp(src,s->address,s->len) ||
	    find_attr(attrs,len,CTA_STATUS,&status,&st_len) || st_len!=sizeof(bits)) return -1;
	memcpy(&bits,status,sizeof(bits)); bits=ntohl(bits);
	c->entries++;
	if (bits&IPS_OFFLOAD) c->sw++;
	if (bits&IPS_HW_OFFLOAD) c->hw++;
	return 0;
}

static int consume_datagram(unsigned char *buf,size_t n,const struct scope *s,int reply,
			    uint32_t seq,uint32_t port,struct counts *c,int *done)
{
	while (n) {
		struct nlmsghdr *h;
		size_t aligned;
		int status;
		if (n<NLMSG_HDRLEN || *done) return -1;
		h=(void *)buf;
		if (h->nlmsg_len<NLMSG_HDRLEN || h->nlmsg_len>n ||
		    h->nlmsg_seq!=seq || (h->nlmsg_pid!=port && h->nlmsg_pid!=0) ||
		    (h->nlmsg_flags&NLM_F_DUMP_INTR)) return -1;
		aligned=NLMSG_ALIGN(h->nlmsg_len);
		if (aligned>n) return -1;
		if (h->nlmsg_type==NLMSG_DONE) {
			/* Linux dump completion includes a signed errno. */
			if (h->nlmsg_len<NLMSG_LENGTH(sizeof(status))) return -1;
			memcpy(&status,NLMSG_DATA(h),sizeof(status));
			if (status) return -1;
			*done=1;
		} else if (count_entry(h,s,reply,c)) return -1;
		buf+=aligned; n-=aligned;
	}
	return 0;
}

static int query(const struct scope *s,int reply,struct counts *c)
{
	struct request r;
	struct sockaddr_nl local={.nl_family=AF_NETLINK}, peer={.nl_family=AF_NETLINK};
	struct timeval timeout={.tv_sec=2};
	struct timespec start,now;
	socklen_t llen=sizeof(local);
	unsigned char buf[65536] __attribute__((aligned(NLMSG_ALIGNTO)));
	uint32_t seq=1;
	size_t total=0;
	int fd,done=0,rc=-1;
	fd=socket(AF_NETLINK,SOCK_RAW|SOCK_CLOEXEC,NETLINK_NETFILTER);
	if (fd<0) return -1;
	if (setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout)) ||
	    bind(fd,(struct sockaddr *)&local,sizeof(local)) ||
	    getsockname(fd,(struct sockaddr *)&local,&llen) ||
	    llen!=sizeof(local) || build_request(&r,s,reply,seq) ||
	    clock_gettime(CLOCK_MONOTONIC,&start)) goto out;
	r.n.nlmsg_pid=local.nl_pid;
	if (sendto(fd,&r,r.n.nlmsg_len,0,(struct sockaddr *)&peer,sizeof(peer))!=(ssize_t)r.n.nlmsg_len) goto out;
	while (!done) {
		struct sockaddr_nl sender={0};
		struct iovec iov={.iov_base=buf,.iov_len=sizeof(buf)};
		struct msghdr msg={.msg_name=&sender,.msg_namelen=sizeof(sender),.msg_iov=&iov,.msg_iovlen=1};
		ssize_t n=recvmsg(fd,&msg,0);
		if (n<=0 || msg.msg_flags&(MSG_TRUNC|MSG_CTRUNC) || msg.msg_namelen!=sizeof(sender) ||
		    sender.nl_family!=AF_NETLINK || sender.nl_pid!=0 ||
		    (size_t)n>MAX_DUMP_BYTES-total || clock_gettime(CLOCK_MONOTONIC,&now) ||
		    now.tv_sec-start.tv_sec>=5) goto out;
		total+=(size_t)n;
		if (consume_datagram(buf,(size_t)n,s,reply,seq,local.nl_pid,c,&done)) goto out;
	}
	rc=0;
out:
	close(fd);
	return rc;
}

#ifndef PONWRT_CT_PROBE_TEST
int main(int argc,char **argv)
{
	struct scope s;
	struct counts o={0},r={0};
	if (argc!=2 || scope_parse(&s,argv[1])) {
		fputs("Require one explicit unicast IPv4 or routed IPv6 address\n",stderr);return 2;
	}
	if (query(&s,0,&o) || query(&s,1,&r)) {
		fputs("Scoped conntrack dump incomplete or unverified\n",stderr);return 3;
	}
	printf("{\"complete\":true,\"original\":{\"entries\":%llu,\"software\":%llu,\"hardware\":%llu},"
	       "\"reply\":{\"entries\":%llu,\"software\":%llu,\"hardware\":%llu},\"snapshot_only\":true}\n",
	       (unsigned long long)o.entries,(unsigned long long)o.sw,(unsigned long long)o.hw,
	       (unsigned long long)r.entries,(unsigned long long)r.sw,(unsigned long long)r.hw);
	return (o.sw||o.hw||r.sw||r.hw)?1:0;
}
#endif
