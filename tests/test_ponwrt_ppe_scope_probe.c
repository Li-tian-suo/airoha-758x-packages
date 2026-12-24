/* SPDX-License-Identifier: GPL-2.0-only */
#define PONWRT_PPE_PROBE_TEST
#include "../airoha-qos-scope-probe/src/ppe_scope_probe.c"
#include <assert.h>
#define META " etype=0800 data=00000000 vlan=0,0 ib1=12345678 ib2=12345678 packets=0 bytes=0\n"

static bool row(const char *raw,const struct scope *s,struct result *r,unsigned *last,bool *seen)
{
	char buf[LINE_MAXIMUM];
	assert(strlen(raw)<sizeof(buf));strcpy(buf,raw);
	return entry(buf,s,r,last,seen);
}
int main(void)
{
	struct scope s={0};struct result r={0};unsigned last=0,banks=0;bool seen=false;
	(void)config_read;(void)scan;
	assert(parse_mac("02:00:00:00:00:01",s.mac)&&unicast_mac(s.mac));
	assert(add_scope(&s,"192.0.2.2")&&add_scope(&s,"2001:db8::2"));
	assert(add_scope(&s,"2001:0db8:0:0:0:0:0:2")&&s.n==2);
	assert(!add_scope(&s,"0.0.0.0")&&!add_scope(&s,"fe80::1"));
	assert(row("00001 BND IPv4 5T orig=192.0.2.2:2345->198.51.100.2:443 new=203.0.113.1:3000->198.51.100.2:443 eth=02:00:00:00:00:aa->02:00:00:00:00:bb" META,&s,&r,&last,&seen));
	assert(row("00002 BND IPv4 5T orig=198.51.100.2:443->203.0.113.1:3000 new=198.51.100.2:443->192.0.2.2:2345 eth=02:00:00:00:00:aa->02:00:00:00:00:01" META,&s,&r,&last,&seen));
	assert(row("00003 BND IPv4 5T orig=192.0.2.3:2345->198.51.100.2:443 new=203.0.113.1:3001->198.51.100.2:443 eth=02:00:00:00:00:aa->02:00:00:00:00:bb" META,&s,&r,&last,&seen));
	assert(row("00004 BND IPv6 5T orig=2001:0db8:0000:0000:0000:0000:0000:0002:2345->2001:0db8:0001:0000:0000:0000:0000:0002:443 eth=unknown->02:00:00:00:00:bb smac_id=31" META,&s,&r,&last,&seen));
	assert(row("00005 FIN L2B eth=02:00:00:00:00:aa->02:00:00:00:00:01" META,&s,&r,&last,&seen));
	assert(r.rows==5&&r.routed==3&&r.l2==1&&r.bound==3&&r.pending==1&&r.unresolved==0);
	/* Unresolved NAT translation and tunnel formats cannot certify absence. */
	assert(row("00006 UNB IPv4 5T orig=192.0.2.3:100->198.51.100.3:443 new=0.0.0.0:0->0.0.0.0:0 eth=00:00:00:00:00:00->00:00:00:00:00:00" META,&s,&r,&last,&seen));
	assert(row("00007 BND DS-LITE orig=192.0.2.3:100->198.51.100.3:443 new=192.0.2.3:100->198.51.100.3:443 eth=02:00:00:00:00:aa->02:00:00:00:00:bb" META,&s,&r,&last,&seen));
	assert(r.unresolved==2);
	assert(!row("00007 BND L2B eth=02:00:00:00:00:aa->02:00:00:00:00:bb" META,&s,&r,&last,&seen)); /* duplicate */
	assert(!row("00008 BND UNKNOWN eth=02:00:00:00:00:aa->02:00:00:00:00:bb" META,&s,&r,&last,&seen));
	assert(!row("00008 BND IPv4 5T orig=192.0.2.2:65536->198.51.100.2:443 new=192.0.2.2:123->198.51.100.2:443 eth=02:00:00:00:00:aa->02:00:00:00:00:bb" META,&s,&r,&last,&seen));
	assert(!row("00008 BND L2B eth=02:00:00:00:00:aa->02:00:00:00:00:bb", &s,&r,&last,&seen));
	char good[]="npu_attached: 1\nppe_initialized: 1\nppe0_flow_cfg: 12345678\nppe0_table_cfg: 12345678\nppe1_flow_cfg: 12345678\nppe1_table_cfg: 12345678\n";
	assert(config_validate(good,&banks)&&banks==2);
	char bad[]="npu_attached: 1\nppe_initialized: 1\nppe0_flow_cfg: 12345678\nppe1_table_cfg: 12345678\n";
	assert(!config_validate(bad,&banks));
	char dup[]="npu_attached: 0\nppe_initialized: 1\nppe_initialized: 0\nppe0_flow_cfg: 12345678\nppe0_table_cfg: 12345678\n";
	assert(!config_validate(dup,&banks));
	puts("PPE source-format IPv4 NAT, IPv6 selector, L2 and unknown/incomplete snapshots PASS");
	return 0;
}
