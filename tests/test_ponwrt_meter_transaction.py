#!/usr/bin/env python3
"""Test real native host/group transactional meter with lock/inventory mocks."""
import pathlib, subprocess, tempfile, sys
src=pathlib.Path(sys.argv[1]) if len(sys.argv)>1 else pathlib.Path(__file__).resolve().parent.parent/"airoha-dataplane-core/kmod-airoha-dpi/src/dpi_main.c"
s=src.read_text()
def function(name):
    index=s.index(name+'(')
    start=s.rfind('\n',0,index)+1
    i=s.index('{',start)
    depth=1; j=i+1
    while depth:
        depth+=(s[j]=='{')-(s[j]=='}')
        j+=1
    return s[start:j]
bucket=s[s.index('static inline u64 dpi_tb_burst('):s.index('bool dpi_grp_is_rate_limited(')]
group=s[s.index('static bool dpi_group_meter_pkt('):s.index('static struct dpi_host_limit_entry *dpi_host_lim_find_locked')]
txn=s[s.index('static bool dpi_meter_pkt('):s.index('static bool dpi_meter_skb(')]
setrate=function('bool dpi_group_set_rate')
clear_rate=function('void dpi_group_clear_rates')
clear_all=function('void dpi_group_clear_all')
assert 'dpi_host_refund_pkt(' not in s and 'dpi_host_meter_pkt(' not in s
mock=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint64_t u64;typedef uint32_t u32;typedef uint8_t u8;
typedef int spinlock_t;
#define NSEC_PER_SEC 1000000000ULL
#define div_u64(a,b) ((u64)(a)/(b))
#define div64_u64(a,b) ((u64)(a)/(b))
#define min_t(t,a,b) ((t)(a)<(t)(b)?(t)(a):(t)(b))
#define clamp_t(t,x,a,b) ((t)(x)<(t)(a)?(t)(a):((t)(x)>(t)(b)?(t)(b):(t)(x)))
#define BIT(n) (1U<<(n))
#define DPI_AUDIT_GRP_MAX 31U
#define DPI_MAX_RATE_KBPS 10000000U
struct dpi_group_entry {
 spinlock_t lock;char label[32];u32 ul_kbps,dl_kbps;
 u64 ul_tokens,ul_last_ns,dl_tokens,dl_last_ns,ul_pkts,ul_bytes,ul_drops,dl_pkts,dl_bytes,dl_drops,ext_ul_pkts,ext_ul_bytes,ext_dl_pkts,ext_dl_bytes;
};
struct dpi_host_limit_entry {
 bool used;u8 mac[6];u32 up_kbps,down_kbps;
 u64 tx_tokens,tx_last_ns,rx_tokens,rx_last_ns,tx_pkts,tx_bytes,tx_drops,rx_pkts,rx_bytes,rx_drops;
};
static struct dpi_group_entry dpi_groups[32];
static struct dpi_host_limit_entry host;
static spinlock_t dpi_host_lim_lock;
static int host_locked,group_locked,expect_host,group_calls;
static unsigned dpi_rate_grp_mask;
static u64 now=1;
static u64 ktime_get_ns(void){return now;}
static void spin_lock_bh(spinlock_t *p){
 if(p==&dpi_host_lim_lock){assert(!host_locked&&!group_locked);host_locked=1;}
 else{assert(!group_locked);group_locked=1;group_calls++;if(expect_host)assert(host_locked);}
}
static void spin_unlock_bh(spinlock_t *p){
 if(p==&dpi_host_lim_lock){assert(host_locked&&!group_locked);host_locked=0;}
 else{assert(group_locked);group_locked=0;}
}
static void atomic_or(int b,unsigned *p){assert(group_locked);*p|=(unsigned)b;}
static void atomic_and(int b,unsigned *p){assert(group_locked);*p&=(unsigned)b;}
static void dpi_hw_acnt_clear_g0_all(void){assert(!group_locked&&!host_locked);}
static struct dpi_host_limit_entry *dpi_host_lim_find_locked(const u8 *mac){
 assert(host_locked&&mac);return host.used&&!memcmp(mac,host.mac,6)?&host:NULL;
}
'''
cases=r'''
int main(void) {
 u8 mac[6]={2,0,0,0,0,1},other[6]={2,0,0,0,0,2};
 struct dpi_group_entry *g=&dpi_groups[11];
 host.used=true;memcpy(host.mac,mac,6);host.up_kbps=host.down_kbps=64;
 host.tx_tokens=host.rx_tokens=dpi_tb_burst(64);host.tx_last_ns=host.rx_last_ns=now;
 assert(dpi_group_set_rate(11,64,64));assert(dpi_rate_grp_mask==BIT(11));
 g->ul_tokens=0;g->ul_last_ns=now;
 u64 original=host.tx_tokens,last=host.tx_last_ns;
 expect_host=1;
 assert(!dpi_meter_pkt(mac,true,11,true,540));assert(g->ul_drops==1);
 assert(host.tx_tokens==original&&host.tx_last_ns==last&&host.tx_pkts==0&&host.tx_bytes==0&&host.tx_drops==0);
 assert(!dpi_meter_pkt(mac,true,11,true,540));assert(g->ul_drops==2);
 assert(host.tx_tokens==original&&host.tx_pkts==0);
 g->ul_tokens=dpi_tb_burst(64);
 assert(dpi_meter_pkt(mac,true,11,true,540));assert(host.tx_tokens==original-540*NSEC_PER_SEC&&host.tx_pkts==1&&host.tx_bytes==540);
 assert(g->ul_pkts==1&&g->ul_bytes==540);
 host.tx_tokens=0;int oldcalls=group_calls;u64 gt=g->ul_tokens;
 assert(!dpi_meter_pkt(mac,true,11,true,540));assert(host.tx_drops==1&&group_calls==oldcalls&&g->ul_tokens==gt&&g->ul_pkts==1);
 assert(dpi_meter_pkt(mac,true,11,false,560));assert(host.rx_pkts==1&&host.rx_bytes==560&&g->dl_pkts==1&&g->dl_bytes==560);
 expect_host=0;
 assert(dpi_meter_pkt(other,true,11,true,540));assert(g->ul_pkts==2&&host.tx_pkts==1);
 assert(dpi_meter_pkt(NULL,true,11,true,540));assert(g->ul_pkts==3&&host.tx_pkts==1);
 assert(dpi_meter_pkt(mac,false,11,true,540));assert(g->ul_pkts==4&&host.tx_pkts==1);
 host.tx_tokens=dpi_tb_burst(64);assert(dpi_meter_pkt(mac,true,0,true,540));assert(host.tx_pkts==2&&g->ul_pkts==4);
 assert(dpi_group_set_rate(12,64,64));assert(dpi_rate_grp_mask==(BIT(11)|BIT(12)));
 assert(!dpi_group_set_rate(11,0,0));assert(dpi_rate_grp_mask==BIT(12));
 dpi_group_clear_rates();assert(!dpi_rate_grp_mask&&g->ul_pkts==4);
 assert(dpi_group_set_rate(11,64,64));dpi_group_clear_all();assert(!dpi_rate_grp_mask&&!g->ul_pkts);
 assert(!host_locked&&!group_locked);
 puts("native meter transaction: lock order, no stale refund, exact host/group counters, both directions, group mask serialization PASS");
 return 0;
}
'''
with tempfile.TemporaryDirectory() as td:
 d=pathlib.Path(td);c=d/'tx.c';exe=d/'tx'
 c.write_text(mock+bucket+setrate+clear_rate+clear_all+group+txn+cases)
 subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(c),'-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
