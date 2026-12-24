/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdio.h>
#include <linux/netfilter/nfnetlink.h>
#include "../scripts/ponwrt-nft-genid.h"
int main(void)
{
	uint32_t v;
	assert(PONWRT_NFNL_BATCH_GENID==NFNL_BATCH_GENID);
	assert(ponwrt_genid_parse("4275878552",&v)&&v==4275878552U);
	assert(ponwrt_genid_parse("4294967295",&v)&&v==UINT32_MAX);
	assert(!ponwrt_genid_parse("4294967296",&v));
	assert(!ponwrt_genid_parse("0",&v)&&!ponwrt_genid_parse("",&v)&&!ponwrt_genid_parse(NULL,&v));
	assert(!ponwrt_genid_parse("1 ",&v)&&!ponwrt_genid_parse("+1",&v)&&!ponwrt_genid_parse("-1",&v));
	assert(!ponwrt_genid_parse("1; nft",&v));
	puts("Strict nonzero full-width generation guard PASS");return 0;
}
