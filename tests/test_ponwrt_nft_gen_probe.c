/* SPDX-License-Identifier: GPL-2.0-only */
#define PONWRT_NFT_GEN_TEST
#include "../airoha-qos-scope-probe/src/nft_gen_probe.c"
#include <assert.h>
int main(void)
{
	struct {struct nlmsghdr h; struct nfgenmsg g; struct nlattr a; uint32_t v;} r={0};
	uint32_t gen=0;
	r.h.nlmsg_len=sizeof(r);r.h.nlmsg_type=MSG(NFT_MSG_NEWGEN);r.h.nlmsg_seq=7;r.h.nlmsg_pid=123;
	r.g.nfgen_family=AF_UNSPEC;r.g.version=NFNETLINK_V0;r.g.res_id=htons(0x1234);
	r.a.nla_type=NFTA_GEN_ID;r.a.nla_len=NLA_HDRLEN+sizeof(r.v);
	r.v=htonl(0xfedc1234U);
	assert(decode_gen(&r,sizeof(r),7,123,&gen)&&gen==0xfedc1234U);
	r.v=0;assert(!decode_gen(&r,sizeof(r),7,123,&gen));r.v=htonl(1);
	assert(!decode_gen(&r,sizeof(r)-1,7,123,&gen));
	assert(!decode_gen(&r,sizeof(r),8,123,&gen));
	assert(!decode_gen(&r,sizeof(r),7,124,&gen));
	r.a.nla_type=NFTA_GEN_PROC_PID;assert(!decode_gen(&r,sizeof(r),7,123,&gen));
	r.a.nla_type=NFTA_GEN_ID;r.h.nlmsg_flags=NLM_F_DUMP_INTR;assert(!decode_gen(&r,sizeof(r),7,123,&gen));
	puts("Full-width nftables generation parser PASS");return 0;
}
