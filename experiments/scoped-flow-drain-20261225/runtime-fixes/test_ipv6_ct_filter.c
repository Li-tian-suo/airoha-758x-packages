#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <arpa/inet.h>
#define NFPROTO_IPV4 2
#define NFPROTO_IPV6 10
#define CTA_IP_SRC 0
#define CTA_IP_DST 1
#define CTA_FILTER_FLAG(x) (1U<<(x))
struct nf_conntrack_tuple { struct {union {uint32_t ip;struct in6_addr in6;} u3;} src,dst;};
static int ipv6_addr_cmp(const struct in6_addr *a,const struct in6_addr *b){return memcmp(a,b,sizeof(*a));}
static int ctnetlink_filter_match_tuple(struct nf_conntrack_tuple *filter_tuple,
					struct nf_conntrack_tuple *ct_tuple,
					u_int32_t flags, int family)
{
	switch (family) {
	case NFPROTO_IPV4:
		if ((flags & CTA_FILTER_FLAG(CTA_IP_SRC)) &&
		    filter_tuple->src.u3.ip != ct_tuple->src.u3.ip)
			return  0;

		if ((flags & CTA_FILTER_FLAG(CTA_IP_DST)) &&
		    filter_tuple->dst.u3.ip != ct_tuple->dst.u3.ip)
			return  0;
		break;
	case NFPROTO_IPV6:
		if ((flags & CTA_FILTER_FLAG(CTA_IP_SRC)) &&
		    ipv6_addr_cmp(&filter_tuple->src.u3.in6,
				   &ct_tuple->src.u3.in6))
			return 0;

		if ((flags & CTA_FILTER_FLAG(CTA_IP_DST)) &&
		    ipv6_addr_cmp(&filter_tuple->dst.u3.in6,
				   &ct_tuple->dst.u3.in6))
			return 0;
		break;
	}

	
return 1;
}

int main(void){
 struct nf_conntrack_tuple f={0},c={0};
 inet_pton(AF_INET6,"2001:db8::1",&f.src.u3.in6);inet_pton(AF_INET6,"2001:db8::2",&f.dst.u3.in6);
 c=f;assert(ctnetlink_filter_match_tuple(&f,&c,1,NFPROTO_IPV6));assert(ctnetlink_filter_match_tuple(&f,&c,2,NFPROTO_IPV6));assert(ctnetlink_filter_match_tuple(&f,&c,3,NFPROTO_IPV6));
 inet_pton(AF_INET6,"2001:db8::3",&c.src.u3.in6);assert(!ctnetlink_filter_match_tuple(&f,&c,1,NFPROTO_IPV6));assert(ctnetlink_filter_match_tuple(&f,&c,2,NFPROTO_IPV6));assert(!ctnetlink_filter_match_tuple(&f,&c,3,NFPROTO_IPV6));
 c=f;inet_pton(AF_INET6,"2001:db8::4",&c.dst.u3.in6);assert(!ctnetlink_filter_match_tuple(&f,&c,2,NFPROTO_IPV6));assert(ctnetlink_filter_match_tuple(&f,&c,1,NFPROTO_IPV6));
 puts("Actual IPv6 comparator equality/inequality source and destination PASS");
}
