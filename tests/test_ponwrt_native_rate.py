#!/usr/bin/env python3
"""Compile actual direct upstream-derived token bucket and GSO metadata functions."""
from pathlib import Path
import subprocess,tempfile
root=Path(__file__).resolve().parent.parent/'airoha-dataplane-core/kmod-airoha-dpi/src'
s=(root/'dpi_main.c').read_text()
bucket=s[s.index('static inline u64 dpi_tb_burst('):s.index('bool dpi_grp_is_rate_limited(')]
skb=(root/'dpi_rate_lab_skb.c').read_text()
metadata=skb[skb.index('int dpi_rate_charge_metadata('):skb.index('/* This helper is valid')]
assert s.count('dpi_meter_skb(')==7, 'all six native forwarding call sites plus declaration'
assert 'h->tx_tokens + (u64)pkt_len * NSEC_PER_SEC' in s
assert 'h->rx_tokens + (u64)pkt_len * NSEC_PER_SEC' in s
stub=r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
typedef uint64_t u64;
typedef uint32_t u32;
#define NSEC_PER_SEC 1000000000ULL
#define div_u64(a,b) ((u64)(a)/(b))
#define div64_u64(a,b) ((u64)(a)/(b))
#define min_t(t,a,b) ((t)(a)<(t)(b)?(t)(a):(t)(b))
#define clamp_t(t,x,a,b) ((t)(x)<(t)(a)?(t)(a):((t)(x)>(t)(b)?(t)(b):(t)(x)))
"""
tests=r"""
int main(void) {
 u64 t=0,last=0,c=0;
 assert(dpi_tb_consume(&t,&last,0,123,1));
 assert(dpi_tb_consume(&t,&last,10000,250000,1));
 assert(t==0);
 assert(!dpi_tb_consume(&t,&last,10000,1251,1000001));
 assert(dpi_tb_consume(&t,&last,10000,1250,1000001));
 assert(t==0);
 assert(!dpi_tb_consume(&t,&last,10000,1,1000000));
 assert(!dpi_tb_consume(&t,&last,10000,250001,UINT64_MAX));
 assert(t==dpi_tb_burst(10000));
 assert(dpi_tb_consume(&t,&last,10000,250000,UINT64_MAX));
 t=last=0;
 assert(dpi_tb_consume(&t,&last,1,32768,0));
 assert(!dpi_tb_consume(&t,&last,1,1,4000001));
 assert(t==500000000ULL);
 assert(dpi_tb_consume(&t,&last,1,1,8000001));
 assert(t==0);
 t=last=0;
 assert(dpi_tb_consume(&t,&last,10000000,2097152,1));
 assert(dpi_tb_consume(&t,&last,10000000,2097152,UINT64_MAX));
 assert(!dpi_tb_consume(&t,&last,10000000,1,UINT64_MAX));
 assert(dpi_rate_charge_metadata(1500,0,0,0,false,&c)==0&&c==1500);
 assert(dpi_rate_charge_metadata(64000,40,1460,44,false,&c)==0&&c==65720);
 assert(dpi_rate_charge_metadata(64000,40,1460,43,false,&c)==-EINVAL);
 assert(dpi_rate_charge_metadata(64000,40,1460,43,true,&c)==0&&c==65720);
 assert(dpi_rate_charge_metadata(0,0,0,0,false,&c)==-EINVAL);
 return 0;
}
"""
with tempfile.TemporaryDirectory(prefix='ponwrt-rate-') as tmp:
 p=Path(tmp)/'rate.c';p.write_text(stub+bucket+metadata+tests)
 exe=Path(tmp)/'rate'
 subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(p),'-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
print('Native rate credit: fractional refill, cap, oversized rejection, time rollback, high-rate overflow, exact GSO metadata PASS')
