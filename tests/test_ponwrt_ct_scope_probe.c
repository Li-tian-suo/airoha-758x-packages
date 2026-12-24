/* SPDX-License-Identifier: GPL-2.0-only */
#define PONWRT_CT_PROBE_TEST
#include "../airoha-qos-scope-probe/src/ct_scope_probe.c"
#include <assert.h>

static void request_check(struct scope *s,int reply)
{
	struct request r;
	const void *a,*nested,*ip,*flag;
	size_t n,k,j,fl;
	uint32_t f;
	assert(!build_request(&r,s,reply,24));
	assert(r.n.nlmsg_type==CT_MSG(IPCTNL_MSG_CT_GET));
	assert(r.n.nlmsg_flags==(NLM_F_REQUEST|NLM_F_DUMP));
	assert(r.g.nfgen_family==s->family && r.n.nlmsg_seq==24);
	assert(!find_attr(r.attrs,r.n.nlmsg_len-NLMSG_LENGTH(sizeof(r.g)),CTA_FILTER,&a,&n));
	assert(!find_attr(a,n,reply?CTA_FILTER_REPLY_FLAGS:CTA_FILTER_ORIG_FLAGS,&flag,&fl));
	assert(fl==sizeof(f));memcpy(&f,flag,fl);assert(f==1);
	assert(!find_attr(r.attrs,r.n.nlmsg_len-NLMSG_LENGTH(sizeof(r.g)),reply?CTA_TUPLE_REPLY:CTA_TUPLE_ORIG,&nested,&k));
	assert(!find_attr(nested,k,CTA_TUPLE_IP,&ip,&j));
	assert(!find_attr(ip,j,s->family==AF_INET?CTA_IP_V4_SRC:CTA_IP_V6_SRC,&a,&n));
	assert(n==s->len&&!memcmp(a,s->address,n));
	assert(find_attr(r.attrs,r.n.nlmsg_len-NLMSG_LENGTH(sizeof(r.g)),reply?CTA_TUPLE_ORIG:CTA_TUPLE_REPLY,&nested,&k));
}

static void result_check(struct scope *s,int reply)
{
	struct request r;struct counts c={0};
	uint32_t status=htonl(IPS_OFFLOAD|IPS_HW_OFFLOAD);
	int done=0;
	assert(!build_request(&r,s,reply,24));
	r.n.nlmsg_type=CT_MSG(IPCTNL_MSG_CT_NEW);r.n.nlmsg_flags=NLM_F_MULTI|NLM_F_DUMP_FILTERED;
	assert(add_attr(&r,CTA_STATUS,&status,sizeof(status)));
	assert(!consume_datagram((void *)&r,r.n.nlmsg_len,s,reply,24,0,&c,&done));
	assert(c.entries==1&&c.sw==1&&c.hw==1&&!done);
	r.n.nlmsg_flags|=NLM_F_DUMP_INTR;
	assert(consume_datagram((void *)&r,r.n.nlmsg_len,s,reply,24,0,&c,&done));
	r.n.nlmsg_flags=NLM_F_MULTI;assert(count_entry(&r.n,s,reply,&c));
	r.n.nlmsg_flags=NLM_F_MULTI|NLM_F_DUMP_FILTERED;
	assert(consume_datagram((void *)&r,r.n.nlmsg_len,s,reply,25,0,&c,&done));
	assert(consume_datagram((void *)&r,r.n.nlmsg_len-1,s,reply,24,0,&c,&done));
	assert(count_entry(&r.n,s,!reply,&c));
	s->address[s->len-1]^=1;assert(count_entry(&r.n,s,reply,&c));s->address[s->len-1]^=1;
	assert(add_attr(&r,CTA_STATUS,&status,sizeof(status)));assert(count_entry(&r.n,s,reply,&c));
	assert(!build_request(&r,s,reply,24));r.n.nlmsg_type=CT_MSG(IPCTNL_MSG_CT_NEW);
	r.n.nlmsg_flags=NLM_F_MULTI|NLM_F_DUMP_FILTERED;assert(count_entry(&r.n,s,reply,&c));
	status=htonl(IPS_ASSURED);assert(add_attr(&r,CTA_STATUS,&status,sizeof(status)));
	assert(!count_entry(&r.n,s,reply,&c));assert(c.entries==2&&c.sw==1&&c.hw==1);
	struct {struct nlmsghdr h; int status;} fin={.h={.nlmsg_len=NLMSG_LENGTH(sizeof(int)),.nlmsg_type=NLMSG_DONE,.nlmsg_seq=24},.status=0};
	assert(!consume_datagram((void *)&fin,sizeof(fin),s,reply,24,0,&c,&done)&&done);
	done=0;fin.status=-EINTR;assert(consume_datagram((void *)&fin,sizeof(fin),s,reply,24,0,&c,&done));
	assert(!done);
}

int main(void)
{
	struct scope s;
	/* Keep query reachable to the compiler, but don't access actual host conntrack. */
	(void)query;
	assert(scope_parse(&s,"0.0.0.0"));assert(scope_parse(&s,"127.0.0.1"));
	assert(scope_parse(&s,"fe80::1"));assert(scope_parse(&s,"2001:db8::/64"));
	assert(scope_parse(&s,"192.0.2.1/24"));assert(scope_parse(&s,"ff00::1"));
	assert(!scope_parse(&s,"192.0.2.2"));
	request_check(&s,0);request_check(&s,1);result_check(&s,0);result_check(&s,1);
	assert(!scope_parse(&s,"2001:db8::2"));
	request_check(&s,0);request_check(&s,1);result_check(&s,0);result_check(&s,1);
	puts("Exact IPv4/IPv6 orig/reply filter and fail-closed netlink parser PASS");
	return 0;
}
