/* SPDX-License-Identifier: GPL-2.0-only
 * Exact full-width nftables generation query; no mutations.
 * A zero generation is rejected because NFNL_BATCH_GENID=0 is a wildcard.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netfilter/nf_tables.h>
#include <linux/netlink.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <stdbool.h>

#define MSG(t) ((NFNL_SUBSYS_NFTABLES<<8)|(t))

static bool decode_gen(const void *data,size_t len,uint32_t seq,uint32_t port,uint32_t *generation)
{
	const struct nlmsghdr *h=data;
	const unsigned char *p;
	size_t n;
	bool seen=false;
	uint32_t gen=0;
	if(len<NLMSG_HDRLEN||h->nlmsg_len<NLMSG_LENGTH(sizeof(struct nfgenmsg))||
	   NLMSG_ALIGN(h->nlmsg_len)!=len||h->nlmsg_seq!=seq||
	   (h->nlmsg_pid!=0&&h->nlmsg_pid!=port)||h->nlmsg_type!=MSG(NFT_MSG_NEWGEN)||
	   h->nlmsg_flags&NLM_F_DUMP_INTR)
		return false;
	const struct nfgenmsg *g=NLMSG_DATA(h);
	if(g->version!=NFNETLINK_V0||g->nfgen_family!=AF_UNSPEC)return false;
	p=(const unsigned char *)g+NLMSG_ALIGN(sizeof(*g));
	n=h->nlmsg_len-NLMSG_LENGTH(sizeof(*g));
	while(n){
		const struct nlattr *a=(const void *)p;
		if(n<NLA_HDRLEN||a->nla_len<NLA_HDRLEN||a->nla_len>n||
		   (size_t)NLA_ALIGN(a->nla_len)>n)return false;
		if((a->nla_type&NLA_TYPE_MASK)==NFTA_GEN_ID){
			if(seen||a->nla_len!=NLA_HDRLEN+sizeof(gen))return false;
			memcpy(&gen,p+NLA_HDRLEN,sizeof(gen));gen=ntohl(gen);seen=true;
		}
		size_t aligned=NLA_ALIGN(a->nla_len);n-=aligned;p+=aligned;
	}
	if(!seen||!gen)return false;
	*generation=gen;return true;
}

#ifndef PONWRT_NFT_GEN_TEST
int main(void)
{
	struct { struct nlmsghdr h; struct nfgenmsg g; } req={0};
	struct sockaddr_nl local={.nl_family=AF_NETLINK},kernel={.nl_family=AF_NETLINK},sender={0};
	socklen_t sz=sizeof(local);struct timeval timeout={.tv_sec=2};
	unsigned char buffer[4096] __attribute__((aligned(NLMSG_ALIGNTO)));
	struct iovec iov={.iov_base=buffer,.iov_len=sizeof(buffer)};
	struct msghdr msg={.msg_name=&sender,.msg_namelen=sizeof(sender),.msg_iov=&iov,.msg_iovlen=1};
	uint32_t gen;ssize_t n;int rc=3;
	int fd=socket(AF_NETLINK,SOCK_RAW|SOCK_CLOEXEC,NETLINK_NETFILTER);
	if(fd<0)goto out;
	if(setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout))||
	   bind(fd,(struct sockaddr *)&local,sizeof(local))||
	   getsockname(fd,(struct sockaddr *)&local,&sz)||sz!=sizeof(local))goto close_fd;
	req.h.nlmsg_len=NLMSG_LENGTH(sizeof(req.g));req.h.nlmsg_type=MSG(NFT_MSG_GETGEN);
	req.h.nlmsg_flags=NLM_F_REQUEST;req.h.nlmsg_seq=1;req.h.nlmsg_pid=local.nl_pid;
	req.g.nfgen_family=AF_UNSPEC;req.g.version=NFNETLINK_V0;
	if(sendto(fd,&req,req.h.nlmsg_len,0,(struct sockaddr *)&kernel,sizeof(kernel))!=(ssize_t)req.h.nlmsg_len)goto close_fd;
	n=recvmsg(fd,&msg,0);
	if(n>0&&!(msg.msg_flags&(MSG_TRUNC|MSG_CTRUNC))&&msg.msg_namelen==sizeof(sender)&&
	   sender.nl_family==AF_NETLINK&&sender.nl_pid==0&&
	   decode_gen(buffer,(size_t)n,1,local.nl_pid,&gen)){
		printf("%u\n",gen);rc=0;
	}
close_fd:
	close(fd);
out:
	if(rc)fputs("NFT full generation unavailable or unverified\n",stderr);
	return rc;
}
#endif
