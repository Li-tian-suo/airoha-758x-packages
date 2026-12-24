/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef PONWRT_NFT_GENID_H
#define PONWRT_NFT_GENID_H
#include <stdbool.h>
#include <stdint.h>
/* Linux v6.18 UAPI enum NFNL_BATCH_UNSPEC=0, NFNL_BATCH_GENID=1.
 * nftables 1.1.7 bundles an older private nfnetlink.h without the enum. */
#define PONWRT_NFNL_BATCH_GENID 1U
/* Zero is deliberately rejected because the kernel treats it as wildcard. */
static inline bool ponwrt_genid_parse(const char *s,uint32_t *value)
{
	uint32_t v=0;unsigned i=0;
	if(!s||!*s||!value)return false;
	for(;*s;s++,i++){
		uint32_t d;
		if(i>=10||*s<'0'||*s>'9')return false;
		d=(uint32_t)(*s-'0');
		if(v>(UINT32_MAX-d)/10)return false;
		v=v*10+d;
	}
	if(!v)return false;
	*value=v;return true;
}
#endif
